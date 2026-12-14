/*
 * QEMU System Emulator
 *
 * Copyright (c) 2003-2008 Fabrice Bellard
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"
#include "qemu/cutils.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "sysemu/cpus.h"
#include "sysemu/qtest.h"
#include "qemu/main-loop.h"
#include "qemu/option.h"
#include "qemu/seqlock.h"
#include "sysemu/replay.h"
#include "sysemu/runstate.h"
#include "hw/core/cpu.h"
#include "sysemu/cpu-timers.h"
#include "sysemu/cpu-timers-internal.h"

#include "system/simuliface.h"

/*
 * ICOUNT: Instruction Counter
 *
 * this module is split off from cpu-timers because the icount part
 * is TCG-specific, and does not need to be built for other accels.
 */
static bool icount_sleep = true;
/* Arbitrarily pick 1MIPS as the minimum allowable speed.  */
#define MAX_ICOUNT_SHIFT 0xFFFFFFFF//10

/* Build with -DICOUNT_DIAGNOSTICS=1 to enable ICOUNT diagnostic logging. */
#ifndef ICOUNT_DIAGNOSTICS
#define ICOUNT_DIAGNOSTICS 0
#endif

/* Set when icount_start_warp_timer() drops a warp because of a SimulIDE spin */
static int m_warpSkipped;

/* Returns true once after a warp was dropped by the spin gate */
bool icount_take_skipped_warp(void)
{
    return qatomic_xchg(&m_warpSkipped, 0) != 0;
}

/* Do not count executed instructions */
ICountMode use_icount = ICOUNT_DISABLED;

double ps_per_inst = 25000; //4166.666667;
#if ICOUNT_DIAGNOSTICS
static int64_t icount_observed_high_water;

static int64_t icount_track_high_water(int64_t value)
{
    int64_t high = qatomic_read_i64(&icount_observed_high_water);

    while (value > high) {
        int64_t old = qatomic_cmpxchg(&icount_observed_high_water, high, value);
        if (old == high) {
            return value;
        }
        high = old;
    }
    return high;
}
#endif

double icount_get_ps_per_inst(void)
{
    double value;
    unsigned start;

    do {
        start = seqlock_read_begin(&timers_state.vm_clock_seqlock);
        value = ps_per_inst;
    } while (seqlock_read_retry(&timers_state.vm_clock_seqlock, start));

    return value;
}

static int64_t icount_get_ns_locked(void);

void icount_set_ps_per_inst(double value)
{
    seqlock_write_lock(&timers_state.vm_clock_seqlock,
                       &timers_state.vm_clock_lock);
    if (value != ps_per_inst) {
        /*
         * Convert the instructions executed so far at the old rate, so that
         * the new rate only applies to instructions executed from now on.
         */
        icount_get_ns_locked();
        ps_per_inst = value;
    }
    seqlock_write_unlock(&timers_state.vm_clock_seqlock,
                         &timers_state.vm_clock_lock);
}

static void icount_enable_precise(void)
{
    /* Fixed conversion of insn to ns via "shift" option */
    use_icount = ICOUNT_PRECISE;
}

static void icount_enable_adaptive(void)
{
    /* Runtime adaptive algorithm to compute shift */
    use_icount = ICOUNT_ADAPTATIVE;
}

/*
 * The current number of executed instructions is based on what we
 * originally budgeted minus the current state of the decrementing
 * icount counters in extra/u16.low.
 */
static int64_t icount_get_executed(CPUState *cpu)
{
    return (cpu->icount_budget -
            (cpu->neg.icount_decr.u16.low + cpu->icount_extra));
}

/*
 * Update the global shared timer_state.qemu_icount to take into
 * account executed instructions. This is done by the TCG vCPU
 * thread so the main-loop can see time has moved forward.
 */
