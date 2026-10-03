/***************************************************************************
 *   Copyright (C) 2025 by Santiago González                               *
 *                                                                         *
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include <sys/stat.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef __linux__
#include <sys/mman.h>
#include <sys/shm.h>
//#elif defined(_WIN32)
//#include <windows.h>
#endif

#include "simuliface.h"

#include "qemu/osdep.h"
#include "qemu-main.h"
#include "qemu/timer.h"
#include "sysemu/runstate.h"
#include "sysemu/sysemu.h"
#include "sysemu/cpu-timers.h"
#include "hw/irq.h"
//#include "hw/arm/stm32f10xx/stm32f10xx.h"

// ------------------------------------------------
// -------- ARENA ---------------------------------

volatile qemuArena_t* m_arena = NULL;

// ------------------------------------------------
// -------- SPIN TIMEOUT --------------------------
// Debug mode (SIMULIDE_DEBUG=1, e.g. breakpoint sessions): spin forever.
// Normal mode: bound every arena wait by wall-clock time and exit so a
// dead SimulIDE never leaves an orphaned QEMU burning 100% CPU.

static bool     m_debugMode = false;
static uint64_t m_spinDeadline_ms = 0;

static uint64_t wallclock_ms( void )
{
    struct timespec ts;
    clock_gettime( CLOCK_MONOTONIC, &ts );
    return (uint64_t)ts.tv_sec*1000 + (uint64_t)ts.tv_nsec/1000000;
}

void simuSpinBegin( void )
{
    m_spinDeadline_ms = wallclock_ms() + (uint64_t)SIMU_SPIN_TIMEOUT_SEC*1000;
}

void simuSpinWait( const char* where )
{
    if( m_debugMode ) return; // spin forever, kill manually if wedged

    if( wallclock_ms() >= m_spinDeadline_ms )
    {
        printf("Qemu: %s TIMEOUT after %i s without SimulIDE, exiting\n",
               where, SIMU_SPIN_TIMEOUT_SEC );
        fflush( stdout );
        exit( 1 );
    }
}

// ------------------------------------------------

uint64_t m_lastQemuTime;
static uint64_t m_lastSimuEventWallNs;
static uint64_t m_lastSimuEventVirtualNs;
static int64_t m_lastSimuEventRawIcount;
static uint64_t m_simuEventReportWallNs;
static uint64_t m_simuEventCount;
static uint64_t m_simuEventDeltaSumNs;
static uint64_t m_simuEventDeltaMinNs;
static uint64_t m_simuEventDeltaMaxNs;
static uint64_t m_simuEventVirtualDeltaSumNs;
static uint64_t m_simuEventVirtualDeltaMinNs;
static uint64_t m_simuEventVirtualDeltaMaxNs;
static uint64_t m_simuEventRawDeltaSum;
static uint64_t m_simuEventRawDeltaMin;
static uint64_t m_simuEventRawDeltaMax;
static uint64_t m_simuEventWaitSumNs;
static uint64_t m_simuEventWaitMinNs;
static uint64_t m_simuEventWaitMaxNs;
static uint64_t m_simuEventDurationSumNs;
static uint64_t m_simuEventDurationMinNs;
static uint64_t m_simuEventDurationMaxNs;

uint64_t period_ns;
uint64_t period_ps;

QEMUTimer* qtimer;

static uint64_t wallclock_ns( void )
{
    struct timespec ts;
#ifdef __linux__
    clock_gettime( CLOCK_MONOTONIC, &ts );
#else
    timespec_get( &ts, TIME_UTC );
#endif
    return (uint64_t)ts.tv_sec*1000000000ULL + ts.tv_nsec;
}

uint64_t readReg( uint64_t addr )
{
    //printf("Qemu: readReg\n"); fflush( stdout );
    waitForSynch();
    m_arena->regAddr    = addr;
    //m_arena->regData    = 0;
    m_arena->qemuAction = 0;
    m_arena->simuAction = SIM_READ;
    m_arena->simuTime = icount_get_ps();

    simuSpinBegin();
    while( !m_arena->qemuAction )  // Wait for SimulIDE to execute Read
        simuSpinWait( "readReg" );
    if( m_arena->qemuAction != SIM_READ )
    {
        printf("Qemu: readReg m_arena->qemuAction != SIM_READ\n"); fflush( stdout );
        return 0;
    }

    if( m_arena->irqNumber ) setInterrupt();

    return m_arena->regData;
}

void writeReg( uint64_t addr, uint64_t value )
{
    //printf("Qemu: writeReg\n"); fflush( stdout );
    waitForSynch();
    m_arena->regAddr    = addr;
    m_arena->regData    = value;
    m_arena->simuAction = SIM_WRITE;
    m_arena->simuTime = icount_get_ps();
}

void updtCpuFreqHz( uint32_t clock_Hz )
{
    uint64_t qemuTime = icount_get_ns();

    double clock_MHz = (double)clock_Hz/1000000;
    double ps_instr = 1000000/clock_MHz;
    if( m_arena->ps_per_inst == ps_instr ) return;
    /// && icount_get_ps_per_inst() == ps_instr ) return;
    m_arena->ps_per_inst = ps_instr;

    icount_set_ps_per_inst( ps_instr );

    period_ns = 50000; //ps_instr;
    period_ps = 1000*period_ns;
    m_arena->loop_timeout_ns = ps_instr/10;

    printf("Qemu: Timer period: %lu ns loop period: %li ns\n", period_ns, m_arena->loop_timeout_ns );
    printf("Qemu: CPU freq: %f MHz at %lu\n", clock_MHz, qemuTime );
}

uint64_t getQemu_ps(void)
{
    uint64_t qemuTime = icount_get_ps(); //qemu_clock_get_ns( QEMU_CLOCK_VIRTUAL ); // ns //icount_get_ps; //
    //qemuTime *= 1000;
    return qemuTime;
}

uint64_t getQemu_ns(void)
{
    return icount_get_ns();
}

void waitForSynch(void)
{
    //printf("Qemu: wait for Action at time %lu\n",  m_lastQemuTime ); fflush( stdout );

    uint64_t now = icount_get_ns();
    m_lastQemuTime = now;
    if( now == 0 ) return;

    simuSpinBegin();
    while( m_arena->simuTime )  // Wait for SimulIDE to execute previous action
        simuSpinWait( "waitForSynch" );

    if( m_arena->irqNumber ) setInterrupt();
}

static void simu_event( void* opaque )
{
    if( !m_arena->running ) return;

    //uint64_t wall_ns = wallclock_ns();
    //if( m_lastSimuEventWallNs )
    //{
    //    uint64_t delta_ns = wall_ns-m_lastSimuEventWallNs;
    //    if( !m_simuEventReportWallNs ) m_simuEventReportWallNs = wall_ns;

    //    m_simuEventCount++;
    //    m_simuEventDeltaSumNs += delta_ns;
    //    if( !m_simuEventDeltaMinNs || delta_ns < m_simuEventDeltaMinNs )
    //        m_simuEventDeltaMinNs = delta_ns;
    //    if( delta_ns > m_simuEventDeltaMaxNs )
    //        m_simuEventDeltaMaxNs = delta_ns;
    //}
    //m_lastSimuEventWallNs = wall_ns;

    uint64_t now_ns = icount_get_ns();
    //int64_t raw_icount = icount_get_raw();
    //if( m_lastSimuEventRawIcount )
    //{
    //    uint64_t delta = (uint64_t)(raw_icount-m_lastSimuEventRawIcount);
    //    m_simuEventRawDeltaSum += delta;
    //    if( !m_simuEventRawDeltaMin || delta < m_simuEventRawDeltaMin )
    //        m_simuEventRawDeltaMin = delta;
    //    if( delta > m_simuEventRawDeltaMax )
    //        m_simuEventRawDeltaMax = delta;
    //}
    //m_lastSimuEventRawIcount = raw_icount;
    //if( m_lastSimuEventVirtualNs )
    //{
    //    uint64_t delta_ns = now_ns-m_lastSimuEventVirtualNs;
    //    m_simuEventVirtualDeltaSumNs += delta_ns;
    //    if( !m_simuEventVirtualDeltaMinNs || delta_ns < m_simuEventVirtualDeltaMinNs )
    //        m_simuEventVirtualDeltaMinNs = delta_ns;
    //    if( delta_ns > m_simuEventVirtualDeltaMaxNs )
    //        m_simuEventVirtualDeltaMaxNs = delta_ns;
    //}
    //m_lastSimuEventVirtualNs = now_ns;
    //uint64_t wait_ns = 0;

    //printf("Qemu: simu_event at %lu\n", now_ns ); fflush( stdout );

    if( now_ns > m_lastQemuTime )
    {
        uint64_t wait_start_ns = wallclock_ns();
        waitForSynch();
        //wait_ns = wallclock_ns()-wait_start_ns;
        m_arena->simuAction = SIM_EVENT;
        m_arena->simuTime = now_ns*1000;

        m_lastQemuTime = now_ns;
    }
    else if( m_arena->irqNumber ) setInterrupt();

    //printf("Qemu: simu_event next %lu\n", now_ns+period_ns ); fflush( stdout );

    timer_reload_ns( qtimer, now_ns+period_ns );
    //timer_mod_ns( qtimer, now_ns+period_ns );

    //uint64_t duration_ns = wallclock_ns()-wall_ns;
    //m_simuEventWaitSumNs += wait_ns;
    //if( !m_simuEventWaitMinNs || wait_ns < m_simuEventWaitMinNs )
    //    m_simuEventWaitMinNs = wait_ns;
    //if( wait_ns > m_simuEventWaitMaxNs )
    //    m_simuEventWaitMaxNs = wait_ns;
    //m_simuEventDurationSumNs += duration_ns;
    //if( !m_simuEventDurationMinNs || duration_ns < m_simuEventDurationMinNs )
    //    m_simuEventDurationMinNs = duration_ns;
    //if( duration_ns > m_simuEventDurationMaxNs )
    //    m_simuEventDurationMaxNs = duration_ns;

    //if( m_simuEventReportWallNs && wallclock_ns()-m_simuEventReportWallNs >= 1000000000ULL
    // && m_simuEventCount )
    //{
    //    printf( "Qemu: simu_event stats: %llu events, wall interval avg/min/max %llu/%llu/%llu ns, "
    //            "virtual interval avg/min/max %llu/%llu/%llu ns, "
    //            "raw icount delta avg/min/max %llu/%llu/%llu, ps_per_inst %.3f, "
    //            "wait avg/min/max %llu/%llu/%llu ns, duration avg/min/max %llu/%llu/%llu ns\n",
    //            (unsigned long long)m_simuEventCount,
    //            (unsigned long long)(m_simuEventDeltaSumNs/m_simuEventCount),
    //            (unsigned long long)m_simuEventDeltaMinNs,
    //            (unsigned long long)m_simuEventDeltaMaxNs,
    //            (unsigned long long)(m_simuEventVirtualDeltaSumNs/m_simuEventCount),
    //            (unsigned long long)m_simuEventVirtualDeltaMinNs,
    //            (unsigned long long)m_simuEventVirtualDeltaMaxNs,
    //            (unsigned long long)(m_simuEventRawDeltaSum/m_simuEventCount),
    //            (unsigned long long)m_simuEventRawDeltaMin,
    //            (unsigned long long)m_simuEventRawDeltaMax,
    //            icount_get_ps_per_inst(),
    //            (unsigned long long)(m_simuEventWaitSumNs/m_simuEventCount),
    //            (unsigned long long)m_simuEventWaitMinNs,
    //            (unsigned long long)m_simuEventWaitMaxNs,
    //            (unsigned long long)(m_simuEventDurationSumNs/m_simuEventCount),
    //            (unsigned long long)m_simuEventDurationMinNs,
    //            (unsigned long long)m_simuEventDurationMaxNs );
    //    fflush( stdout );

    //    m_simuEventReportWallNs = wallclock_ns();
    //    m_simuEventCount = 0;
    //    m_simuEventDeltaSumNs = 0;
    //    m_simuEventDeltaMinNs = 0;
    //    m_simuEventDeltaMaxNs = 0;
    //    m_simuEventVirtualDeltaSumNs = 0;
    //    m_simuEventVirtualDeltaMinNs = 0;
    //    m_simuEventVirtualDeltaMaxNs = 0;
    //    m_simuEventRawDeltaSum = 0;
    //    m_simuEventRawDeltaMin = 0;
    //    m_simuEventRawDeltaMax = 0;
    //    m_simuEventWaitSumNs = 0;
    //    m_simuEventWaitMinNs = 0;
    //    m_simuEventWaitMaxNs = 0;
    //    m_simuEventDurationSumNs = 0;
    //    m_simuEventDurationMinNs = 0;
    //    m_simuEventDurationMaxNs = 0;
    //}
}

int simuMain( int argc, char** argv )
{
    const int   shMemSize = sizeof( qemuArena_t );
    const char* shMemKey;

    if( argc > 2 ) // Check if there are any arguments
    {
        shMemKey = argv[1];
        argv = &argv[2];
        argc -= 2;
    } else {
        printf("Qemu Error: No arguments provided.\n");
        return 1;
    }

    void* arena = NULL;

#ifdef __linux__
    int shMemId = shm_open( shMemKey, O_RDWR, 0666 ); // Open the shared memory object
    if( shMemId == -1 )
    {
        printf("Qemu: Error opening arena: %s\n", shMemKey );
        return 1;
    }
    else printf("Qemu: arena ok: %s\n", shMemKey );
    arena = mmap( 0, shMemSize, PROT_READ | PROT_WRITE, MAP_SHARED, shMemId, 0);
#elif defined(_WIN32)
    HANDLE hMapFile = OpenFileMapping( FILE_MAP_ALL_ACCESS,  FALSE, shMemKey );

    if( hMapFile == NULL ) {
        //std::cerr << "Could not create file mapping object: " << GetLastError() << std::endl;
        return 1;
    }
    arena = MapViewOfFile( hMapFile, FILE_MAP_ALL_ACCESS, 0, 0, shMemSize );
#endif

    if( !arena )
    {
        printf("Qemu: Error mapping arena\n"); fflush( stdout );
        return 1;
    }
    else printf("Qemu: arena mapped %i bytes\n", shMemSize );

    //------------------------------------------------------------------

    m_arena = (qemuArena_t*)arena;

    const char* debugEnv = getenv( "SIMULIDE_DEBUG" );
    m_debugMode = debugEnv && strcmp( debugEnv, "1" ) == 0;
    if( m_debugMode )
        printf("Qemu: debug mode, arena timeouts disabled\n" );

    //------------------------------------------------------------------

    printf("-----------------------------------\n");
    for( int i=0; i<argc; i++)
    {
        printf( "%s",argv[i] );
        if( !(i&1) ) printf("\n");
        else         printf(" ");
    }
    printf("-----------------------------------\n");
    fflush( stdout );

    m_lastQemuTime = 0; //m_resetEvent;
    period_ns = 50000;
    period_ps = 1000*period_ns;
    m_arena->loop_timeout_ns = 1000;
    m_arena->ps_per_inst = 25000;

    //updtCpuFreqHz( 240000000 );

    qemu_init( argc, argv );
    printf("Qemu: initialized\n" );fflush( stdout );

    qtimer = (QEMUTimer*)malloc( sizeof(QEMUTimer) );
    timer_init_full( qtimer, NULL, QEMU_CLOCK_VIRTUAL, 1, 0, simu_event, NULL );
    timer_mod_ns( qtimer, period_ns );

    m_arena->running = 1;

    printf("Qemu: starting main loop\n");fflush( stdout );
    int status = qemu_main_loop();
    qemu_cleanup( status );

#ifdef __linux__
    munmap( arena, shMemSize ); // Un-map shared memory
#elif defined(_WIN32)
    UnmapViewOfFile( arena );
    CloseHandle( hMapFile );
#endif

    printf("Qemu: process finished\n");fflush( stdout );

    return 0;
}
