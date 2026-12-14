/*
 * Copyright (c) 2011, Max Filippov, Open Source and Linux Lab.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *     * Redistributions of source code must retain the above copyright
 *       notice, this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above copyright
 *       notice, this list of conditions and the following disclaimer in the
 *       documentation and/or other materials provided with the distribution.
 *     * Neither the name of the Open Source and Linux Lab nor the
 *       names of its contributors may be used to endorse or promote products
 *       derived from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY
 * DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 * (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 * LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 * ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 * SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "qemu/osdep.h"
#include "cpu.h"
#include "exec/helper-proto.h"
#include "exec/page-protection.h"
#include "qemu/host-utils.h"
#include "exec/exec-all.h"
#include "qemu/atomic.h"
#include "qemu/timer.h"
#include "qemu/log.h"
#include "exec/address-spaces.h"

#ifndef CONFIG_USER_ONLY

void HELPER(update_ccount)(CPUXtensaState *env)
{
    XtensaCPU *cpu = env_archcpu(env);
    uint64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    env->ccount_time = now;
    env->sregs[CCOUNT] = env->ccount_base +
        (uint32_t)clock_ns_to_ticks(cpu->clock, now - env->time_base);
}

void HELPER(trace_intenable)(CPUXtensaState *env, uint32_t pc, uint32_t v)
{
    qemu_log_mask(LOG_ESP_XTENSA, "xtensa-intenable: pc=0x%08x INTENABLE "
                  "0x%08x -> 0x%08x INTSET=0x%08x PS=0x%08x\n", pc,
                  env->sregs[INTENABLE], v, env->sregs[INTSET],
                  env->sregs[PS]);
}

void HELPER(trace_fiq_pc)(CPUXtensaState *env, uint32_t pc)
{
    static uint64_t hits;

    hits++;
    /* Log the first 32 instructions in wDev_ProcessFiq in full, then sample
     * the program counter every 65536 instructions while it runs. */
    if (pc == 0x40102ddc) {
        /* Inputs of the NULL check at 0x40102fd3: global ptr at 0x3ff20014
         * and the enable flag byte at 0x3ffe98d5. */
        uint32_t gptr = 0;
        uint8_t flag = 0;

        address_space_read(&address_space_memory, 0x3ff20014,
                           MEMTXATTRS_UNSPECIFIED, &gptr, sizeof(gptr));
        address_space_read(&address_space_memory, 0x3ffe98d5,
                           MEMTXATTRS_UNSPECIFIED, &flag, sizeof(flag));
        gptr = le32_to_cpu(gptr);

        qemu_log_mask(LOG_ESP_XTENSA, "xtensa-fiq-entry: hits=%" PRIu64 " "
                      "PS=0x%08x INTENABLE=0x%08x INTSET=0x%08x "
                      "ptr3ff20014=0x%08x flag98d5=%u\n", hits,
                      env->sregs[PS], env->sregs[INTENABLE],
                      env->sregs[INTSET], gptr, flag);
    } else if (hits <= 32 || (hits & 0xffff) == 0) {
        qemu_log_mask(LOG_ESP_XTENSA, "xtensa-fiq: hits=%" PRIu64 " pc=0x%08x "
                      "PS=0x%08x INTENABLE=0x%08x INTSET=0x%08x\n", hits, pc,
                      env->sregs[PS], env->sregs[INTENABLE],
                      env->sregs[INTSET]);
    }
}

static const struct {
    uint32_t pc;
    const char *name;
} esp_trace_fns[] = {
    { 0x4021e6c8, "scan_start" },
    { 0x4021e988, "scan_cancel" },
    { 0x4021edcc, "scan_connect_state" },
    { 0x4021f250, "scan_parse_beacon" },
    { 0x4021f648, "sta_status_set" },
    { 0x4021fa40, "sta_input" },
    { 0x40101e54, "pp_post" },
    { 0x40101ed4, "pp_post2" },
    { 0x40100148, "ets_post" },
    { 0x40105120, "lmacRxDone" },
    { 0x40103394, "AppendRxBlocks.callx1" },
    { 0x401034d6, "AppendRxBlocks.callx2" },
    { 0x40103587, "AppendRxBlocks.callx3" },
    { 0x40000dd0, "ets_task" },
    { 0x40000e04, "ets_run" },
    { 0x40000e24, "ets_post_rom" },
    { 0x4023b7e0, "system_os_task" },
};