#if ICOUNT_DIAGNOSTICS
static void icount_update_locked(CPUState *cpu, const char *source)
#else
static void icount_update_locked(CPUState *cpu)
#endif
{
    int64_t count_before = qatomic_read_i64(&timers_state.qemu_icount);
#if ICOUNT_DIAGNOSTICS
    int64_t bias = qatomic_read_i64(&timers_state.qemu_icount_bias);
    int64_t high_before = qatomic_read_i64(&icount_observed_high_water);
#endif
    int64_t executed = icount_get_executed(cpu);
    int64_t count_computed = count_before + executed;

    cpu->icount_budget -= executed;

    qatomic_set_i64(&timers_state.qemu_icount, count_computed);

#if ICOUNT_DIAGNOSTICS
    int64_t count_after = qatomic_read_i64(&timers_state.qemu_icount);
    int64_t high_after = icount_track_high_water(count_after + bias);
    if (executed < 0 || count_before + bias < high_before ||
        count_after + bias < high_before || count_after != count_computed) {
        printf("QEMU ICOUNT UPDATE anomaly: source=%s thread=%d cpu=%p cpu_index=%d running=%d executed=%lld budget=%lld low=%u extra=%lld count_before=%lld computed=%lld count_after=%lld bias=%lld high_before=%lld high_after=%lld\n",
               source, qemu_get_thread_id(), cpu, cpu->cpu_index,
               cpu->running, (long long)executed,
               (long long)(cpu->icount_budget + executed),
               cpu->neg.icount_decr.u16.low,
               (long long)cpu->icount_extra,
               (long long)count_before, (long long)count_computed,
               (long long)count_after, (long long)bias,
               (long long)high_before, (long long)high_after);
        fflush(stdout);
    }
#endif

    //printf( "Qemu: icount_update_locked %li %li\n", executed, timers_state.qemu_icount );
}

/*
 * Update the global shared timer_state.qemu_icount to take into
 * account executed instructions. This is done by the TCG vCPU
 * thread so the main-loop can see time has moved forward.
 */
void icount_update(CPUState *cpu)
{
    seqlock_write_lock( &timers_state.vm_clock_seqlock, &timers_state.vm_clock_lock );
#if ICOUNT_DIAGNOSTICS
    icount_update_locked(cpu, "icount_update");
#else
    icount_update_locked(cpu);
#endif
    seqlock_write_unlock( &timers_state.vm_clock_seqlock, &timers_state.vm_clock_lock );
}

static int64_t icount_get_raw_locked(void)
{
    CPUState *cpu = current_cpu;

    if( cpu && cpu->running) {
        if( !cpu->neg.can_do_io) {
            error_report("Bad icount read");
            exit(1);
        }
#if ICOUNT_DIAGNOSTICS
        icount_update_locked(cpu, "icount_get_raw_locked");
#else
        icount_update_locked(cpu);
#endif
        /* Take into account what has run. */
    }
    //else printf("Qemu: no cpu running %lu\n", cpu);

    return qatomic_read_i64(&timers_state.qemu_icount); /* The read is protected by the seqlock, but needs atomic64 to avoid UB */
}

static int64_t icount_get_ns_locked(void) // -------------------------------------------
{
static double lastTime = 1;
static int64_t lastIcount = 0;
#if ICOUNT_DIAGNOSTICS
static int lastTimeWriterTid;
//static int64_t lastBias = 0;
#endif

    int64_t bias =qatomic_read_i64( &timers_state.qemu_icount_bias);

    int64_t icount = icount_get_raw_locked() + bias;
#if ICOUNT_DIAGNOSTICS
    int64_t high_water = icount_track_high_water(icount);
#endif

    if( icount == lastIcount ) return (int64_t)lastTime;

#if ICOUNT_DIAGNOSTICS
    int64_t previousIcount = lastIcount;
    double previousTime = lastTime;
    int previousWriterTid = lastTimeWriterTid;
    int currentTid = qemu_get_thread_id();
#endif
    double executed = icount - lastIcount;
    double newTime = lastTime + (executed * ps_per_inst)/1000;

#if ICOUNT_DIAGNOSTICS
    if( icount < previousIcount || newTime < previousTime )
    {
        printf("QEMU ICOUNT TIME REGRESSION: thread=%d previous_thread=%d cpu=%p icount=%lld previous_icount=%lld raw_icount=%lld bias=%lld high_water=%lld ps_per_inst=%.3f time_ns=%.3f previous_time_ns=%.3f\n",
               currentTid, previousWriterTid, current_cpu, (long long)icount,
               (long long)previousIcount, (long long)(icount - bias),
               (long long)bias, (long long)high_water, ps_per_inst,
               newTime, previousTime);
        fflush( stdout );
    }
#endif

    lastTime = newTime;
    lastIcount = icount;
#if ICOUNT_DIAGNOSTICS
    lastTimeWriterTid = currentTid;
#endif

    //printf( "Qemu: icount_get_locked %li %li\n", timers_state.qemu_icount_bias, icount );

    return (int64_t)newTime ; // icount_to_ns(icount );
    //return (int64_t)newTime;
}

