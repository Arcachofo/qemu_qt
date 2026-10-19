/*
 * Espressif RISC-V CPU extension used by the ESP32-C3 machine.
 *
 * Copyright (c) 2023 Espressif Systems (Shanghai) Co. Ltd.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include "cpu.h"
#include "hw/core/tcg-cpu-ops.h"

#define ESP_CPU_IRQ_LINES_NAME "espressif-cpu-irq-lines"
#define TYPE_ESP_RISCV_CPU "espressif-riscv-cpu"
#define ESP_CPU(obj) OBJECT_CHECK(EspRISCVCPU, (obj), TYPE_ESP_RISCV_CPU)
#define ESP_CPU_GET_CLASS(obj) \
    OBJECT_GET_CLASS(EspRISCVCPUClass, (obj), TYPE_ESP_RISCV_CPU)
#define ESP_CPU_CLASS(klass) \
    OBJECT_CLASS_CHECK(EspRISCVCPUClass, (klass), TYPE_ESP_RISCV_CPU)

#define ESP_CPU_INT_LINES 31

typedef struct ESPCPUCycleCounter {
    uint64_t former_time;
    uint64_t former_rem_cycles;
    uint64_t cycles;
    uint64_t divider;
} ESPCPUCycleCounter;

typedef struct EspRISCVCPU {
    RISCVCPU parent_obj;
    ESPCPUCycleCounter cc_user;
    ESPCPUCycleCounter cc_machine;
    uint32_t hartid_base;
    qemu_irq parent_irq;
    uint32_t irq_lines;
} EspRISCVCPU;

typedef struct EspRISCVCPUClass {
    RISCVCPUClass parent_class;
    DeviceRealize parent_realize;
    bool (*parent_exec_interrupt)(CPUState *cpu, int interrupt_request);
} EspRISCVCPUClass;