bool esp_trace_fn_pc(uint32_t pc)
{
    for (size_t i = 0; i < sizeof(esp_trace_fns) / sizeof(esp_trace_fns[0]); i++) {
        if (esp_trace_fns[i].pc == pc) {
            return true;
        }
    }
    return false;
}

void HELPER(trace_fn)(CPUXtensaState *env, uint32_t pc)
{
    for (size_t i = 0; i < sizeof(esp_trace_fns) / sizeof(esp_trace_fns[0]); i++) {
        if (esp_trace_fns[i].pc == pc) {
            qemu_log_mask(LOG_ESP_XTENSA, "xtensa-fn: %s a0=0x%08x a2=0x%08x "
                          "a3=0x%08x a4=0x%08x PS=0x%08x INTENABLE=0x%08x\n",
                          esp_trace_fns[i].name, env->regs[0], env->regs[2],
                          env->regs[3], env->regs[4], env->sregs[PS],
                          env->sregs[INTENABLE]);
        }
    }
}

void HELPER(trace_l1_entry)(CPUXtensaState *env, uint32_t pc)
{
    qemu_log_mask(LOG_ESP_XTENSA, "xtensa-l1: entry pc=0x%08x INTSET=0x%08x "
                  "INTENABLE=0x%08x PS=0x%08x EPC1=0x%08x\n", pc,
                  env->sregs[INTSET], env->sregs[INTENABLE],
                  env->sregs[PS], env->sregs[EPC1]);
}

void HELPER(wsr_ccount)(CPUXtensaState *env, uint32_t v)
{
    int i;

    HELPER(update_ccount)(env);
    env->ccount_base += v - env->sregs[CCOUNT];
    for (i = 0; i < env->config->nccompare; ++i) {
        HELPER(update_ccompare)(env, i);
    }
}

void HELPER(update_ccompare)(CPUXtensaState *env, uint32_t i)
{
    XtensaCPU *cpu = env_archcpu(env);
    uint64_t dcc;

    qatomic_and(&env->sregs[INTSET],
               ~(1u << env->config->timerint[i]));
    HELPER(update_ccount)(env);
    dcc = (uint64_t)(env->sregs[CCOMPARE + i] - env->sregs[CCOUNT] - 1) + 1;
    timer_mod(env->ccompare[i].timer,
              env->ccount_time + clock_ticks_to_ns(cpu->clock, dcc));
    env->yield_needed = 1;
}

/*!
 * Check vaddr accessibility/cache attributes and raise an exception if
 * specified by the ATOMCTL SR.
 *
 * Note: local memory exclusion is not implemented
 */
void HELPER(check_atomctl)(CPUXtensaState *env, uint32_t pc, uint32_t vaddr)
{
    uint32_t paddr, page_size, access;
    uint32_t atomctl = env->sregs[ATOMCTL];
    int rc = xtensa_get_physical_addr(env, true, vaddr, 1,
            xtensa_get_cring(env), &paddr, &page_size, &access);

    /*
     * s32c1i never causes LOAD_PROHIBITED_CAUSE exceptions,
     * see opcode description in the ISA
     */
    if (rc == 0 &&
            (access & (PAGE_READ | PAGE_WRITE)) != (PAGE_READ | PAGE_WRITE)) {
        rc = STORE_PROHIBITED_CAUSE;
    }

    if (rc) {
        HELPER(exception_cause_vaddr)(env, pc, rc, vaddr);
    }

    /*
     * When data cache is not configured use ATOMCTL bypass field.
     * See ISA, 4.3.12.4 The Atomic Operation Control Register (ATOMCTL)
     * under the Conditional Store Option.
     */
    if (!xtensa_option_enabled(env->config, XTENSA_OPTION_DCACHE)) {
        access = PAGE_CACHE_BYPASS;
    }

    switch (access & PAGE_CACHE_MASK) {
    case PAGE_CACHE_WB:
        atomctl >>= 2;
        /* fall through */
    case PAGE_CACHE_WT:
        atomctl >>= 2;
        /* fall through */
    case PAGE_CACHE_BYPASS:
        if ((atomctl & 0x3) == 0) {
            HELPER(exception_cause_vaddr)(env, pc,
                    LOAD_STORE_ERROR_CAUSE, vaddr);
        }
        break;

    case PAGE_CACHE_ISOLATE:
        HELPER(exception_cause_vaddr)(env, pc,
                LOAD_STORE_ERROR_CAUSE, vaddr);
        break;

    default:
        break;
    }
}