int64_t icount_get_raw(void)
{
    /* icount_get_raw_locked() can account instructions on the current CPU. */
    seqlock_write_lock(&timers_state.vm_clock_seqlock,
                       &timers_state.vm_clock_lock);
    int64_t icount = icount_get_raw_locked();
    seqlock_write_unlock(&timers_state.vm_clock_seqlock,
                         &timers_state.vm_clock_lock);
    return icount;
}

/* Return the virtual CPU time, based on the instruction counter.  */
int64_t icount_get_ns(void)
{
    /* icount_get_ns_locked() advances shared conversion state; serialize it. */
    seqlock_write_lock(&timers_state.vm_clock_seqlock,
                       &timers_state.vm_clock_lock);
    int64_t time_ns = icount_get_ns_locked();
    seqlock_write_unlock(&timers_state.vm_clock_seqlock,
                         &timers_state.vm_clock_lock);

    return time_ns;
}

int64_t icount_get(void)
{
    return icount_get_ns();
}

uint64_t icount_get_ps(void)
{
    //CPUState *cpu = current_cpu;

    //if( cpu && cpu->running )
    //{
    //    int64_t executed = icount_get_executed(cpu);
    //    cpu->icount_budget -= executed;
    //    timers_state.qemu_icount += executed;
    //}
    //double icDoub = timers_state.qemu_icount;
    //icDoub *= m_arena->ps_per_inst; //+ timers_state.qemu_icount_bias; // + icount_to_ns(icount);

    //return (uint64_t)icDoub;

    return icount_get_ns() * 1000;
}

int64_t icount_to_ns( int64_t icount )
{
    double newTime =  (icount * icount_get_ps_per_inst())/1000;
    printf( "Qemu: icount_to_ns");
    return (int64_t)newTime;
}

/*
 * Correlation between real and virtual time is always going to be
 * fairly approximate, so ignore small variation.
 * When the guest is idle real and virtual time will be aligned in
 * the IO wait loop.
 */
#define ICOUNT_WOBBLE (NANOSECONDS_PER_SECOND / 10)

static void icount_adjust(void)
{
    printf("Qemu: icount_adjust ------------------------------------\n");
    return;

    int64_t cur_time;
    int64_t cur_icount;
    int64_t delta;

    /* If the VM is not running, then do nothing.  */
    if( !runstate_is_running()) return;

    seqlock_write_lock(&timers_state.vm_clock_seqlock, &timers_state.vm_clock_lock);
    cur_time = REPLAY_CLOCK_LOCKED(REPLAY_CLOCK_VIRTUAL_RT, cpu_get_clock_locked());
    cur_icount = icount_get_ns_locked();

    delta = cur_icount - cur_time;
    /* FIXME: This is a very crude algorithm, somewhat prone to oscillation.  */
    if( delta > 0
        && timers_state.last_delta + ICOUNT_WOBBLE < delta * 2
        && timers_state.icount_time_shift > 0) {
        /* The guest is getting too far ahead.  Slow time down.  */
        qatomic_set(&timers_state.icount_time_shift, timers_state.icount_time_shift - 1);
    }
    if( delta < 0
        && timers_state.last_delta - ICOUNT_WOBBLE > delta * 2
        && timers_state.icount_time_shift < MAX_ICOUNT_SHIFT) {
        /* The guest is getting too far behind.  Speed time up.  */
        qatomic_set(&timers_state.icount_time_shift, timers_state.icount_time_shift + 1);
    }
    timers_state.last_delta = delta;
    qatomic_set_i64( &timers_state.qemu_icount_bias,
                    cur_icount - (timers_state.qemu_icount * timers_state.icount_time_shift));

    seqlock_write_unlock(&timers_state.vm_clock_seqlock, &timers_state.vm_clock_lock);
}

