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
#include <inttypes.h>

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
static int m_lastQemuTimeWriterTid;
static int m_lastQemuTimeWriter;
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
#ifdef ESP32_SPI_DEBUG
    uint64_t spi_addr = addr & 0x000FFFFF;
    bool spi_trace = spi_addr == 0x00064080 || spi_addr == 0x00065080;
    if( spi_trace )
    {
        printf("QEMU SPI readReg: begin addr=0x%05llx time=%llu ps simuTime=%llu simuAction=%llu qemuAction=%llu\n",
               (unsigned long long)spi_addr,
               (unsigned long long)icount_get_ps(),
               (unsigned long long)m_arena->simuTime,
               (unsigned long long)m_arena->simuAction,
               (unsigned long long)m_arena->qemuAction);
        fflush( stdout );
    }
#endif
    waitForSynch();
    m_arena->regAddr    = addr;
    //m_arena->regData    = 0;
    m_arena->qemuAction = 0;
    m_arena->simuAction = SIM_READ;
    m_arena->simuTime = icount_get_ps();
#ifdef ESP32_SPI_DEBUG
    if( spi_trace )
    {
        printf("QEMU SPI readReg: request addr=0x%05llx time=%llu ps\n",
               (unsigned long long)spi_addr,
               (unsigned long long)m_arena->simuTime);
        fflush( stdout );
    }
#endif

    simuSpinBegin();
    while( !m_arena->qemuAction )  // Wait for SimulIDE to execute Read
        simuSpinWait( "readReg" );
    if( m_arena->qemuAction != SIM_READ )
    {
        printf("Qemu: readReg m_arena->qemuAction != SIM_READ\n"); fflush( stdout );
        return 0;
    }

#ifdef ESP32_SPI_DEBUG
    if( spi_trace )
    {
        printf("QEMU SPI readReg: response addr=0x%05llx data=0x%02llx time=%llu ps\n",
               (unsigned long long)spi_addr,
               (unsigned long long)m_arena->regData,
               (unsigned long long)m_arena->simuTime);
        fflush( stdout );
    }
#endif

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

    //printf("Qemu: Timer period: %lu ns loop period: %li ns\n", period_ns, m_arena->loop_timeout_ns );
    //printf("Qemu: CPU freq: %f MHz at %lu\n", clock_MHz, qemuTime );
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

    uint64_t previous = m_lastQemuTime;
    uint64_t now = icount_get_ns();
    m_lastQemuTime = now;
    qatomic_set(&m_lastQemuTimeWriterTid, qemu_get_thread_id());
    qatomic_set(&m_lastQemuTimeWriter, 1); // waitForSynch
    if( now < previous )
    {
        printf("QEMU SYNC watermark regressed in waitForSynch: thread=%d old=%llu now=%llu raw_icount=%lld ps_per_inst=%.3f\n",
               qemu_get_thread_id(), (unsigned long long)previous,
               (unsigned long long)now, (long long)icount_get_raw(),
               icount_get_ps_per_inst());
        fflush( stdout );
    }
    if( now == 0 ) return;

    simuSpinBegin();
    while( m_arena->simuTime )  // Wait for SimulIDE to execute previous action
        simuSpinWait( "waitForSynch" );

    if( m_arena->irqNumber ) setInterrupt();
}

static void simu_event( void* )
{
    if( !m_arena->running ) return;

    uint64_t now_ns = icount_get_ns();
    uint64_t last_before = m_lastQemuTime;

    //printf("Qemu: simu_event at %lu\n", now_ns ); fflush( stdout );

    if( now_ns > last_before )
    {
        //uint64_t wait_start_ns = wallclock_ns();
        waitForSynch();
        //wait_ns = wallclock_ns()-wait_start_ns;
        uint64_t after_wait_ns = icount_get_ns();
        uint64_t after_wait_watermark = m_lastQemuTime;
        if( after_wait_ns != now_ns || after_wait_watermark != now_ns )
        {
            printf("QEMU SYNC event changed during wait: thread=%d event_ns=%llu after_wait_ns=%llu watermark=%llu raw_icount=%lld ps_per_inst=%.3f\n",
                   qemu_get_thread_id(), (unsigned long long)now_ns,
                   (unsigned long long)after_wait_ns,
                   (unsigned long long)after_wait_watermark,
                   (long long)icount_get_raw(), icount_get_ps_per_inst());
            fflush( stdout );
        }
        m_arena->simuAction = SIM_EVENT;
        m_arena->simuTime = now_ns*1000;

        m_lastQemuTime = now_ns;
        qatomic_set(&m_lastQemuTimeWriterTid, qemu_get_thread_id());
        qatomic_set(&m_lastQemuTimeWriter, 2); // simu_event
    }
    else if( now_ns < last_before )   // Time regression
    {
        int writer_tid = qatomic_read(&m_lastQemuTimeWriterTid);
        int writer = qatomic_read(&m_lastQemuTimeWriter);
        printf("Qemu: simu_event time error thread=%d now=%llu lastQemuTime=%llu writer=%s/%d raw_icount=%lld ps_per_inst=%.3f simuTime=%llu simuAction=%llu qemuAction=%llu\n",
               qemu_get_thread_id(), (unsigned long long)now_ns,
               (unsigned long long)last_before,
               writer == 1 ? "waitForSynch" : writer == 2 ? "simu_event" : "init",
               writer_tid, (long long)icount_get_raw(),
               icount_get_ps_per_inst(),
               (unsigned long long)m_arena->simuTime,
               (unsigned long long)m_arena->simuAction,
               (unsigned long long)m_arena->qemuAction);
        fflush( stdout );
    }
    else if( m_arena->irqNumber ) setInterrupt();

    //printf("Qemu: simu_event next %lu\n", now_ns+period_ns ); fflush( stdout );

    timer_reload_ns( qtimer, now_ns+period_ns );
    //timer_mod_ns( qtimer, now_ns+period_ns );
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