void HELPER(check_exclusive)(CPUXtensaState *env, uint32_t pc, uint32_t vaddr,
                             uint32_t is_write)
{
    uint32_t paddr, page_size, access;
    uint32_t atomctl = env->sregs[ATOMCTL];
    int rc = xtensa_get_physical_addr(env, true, vaddr, is_write,
                                      xtensa_get_cring(env), &paddr,
                                      &page_size, &access);

    if (rc) {
        HELPER(exception_cause_vaddr)(env, pc, rc, vaddr);
    }

    /* When data cache is not configured use ATOMCTL bypass field. */
    if (!xtensa_option_enabled(env->config, XTENSA_OPTION_DCACHE)) {
        access = PAGE_CACHE_BYPASS;
    }

    switch (access & PAGE_CACHE_MASK) {
    case PAGE_CACHE_WB:
        atomctl >>= 2;
        /* fall through */
    case PAGE_CACHE_WT:
        atomctl >>= 2;
        /* fall through */
    case PAGE_CACHE_BYPASS:
        if ((atomctl & 0x3) == 0) {
            HELPER(exception_cause_vaddr)(env, pc,
                                          EXCLUSIVE_ERROR_CAUSE, vaddr);
        }
        break;

    case PAGE_CACHE_ISOLATE:
        HELPER(exception_cause_vaddr)(env, pc,
                LOAD_STORE_ERROR_CAUSE, vaddr);
        break;

    default:
        break;
    }
}

void HELPER(wsr_memctl)(CPUXtensaState *env, uint32_t v)
{
    if (xtensa_option_enabled(env->config, XTENSA_OPTION_ICACHE)) {
        if (extract32(v, MEMCTL_IUSEWAYS_SHIFT, MEMCTL_IUSEWAYS_LEN) >
            env->config->icache_ways) {
            deposit32(v, MEMCTL_IUSEWAYS_SHIFT, MEMCTL_IUSEWAYS_LEN,
                      env->config->icache_ways);
        }
    }
    if (xtensa_option_enabled(env->config, XTENSA_OPTION_DCACHE)) {
        if (extract32(v, MEMCTL_DUSEWAYS_SHIFT, MEMCTL_DUSEWAYS_LEN) >
            env->config->dcache_ways) {
            deposit32(v, MEMCTL_DUSEWAYS_SHIFT, MEMCTL_DUSEWAYS_LEN,
                      env->config->dcache_ways);
        }
        if (extract32(v, MEMCTL_DALLOCWAYS_SHIFT, MEMCTL_DALLOCWAYS_LEN) >
            env->config->dcache_ways) {
            deposit32(v, MEMCTL_DALLOCWAYS_SHIFT, MEMCTL_DALLOCWAYS_LEN,
                      env->config->dcache_ways);
        }
    }
    env->sregs[MEMCTL] = v & env->config->memctl_mask;
}

#endif

uint32_t HELPER(rer)(CPUXtensaState *env, uint32_t addr)
{
#ifndef CONFIG_USER_ONLY
    return address_space_ldl(env->address_space_er, addr,
                             MEMTXATTRS_UNSPECIFIED, NULL);
#else
    return 0;
#endif
}

void HELPER(wer)(CPUXtensaState *env, uint32_t data, uint32_t addr)
{
#ifndef CONFIG_USER_ONLY
    address_space_stl(env->address_space_er, addr, data,
                      MEMTXATTRS_UNSPECIFIED, NULL);
#endif
}