static void icount_adjust_rt(void *opaque)
{
    timer_mod(timers_state.icount_rt_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL_RT) + 1000);
    icount_adjust();
}

static void icount_adjust_vm(void *opaque)
{
    timer_mod(timers_state.icount_vm_timer,
                   qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                   NANOSECONDS_PER_SECOND / 10);
    icount_adjust();
}

int64_t icount_round(int64_t count)
{
    //int shift = qatomic_read(&timers_state.icount_time_shift);
    //int64_t round = (count + (1 << shift) - 1) >> shift;
    //if( psPerInst == 0 )
    //{
    //    psPerInst = m_arena->ps_per_inst;
    //    //printf( "Qemu: icount_round psPerInst == 0 %f\n", psPerInst ); fflush( stdout );
    //}
    double icDoub = ((double)count*1000)/icount_get_ps_per_inst();
    int64_t rCount = icDoub+1;
    //printf("Qemu icount_round. %f %li %li\n", m_arena->ps_per_inst, count, rCount  );

    return rCount; //count/14+1;//rCount; // round;
}

static void icount_warp_rt(void)
{
    printf("Qemu: icount_warp_rt ------------------------------------\n");
    return;

    unsigned seq;
    int64_t warp_start;

    /*
     * The icount_warp_timer is rescheduled soon after vm_clock_warp_start
     * changes from -1 to another value, so the race here is okay.
     */
    do {
        seq = seqlock_read_begin(&timers_state.vm_clock_seqlock);
        warp_start = timers_state.vm_clock_warp_start;
    } while (seqlock_read_retry(&timers_state.vm_clock_seqlock, seq));

    if( warp_start == -1) return;

    seqlock_write_lock(&timers_state.vm_clock_seqlock,
                       &timers_state.vm_clock_lock);
    if( runstate_is_running()) {
        int64_t clock = REPLAY_CLOCK_LOCKED(REPLAY_CLOCK_VIRTUAL_RT, cpu_get_clock_locked());
        int64_t warp_delta;

        warp_delta = clock - timers_state.vm_clock_warp_start;
        if( icount_enabled() == ICOUNT_ADAPTATIVE) {
            /*
             * In adaptive mode, do not let QEMU_CLOCK_VIRTUAL run too far
             * ahead of real time (it might already be ahead so careful not
             * to go backwards).
             */
            int64_t cur_icount = icount_get_ns_locked();
            int64_t delta = clock - cur_icount;

            if( delta < 0) delta = 0;
            warp_delta = MIN(warp_delta, delta);
        }
        qatomic_set_i64(&timers_state.qemu_icount_bias, timers_state.qemu_icount_bias + warp_delta);
    }
    timers_state.vm_clock_warp_start = -1;
    seqlock_write_unlock(&timers_state.vm_clock_seqlock, &timers_state.vm_clock_lock);

    if( qemu_clock_expired(QEMU_CLOCK_VIRTUAL)) qemu_clock_notify(QEMU_CLOCK_VIRTUAL);
}

static void icount_timer_cb(void *opaque)
{
    /*
     * No need for a checkpoint because the timer already synchronizes
     * with CHECKPOINT_CLOCK_VIRTUAL_RT.
     */
    icount_warp_rt();
}

