/*
 * Espressif RISC-V CPU extension used by the ESP32-C3 machine.
 *
 * Copyright (c) 2023 Espressif Systems (Shanghai) Co. Ltd.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/timer.h"
#include "qemu/error-report.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "sysemu/reset.h"
#include "esp_cpu.h"

#define BIT_SET(reg, bit) ((reg) & BIT(bit))
#define CLEAR_BIT(reg, bit) ((reg) &= ~BIT(bit))
#define SET_BIT(reg, bit) ((reg) |= BIT(bit))

#define ESP_CPU_CSR_PCER_M   0x7e0
#define ESP_CPU_CSR_PCMR_M   0x7e1
#define ESP_CPU_CSR_MCYCLE_M 0x7e2
#define ESP_CPU_CSR_TSELECT  0x7a0
#define ESP_CPU_CSR_TCONTROL 0x7a5
#define ESP_CPU_CSR_PCER_U   0x800
#define ESP_CPU_CSR_PCMR_U   0x801
#define ESP_CPU_CSR_MCYCLE_U 0x802

static RISCVException esp_cpu_csr_predicate(CPURISCVState *env, int csrno)
{
    return RISCV_EXCP_NONE;
}

static uint64_t esp_cpu_get_cycles(ESPCPUCycleCounter *cc)
{
    uint64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t diff = 0;

    if (cc->former_time) {
        assert(cc->divider != 0);
        uint64_t elapsed_ps = (now - cc->former_time) * 1000 +
                              cc->former_rem_cycles;
        diff = elapsed_ps / cc->divider;
        cc->former_rem_cycles = elapsed_ps % cc->divider;
    }
    cc->former_time = now;
    cc->cycles += diff;
    return cc->cycles;
}

static EspRISCVCPU *esp_cpu_from_env(CPURISCVState *env)
{
    RISCVCPU *cpu = container_of(env, RISCVCPU, env);
    return ESP_CPU(cpu);
}

static RISCVException esp_cpu_csr_read(CPURISCVState *env, int csrno,
                                       target_ulong *value)
{
    EspRISCVCPU *cpu = esp_cpu_from_env(env);

    if (csrno == ESP_CPU_CSR_MCYCLE_U) {
        *value = esp_cpu_get_cycles(&cpu->cc_user);
    } else if (csrno == ESP_CPU_CSR_MCYCLE_M) {
        *value = esp_cpu_get_cycles(&cpu->cc_machine);
    } else if (csrno < ESP_CPU_CSR_TSELECT || csrno > ESP_CPU_CSR_TCONTROL) {
        *value = 0;
    }
    return RISCV_EXCP_NONE;
}

static RISCVException esp_cpu_csr_write(CPURISCVState *env, int csrno,
                                        target_ulong value)
{
    EspRISCVCPU *cpu = esp_cpu_from_env(env);

    if (csrno == ESP_CPU_CSR_MCYCLE_U) {
        cpu->cc_user.cycles = value;
    } else if (csrno == ESP_CPU_CSR_MCYCLE_M) {
        cpu->cc_machine.cycles = value;
    }
    return RISCV_EXCP_NONE;
}

static riscv_csr_operations esp_cpu_csr_ops = {
    .predicate = esp_cpu_csr_predicate,
    .read = esp_cpu_csr_read,
    .write = esp_cpu_csr_write,
};

static void esp_cpu_irq_handler(void *opaque, int irq, int level)
{
    EspRISCVCPU *cpu = opaque;

    assert(irq <= ESP_CPU_INT_LINES);
    if (!irq) {
        return;
    }
    if (level) {
        SET_BIT(cpu->irq_lines, irq);
    } else {
        CLEAR_BIT(cpu->irq_lines, irq);
    }
    if (cpu->irq_lines) {
        qemu_irq_raise(cpu->parent_irq);
    } else {
        qemu_irq_lower(cpu->parent_irq);
    }
}

static uint32_t esp_cpu_select_irq_cause(EspRISCVCPU *cpu)
{
    for (uint32_t irq = 1; irq <= ESP_CPU_INT_LINES; irq++) {
        if (BIT_SET(cpu->irq_lines, irq)) {
            return irq;
        }
    }
    return 0;
}

static bool esp_cpu_exec_interrupt(CPUState *cs, int interrupt_request)
{
    EspRISCVCPU *cpu = ESP_CPU(cs);
    EspRISCVCPUClass *klass = ESP_CPU_GET_CLASS(cpu);
    uint32_t cause = esp_cpu_select_irq_cause(cpu);

    if (!cause || !klass->parent_exec_interrupt(cs, interrupt_request)) {
        return false;
    }

    CPURISCVState *env = &cpu->parent_obj.env;
    bool vectored = (env->mtvec & 3) == 1;
    env->mcause = RISCV_EXCP_INT_FLAG | cause;
    env->pc = (env->mtvec >> 2 << 2) + (vectored ? cause * 4 : 0);
    return true;
}

static void esp_cpu_reset(void *opaque)
{
    EspRISCVCPU *cpu = opaque;

    cpu->irq_lines = 0;
    qemu_irq_lower(cpu->parent_irq);
    cpu_reset(CPU(cpu));
}

static void esp_cpu_realize(DeviceState *dev, Error **errp)
{
    EspRISCVCPU *cpu = ESP_CPU(dev);
    EspRISCVCPUClass *klass = ESP_CPU_GET_CLASS(dev);

    cpu->parent_obj.env.mhartid = cpu->hartid_base;
    qemu_register_reset(esp_cpu_reset, cpu);
    klass->parent_realize(dev, errp);
    if (riscv_cpu_claim_interrupts(&cpu->parent_obj, MIP_MEIP) < 0) {
        error_report("MIP_MEIP already claimed");
        exit(1);
    }
}

static struct TCGCPUOps esp_cpu_tcg_ops;

static void esp_cpu_init(Object *obj)
{
    EspRISCVCPU *cpu = ESP_CPU(obj);
    RISCVCPU *riscv_cpu = RISCV_CPU(obj);
    CPURISCVState *env = &riscv_cpu->env;
    EspRISCVCPUClass *klass = ESP_CPU_GET_CLASS(obj);
    CPUClass *cc = CPU_CLASS(klass);

    env->misa_mxl = MXL_RV32;
    env->misa_ext_mask = env->misa_ext = RVI | RVM | RVC;
    riscv_cpu->cfg.ext_zawrs = false;
    riscv_cpu->cfg.ext_zfa = false;

    memcpy(&esp_cpu_tcg_ops, cc->tcg_ops, sizeof(esp_cpu_tcg_ops));
    klass->parent_exec_interrupt = esp_cpu_tcg_ops.cpu_exec_interrupt;
    esp_cpu_tcg_ops.cpu_exec_interrupt = esp_cpu_exec_interrupt;
    cc->tcg_ops = &esp_cpu_tcg_ops;

    qdev_init_gpio_in_named_with_opaque(DEVICE(cpu), esp_cpu_irq_handler, cpu,
                                        ESP_CPU_IRQ_LINES_NAME,
                                        ESP_CPU_INT_LINES + 1);
    cpu->parent_irq = qdev_get_gpio_in(DEVICE(cpu), IRQ_M_EXT);

    riscv_set_csr_ops(CSR_USTATUS, &esp_cpu_csr_ops);
    riscv_set_csr_ops(CSR_UIE, &esp_cpu_csr_ops);
    riscv_set_csr_ops(CSR_UTVEC, &esp_cpu_csr_ops);
    riscv_set_csr_ops(CSR_USCRATCH, &esp_cpu_csr_ops);
    riscv_set_csr_ops(CSR_UEPC, &esp_cpu_csr_ops);
    riscv_set_csr_ops(CSR_UCAUSE, &esp_cpu_csr_ops);
    riscv_set_csr_ops(CSR_UTVAL, &esp_cpu_csr_ops);
    riscv_set_csr_ops(CSR_UIP, &esp_cpu_csr_ops);
    for (int csr = ESP_CPU_CSR_TSELECT; csr <= ESP_CPU_CSR_TCONTROL; csr++) {
        riscv_set_csr_ops(csr, &esp_cpu_csr_ops);
    }
    riscv_set_csr_ops(ESP_CPU_CSR_PCER_M, &esp_cpu_csr_ops);
    riscv_set_csr_ops(ESP_CPU_CSR_PCMR_M, &esp_cpu_csr_ops);
    riscv_set_csr_ops(ESP_CPU_CSR_MCYCLE_M, &esp_cpu_csr_ops);
    riscv_set_csr_ops(ESP_CPU_CSR_PCER_U, &esp_cpu_csr_ops);
    riscv_set_csr_ops(ESP_CPU_CSR_PCMR_U, &esp_cpu_csr_ops);
    riscv_set_csr_ops(ESP_CPU_CSR_MCYCLE_U, &esp_cpu_csr_ops);

    cpu->cc_machine.divider = 6250;
    cpu->cc_user.divider = 6250;
}

static Property esp_cpu_properties[] = {
    DEFINE_PROP_UINT32("hartid-base", EspRISCVCPU, hartid_base, 0),
    DEFINE_PROP_END_OF_LIST(),
};

static void esp_cpu_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    EspRISCVCPUClass *cpu_class = ESP_CPU_CLASS(klass);

    device_class_set_props(dc, esp_cpu_properties);
    device_class_set_parent_realize(dc, esp_cpu_realize,
                                    &cpu_class->parent_realize);
}

static const TypeInfo esp_cpu_type_info = {
    .name = TYPE_ESP_RISCV_CPU,
    .parent = TYPE_RISCV_CPU_BASE32,
    .instance_size = sizeof(EspRISCVCPU),
    .instance_align = __alignof__(EspRISCVCPU),
    .instance_init = esp_cpu_init,
    .class_size = sizeof(EspRISCVCPUClass),
    .class_init = esp_cpu_class_init,
};

static void esp_cpu_register_types(void)
{
    type_register_static(&esp_cpu_type_info);
}

type_init(esp_cpu_register_types)
