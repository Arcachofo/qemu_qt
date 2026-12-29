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
#include "qemu/main-loop.h"
#include "sysemu/runstate.h"
#include "sysemu/sysemu.h"
#include "sysemu/cpu-timers.h"
#include "hw/irq.h"
//#include "hw/arm/stm32f10xx/stm32f10xx.h"


#define SIMU_SPIN_TIMEOUT_SEC 10  // Wall-clock bound for arena handshakes \
    // (real time: virtual time is frozen while \
    //  spinning). Disabled by SIMULIDE_DEBUG=1.


// ------------------------------------------------
// -------- ARENA ---------------------------------

volatile qemuArena_t* m_arena = NULL;
static SimulideInterruptHandler m_simulideInterruptHandler = NULL;
static SimulideGpioHandler m_simulideGpioHandler = NULL;
static uint64_t m_simulideGpioSeq;

void setSimulideInterruptHandler( SimulideInterruptHandler handler )
{
    m_simulideInterruptHandler = handler;
}

bool dispatchSimulideInterrupt( void )
{
    if( !m_simulideInterruptHandler ) return false;

    uint64_t pending = m_arena->irqNumber;
    if( !pending ) return true;

    m_simulideInterruptHandler( pending, m_arena->irqLevel );
    m_arena->irqNumber = 0;

    return true;
}

void setSimulideGpioHandler( SimulideGpioHandler handler )
{
    m_simulideGpioHandler = handler;
    m_simulideGpioSeq = 0;
}

void dispatchSimulideGpio( void )
{
    if( !m_simulideGpioHandler || !m_arena ) return;

    uint64_t seq = m_arena->gpioSeq;
    if( seq == m_simulideGpioSeq ) return;
    m_simulideGpioSeq = seq;
    //printf("dispatchSimulideGpio %lu %lu\n", seq, m_arena->gpioIn ); fflush( stdout );
    m_simulideGpioHandler( (uint32_t)m_arena->gpioIn );
}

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

static volatile int m_spinActive;
static bool m_started = false; // Main loop started: from here running = 0 means simulation stopped

void simuSpinBegin( void ) // Arm a new spin deadline (call before entering a wait loop).
{
    m_spinDeadline_ms = wallclock_ms() + (uint64_t)SIMU_SPIN_TIMEOUT_SEC*1000;
    m_spinActive = 1;
}

void simuSpinEnd( void ) // Leave a wait loop started with simuSpinBegin(). Must be called on every exit.
{
    m_spinActive = 0;

    /* A warp dropped during the spin would never be re-armed: wake the
     * main loop so icount_start_warp_timer() runs again. */
    if( icount_take_skipped_warp() ) qemu_notify_event();
}

int simuSpinActive( void )
{
    return m_spinActive;
}

// Wait one iteration: returns immediately in debug mode (spin forever);
// otherwise exits the process once the deadline is exceeded.
void simuSpinWait( const char* where )
{
    if( m_started && !m_arena->running ) // Simulation stopped: nobody will answer
        _exit( 0 );                      // Main loop can't finish: it waits for this thread

    if( m_debugMode ) return; // spin forever, kill manually if wedged

    if( wallclock_ms() >= m_spinDeadline_ms )
    {
        printf("Qemu: %s TIMEOUT after %i s without SimulIDE, exiting\n", where, SIMU_SPIN_TIMEOUT_SEC );
        fflush( stdout );
        exit( 1 );
    }
    updtInterrupts();
}

// ------------------------------------------------

uint64_t m_lastQemuTime;
static int m_lastQemuTimeWriterTid;
static int m_lastQemuTimeWriter;

uint64_t period_ns;
uint64_t period_ps;

QEMUTimer* qtimer;

//static uint64_t wallclock_ns( void )
//{
//    struct timespec ts;
//#ifdef __linux__
//    clock_gettime( CLOCK_MONOTONIC, &ts );
//#else
//    timespec_get( &ts, TIME_UTC );
//#endif
//    return (uint64_t)ts.tv_sec*1000000000ULL + ts.tv_nsec;
//}


void waitForSynch(void)
{
    //printf("Qemu: wait for Action at time %lu\n",  m_lastQemuTime ); fflush( stdout );

    uint64_t previous = m_lastQemuTime;
    uint64_t now = icount_get_ns();
    m_lastQemuTime = now;
    m_lastQemuTimeWriterTid = qemu_get_thread_id();
    m_lastQemuTimeWriter = 1; // waitForSynch
    if( now < previous )
    {
        printf("QEMU SYNC watermark regressed in waitForSynch: thread=%d old=%llu now=%llu raw_icount=%lld ps_per_inst=%.3f\n",
               qemu_get_thread_id(), (unsigned long long)previous,
               (unsigned long long)now, (long long)icount_get_raw(),
               icount_get_ps_per_inst());
        fflush( stdout );
    }
    simuSpinBegin();
    while( m_arena->simuTime )  // Wait for SimulIDE to execute previous action
        simuSpinWait( "waitForSynch" );
    simuSpinEnd();

    dispatchSimulideGpio();
    updtInterrupts();
}