void icount_start_warp_timer(void)
{
    int64_t clock;
    int64_t deadline;

    assert(icount_enabled());

    /*
     * Nothing to do if the VM is stopped: QEMU_CLOCK_VIRTUAL timers
     * do not fire, so computing the deadline does not make sense.
     */
    if( !runstate_is_running()) return;

    /* Never advance virtual time while QEMU waits for SimulIDE (handshake
     * spin): SimulIDE sees the time frozen at the request instant.
     * Remember the dropped warp so simuSpinEnd() can wake the main loop. */
    if( simuSpinActive() ) {
        m_warpSkipped = 1;
        return;
    }

    if( replay_mode == REPLAY_MODE_PLAY)
    {
        /* warp clock deterministically in record/replay mode */
        if( !replay_checkpoint(CHECKPOINT_CLOCK_WARP_START)) {
            /*
             * vCPU is sleeping and warp can't be started.
             * It is probably a race condition:
             * notification sent to vCPU was processed in advance and vCPU went to sleep.
             * Therefore we have to wake it up for doing something.
             */
            if( replay_has_event()) {
                qemu_clock_notify(QEMU_CLOCK_VIRTUAL);
            }
            return;
        }
    }else{
        //CPUState *cpu = current_cpu;
        //if( !cpu_thread_is_idle( cpu ) ) return
        if( !all_cpu_threads_idle()) {
            //printf( "Qemu: icount_start_warp_timer !all_cpu_threads_idle\n" ); fflush( stdout );
            return;
        }

        if( qtest_enabled()) {
            /* When testing, qtest commands advance icount.  */
            return;
        }

        replay_checkpoint(CHECKPOINT_CLOCK_WARP_START);
    }

    /* We want to use the earliest deadline from ALL vm_clocks */
    clock = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL_RT );
    //printf( "Qemu: icount_start_warp_timer %li\n", clock ); fflush( stdout );

    if( icount_get_ps_per_inst() != m_arena->ps_per_inst )
    {
        /// printf( "Qemu: icount_start_warp_timer psPerInst changed %f %f %li\n", ps_per_inst, m_arena->ps_per_inst, clock ); fflush( stdout );
        icount_set_ps_per_inst(m_arena->ps_per_inst);
    }
    //else { printf( "Qemu: icount_start_warp_timer %li\n", clock ); fflush( stdout ); }

    deadline = qemu_clock_deadline_ns_all( QEMU_CLOCK_VIRTUAL, ~QEMU_TIMER_ATTR_EXTERNAL );
    if( deadline < 0) {
        if( !icount_sleep) {
            warn_report_once("icount sleep disabled and no active timers");
        }
        return;
    }

    if( deadline > 0) {
        /*
         * Ensure QEMU_CLOCK_VIRTUAL proceeds even when the virtual CPU goes to
         * sleep.  Otherwise, the CPU might be waiting for a future timer
         * interrupt to wake it up, but the interrupt never comes because
         * the vCPU isn't running any insns and thus doesn't advance the
         * QEMU_CLOCK_VIRTUAL.
         */
        if( !icount_sleep) { // ------------------------------------------------------------------------
            /*
             * We never let VCPUs sleep in no sleep icount mode.
             * If there is a pending QEMU_CLOCK_VIRTUAL timer we just advance
             * to the next QEMU_CLOCK_VIRTUAL event and notify it.
             * It is useful when we want a deterministic execution time,
             * isolated from host latencies.
             */
            //printf( "Qemu: icount_start_warp_timer %li %li\n", timers_state.qemu_icount_bias, deadline ); fflush( stdout );

            seqlock_write_lock(&timers_state.vm_clock_seqlock, &timers_state.vm_clock_lock);
            qatomic_set_i64( &timers_state.qemu_icount_bias, timers_state.qemu_icount_bias + deadline ); // ------------------
            seqlock_write_unlock(&timers_state.vm_clock_seqlock, &timers_state.vm_clock_lock);

            qemu_clock_notify(QEMU_CLOCK_VIRTUAL);
        } else {
            /*
             * We do stop VCPUs and only advance QEMU_CLOCK_VIRTUAL after some
             * "real" time, (related to the time left until the next event) has
             * passed. The QEMU_CLOCK_VIRTUAL_RT clock will do this.
             * This avoids that the warps are visible externally; for example,
             * you will not be sending network packets continuously instead of
             * every 100ms.
             */
            seqlock_write_lock(&timers_state.vm_clock_seqlock, &timers_state.vm_clock_lock);
            if( timers_state.vm_clock_warp_start == -1
                || timers_state.vm_clock_warp_start > clock) {
                timers_state.vm_clock_warp_start = clock;
            }
            seqlock_write_unlock(&timers_state.vm_clock_seqlock, &timers_state.vm_clock_lock);
            timer_mod_anticipate(timers_state.icount_warp_timer, clock + deadline);
        }
    } else if( deadline == 0) {
        qemu_clock_notify(QEMU_CLOCK_VIRTUAL);
    }
}

void icount_account_warp_timer(void)
{
    if( !icount_sleep) {
        return;
    }

    /*
     * Nothing to do if the VM is stopped: QEMU_CLOCK_VIRTUAL timers
     * do not fire, so computing the deadline does not make sense.
     */
    if( !runstate_is_running()) return;

    replay_async_events();

    /* warp clock deterministically in record/replay mode */
    if( !replay_checkpoint(CHECKPOINT_CLOCK_WARP_ACCOUNT)) {
        return;
    }

    timer_del(timers_state.icount_warp_timer);
    icount_warp_rt();
}

bool icount_configure(QemuOpts *opts, Error **errp)
{
    const char *option = qemu_opt_get(opts, "shift");
    bool sleep = qemu_opt_get_bool(opts, "sleep", true);
    bool align = qemu_opt_get_bool(opts, "align", false);
    long time_shift = -1;

    if( !option) {
        if( qemu_opt_get(opts, "align") != NULL) {
            error_setg(errp, "Please specify shift option when using align");
            return false;
        }
        return true;
    }

    if( align && !sleep) {
        error_setg(errp, "align=on and sleep=off are incompatible");
        return false;
    }

    if( strcmp(option, "auto") != 0) {
        if( qemu_strtol(option, NULL, 0, &time_shift) < 0
            || time_shift < 0 || time_shift > MAX_ICOUNT_SHIFT) {
            error_setg(errp, "icount: Invalid shift value");
            return false;
        }
    } else if( icount_align_option) {
        error_setg(errp, "shift=auto and align=on are incompatible");
        return false;
    } else if( !icount_sleep) {
        error_setg(errp, "shift=auto and sleep=off are incompatible");
        return false;
    }

    icount_sleep = sleep;
    if( icount_sleep) {
        timers_state.icount_warp_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL_RT,
                                         icount_timer_cb, NULL);
    }

    icount_align_option = align;

    if( time_shift >= 0) {
        timers_state.icount_time_shift = time_shift;
        icount_enable_precise();
        return true;
    }

    icount_enable_adaptive();

    /*
     * 125MIPS seems a reasonable initial guess at the guest speed.
     * It will be corrected fairly quickly anyway.
     */
    timers_state.icount_time_shift = 3;

    /*
     * Have both realtime and virtual time triggers for speed adjustment.
     * The realtime trigger catches emulated time passing too slowly,
     * the virtual time trigger catches emulated time passing too fast.
     * Realtime triggers occur even when idle, so use them less frequently
     * than VM triggers.
     */
    timers_state.vm_clock_warp_start = -1;
    timers_state.icount_rt_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL_RT,
                                   icount_adjust_rt, NULL);
    timer_mod(timers_state.icount_rt_timer,
                   qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL_RT) + 1000);
    timers_state.icount_vm_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                        icount_adjust_vm, NULL);
    timer_mod(timers_state.icount_vm_timer,
                   qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                   NANOSECONDS_PER_SECOND / 10);
    return true;
}

void icount_notify_exit(void)
{
    assert(icount_enabled());

    if( current_cpu) {
        qemu_cpu_kick(current_cpu);
        qemu_clock_notify(QEMU_CLOCK_VIRTUAL);
    }
}