uint64_t readReg( uint64_t addr )
{
    //printf("Qemu: readReg\n"); fflush( stdout );

    waitForSynch();
    m_arena->regAddr    = addr;
    m_arena->regData    = 0;
    m_arena->qemuAction = 0;
    m_arena->simuAction = SIM_READ;
    m_arena->simuTime = icount_get_ps();
    //if( m_arena->simuTime == 0 ) printf("Qemu: readReg 0\n"); fflush( stdout );


    simuSpinBegin();
    while( !m_arena->qemuAction )  // Wait for SimulIDE to execute Read
        simuSpinWait( "readReg" );
    simuSpinEnd();
    if( m_arena->qemuAction != SIM_READ )
    {
        printf("Qemu: readReg m_arena->qemuAction != SIM_READ\n"); fflush( stdout );
        return 0;
    }

    dispatchSimulideGpio();
    updtInterrupts();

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
    //if( m_arena->simuTime == 0 ) printf("Qemu: writeReg 0\n"); fflush( stdout );
}

void updtInterrupts()
{
    uint64_t pending = m_arena->irqNumber;
    if( !pending ) return;

    setInterrupt( pending, m_arena->irqLevel );
    m_arena->irqNumber = 0;
}

void updtCpuFreqHz( uint32_t clock_Hz )
{
    //uint64_t qemuTime = icount_get_ns();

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

#define SIMU_APB_OBSERVERS_MAX 16

static uint32_t simu_apb_freq_hz = 80000000;
static struct {
    SimuApbFreqObserver cb;
    void *opaque;
} simu_apb_observers[SIMU_APB_OBSERVERS_MAX];
static int simu_apb_observer_count;

uint32_t simuGetApbFreq( void )
{
    return simu_apb_freq_hz;
}

void simuSetApbFreq( uint32_t apbHz )
{
    if( apbHz == 0 || apbHz == simu_apb_freq_hz ) return;
    simu_apb_freq_hz = apbHz;

    for( int i = 0; i < simu_apb_observer_count; i++ ){
        simu_apb_observers[i].cb( simu_apb_observers[i].opaque, apbHz );
    }
}

void simuApbFreqRegister( SimuApbFreqObserver cb, void *opaque )
{
    if( simu_apb_observer_count >= SIMU_APB_OBSERVERS_MAX ) return;
    simu_apb_observers[simu_apb_observer_count].cb = cb;
    simu_apb_observers[simu_apb_observer_count].opaque = opaque;
    simu_apb_observer_count++;
}

void simuApbFreqUnregister( SimuApbFreqObserver cb, void *opaque )
{
    for( int i = 0; i < simu_apb_observer_count; i++ ){
        if( simu_apb_observers[i].cb == cb && simu_apb_observers[i].opaque == opaque ){
            simu_apb_observer_count--;
            simu_apb_observers[i] = simu_apb_observers[simu_apb_observer_count];
            return;
        }
    }
}

/* Apply a CPU/APB clock change: peripherals rebase their timers first (at the
 * old rate), then QEMU instruction timing is updated, then SimulIDE is told
 * (SIM_FREQ) so it updates m_cpuFreq/m_apbFreq and the modules. */
void updtSimuFreq( uint32_t cpuHz, uint32_t apbHz )
{
    simuSetApbFreq( apbHz );
    updtCpuFreqHz( cpuHz );

    waitForSynch();
    m_arena->regData    = cpuHz;
    m_arena->regAddr    = apbHz;
    m_arena->simuAction = SIM_FREQ;
    m_arena->simuTime   = icount_get_ps();
}

void updtStmFreqs( uint32_t cpuHz, uint32_t apb1Hz, uint32_t apb2Hz )
{
    updtCpuFreqHz( cpuHz );

    waitForSynch();
    m_arena->regData    = apb2Hz; // Stm32::updtFrequency() reads APB2 here
    m_arena->regAddr    = apb1Hz; // and APB1 here
    m_arena->simuAction = SIM_FREQ;
    m_arena->simuTime   = icount_get_ps();
}

uint64_t getQemu_ns(void)
{
    return icount_get_ns();
}

static void simu_event( void* )
{
    if( !m_arena->running  ) return;

    dispatchSimulideGpio();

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
        m_lastQemuTimeWriterTid = qemu_get_thread_id();
        m_lastQemuTimeWriter = 2; // simu_event
    }
    else if( now_ns < last_before )   // Time regression
    {
        int writer_tid = m_lastQemuTimeWriterTid;
        int writer     = m_lastQemuTimeWriter;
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
    else updtInterrupts();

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
    /* A, not W: the key is a char* and SimulIDE's wide name is the same ASCII. */
    HANDLE hMapFile = OpenFileMappingA( FILE_MAP_ALL_ACCESS, FALSE, shMemKey );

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
    m_started = true;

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
