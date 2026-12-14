/*
 * ESP32-S3 Clocks definition
 *
 * Copyright (c) 2024 Espressif Systems (Shanghai) Co. Ltd.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "hw/hw.h"
#include "hw/sysbus.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "hw/xtensa/esp32s3/esp32s3_clk.h"
#include "hw/xtensa/esp32s3/esp32s3_clk_defs.h"
#include "system/simuliface.h"

#define CLOCK_DEBUG      0
#define CLOCK_WARNING    0

#define ESP32S3_XTAL_FREQ_HZ      40000000U
#define ESP32S3_RC_FAST_FREQ_HZ   17500000U   /* SOC_CLK_RC_FAST_FREQ_APPROX (ESP-IDF) */
#define ESP32S3_APB_PLL_FREQ_HZ   80000000U

/* Derive CPU and APB frequency from SYSTEM_SYSCLK_CONF / SYSTEM_CPU_PER_CONF
 * (same selects as ESP-IDF clk_tree_ll.h) and report changes to SimulIDE. */
static void esp32s3_clock_update_freq(ESP32S3ClockState *s)
{
    uint32_t cpu_hz;
    uint32_t apb_hz;
    uint32_t src = FIELD_EX32(s->sysclk, SYSTEM_SYSCLK_CONF, SOC_CLK_SEL);

    if (src == ESP32S3_CLK_SEL_PLL) {
        /* CPUPERIOD_SEL: 0 = 80 MHz, 1 = 160 MHz, 2 = 240 MHz (from PLL) */
        static const uint32_t cpu_mhz[] = { 80, 160, 240 };
        uint32_t sel = FIELD_EX32(s->cpuperconf, SYSTEM_CPU_PER_CONF, CPUPERIOD_SEL);
        if (sel >= ARRAY_SIZE(cpu_mhz)) {
            return;     /* Undefined selection, keep the previous frequency */
        }
        cpu_hz = cpu_mhz[sel] * 1000000U;
        apb_hz = ESP32S3_APB_PLL_FREQ_HZ;
    } else if (src == ESP32S3_CLK_SEL_RCFAST) {
        cpu_hz = apb_hz = ESP32S3_RC_FAST_FREQ_HZ;
    } else {
        cpu_hz = apb_hz = ESP32S3_XTAL_FREQ_HZ;
    }

    if (cpu_hz == s->cpu_freq_hz && apb_hz == s->apb_freq_hz) {
        return;
    }
    s->cpu_freq_hz = cpu_hz;
    s->apb_freq_hz = apb_hz;
    updtSimuFreq(cpu_hz, apb_hz);
}

static uint32_t esp32s3_read_cpu_intr(ESP32S3ClockState *s, uint32_t index)
{
    return (s->levels >> index) & 1;
}


static void esp32s3_write_cpu_intr(ESP32S3ClockState *s, uint32_t index, uint32_t value)
{
    const uint32_t field = FIELD_EX32(value, SYSTEM_CPU_INTR_FROM_CPU_0, CPU_INTR_FROM_CPU_0);
    if (field) {
        s->levels |= BIT(index);
        qemu_set_irq(s->irqs[index], 1);
    } else {
        s->levels &= ~BIT(index);
        qemu_set_irq(s->irqs[index], 0);
    }
}

static uint32_t esp32s3_clock_get_ext_dev_enc_dec_ctrl(ESP32S3ClockState *s)
{
    return s->sys_ext_dev_enc_dec_ctrl;
}

static uint64_t esp32s3_clock_read(void *opaque, hwaddr addr, unsigned int size)
{
    ESP32S3ClockState *s = ESP32S3_CLOCK(opaque);
    uint64_t r = 0;

    switch(addr) {
        case A_SYSTEM_CORE_1_CONTROL_1_REG:
                r = s->app_cpu_addr;
            break;
        case A_SYSTEM_CPU_PER_CONF:
            r = s->cpuperconf;
#if CLOCK_DEBUG
            info_report("[CLK] READ CPU_PER_CONF=0x%08x", (uint32_t)r);
#endif
            break;
        case A_SYSTEM_SYSCLK_CONF:
            r = s->sysclk;
#if CLOCK_DEBUG
            info_report("[CLK] READ SYSCLK_CONF=0x%08x SOC_CLK_SEL=%u",
                        (uint32_t)r,
                        (uint32_t)FIELD_EX32(s->sysclk, SYSTEM_SYSCLK_CONF, SOC_CLK_SEL));
#endif
            break;
        case A_SYSTEM_CPU_INTR_FROM_CPU_0:
        case A_SYSTEM_CPU_INTR_FROM_CPU_1:
        case A_SYSTEM_CPU_INTR_FROM_CPU_2:
        case A_SYSTEM_CPU_INTR_FROM_CPU_3:
            r = esp32s3_read_cpu_intr(s, (addr - A_SYSTEM_CPU_INTR_FROM_CPU_0) / sizeof(uint32_t));
            break;
        case A_SYSTEM_EXTERNAL_DEVICE_ENCRYPT_DECRYPT_CONTROL:
            r = s->sys_ext_dev_enc_dec_ctrl;
            break;
        default:
#if CLOCK_WARNING
            warn_report("[CLOCK] Unsupported read from %08lx\n", addr);
#endif
            break;
    }
    return r;
}

static void esp32s3_clock_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned int size)
{
    ESP32S3ClockState *s = ESP32S3_CLOCK(opaque);

    switch(addr) {
        case A_SYSTEM_CORE_1_CONTROL_1_REG:
                s->app_cpu_addr = (uint32_t)value;
            break;
        case A_SYSTEM_CPU_PER_CONF:
            s->cpuperconf = (uint32_t)value;
#if CLOCK_DEBUG
            info_report("[CLK] WRITE CPU_PER_CONF=0x%08x", (uint32_t)value);
#endif
            esp32s3_clock_update_freq(s);
            break;
        case A_SYSTEM_SYSCLK_CONF:
            s->sysclk = (uint32_t)value;
#if CLOCK_DEBUG
            info_report("[CLK] WRITE SYSCLK_CONF=0x%08x SOC_CLK_SEL=%u",
                        (uint32_t)value,
                        (uint32_t)FIELD_EX32(s->sysclk, SYSTEM_SYSCLK_CONF, SOC_CLK_SEL));
#endif
            esp32s3_clock_update_freq(s);
            break;
        case A_SYSTEM_CPU_INTR_FROM_CPU_0:
        case A_SYSTEM_CPU_INTR_FROM_CPU_1:
        case A_SYSTEM_CPU_INTR_FROM_CPU_2:
        case A_SYSTEM_CPU_INTR_FROM_CPU_3:
            esp32s3_write_cpu_intr(s, (addr - A_SYSTEM_CPU_INTR_FROM_CPU_0) / sizeof(uint32_t), value);
            break;
        case A_SYSTEM_EXTERNAL_DEVICE_ENCRYPT_DECRYPT_CONTROL:
            s->sys_ext_dev_enc_dec_ctrl = value;
            break;
        default:
#if CLOCK_WARNING
            warn_report("[CLOCK] Unsupported write to %08lx (%08lx)\n", addr, value);
#endif
            break;
    }
}

static const MemoryRegionOps esp32s3_clock_ops = {
    .read =  esp32s3_clock_read,
    .write = esp32s3_clock_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32s3_clock_reset(DeviceState *dev)
{
    ESP32S3ClockState *s = ESP32S3_CLOCK(dev);
    /* On board reset, set the proper clocks and dividers */
    s->sysclk = ( 1 << R_SYSTEM_SYSCLK_CONF_PRE_DIV_CNT_SHIFT) |
                (ESP32S3_CLK_SEL_PLL << R_SYSTEM_SYSCLK_CONF_SOC_CLK_SEL_SHIFT) |
                (40 << R_SYSTEM_SYSCLK_CONF_CLK_XTAL_FREQ_SHIFT) |
                ( 1 << R_SYSTEM_SYSCLK_CONF_CLK_DIV_EN_SHIFT);

    /* Divider for PLL clock and APB  frequency */
    s->cpuperconf = (ESP32S3_PERIOD_SEL_80 << R_SYSTEM_CPU_PER_CONF_CPUPERIOD_SEL_SHIFT) |
                    (ESP32S3_FREQ_SEL_PLL_480 << R_SYSTEM_CPU_PER_CONF_PLL_FREQ_SEL_SHIFT);

    /* Force the next clock write to be reported to SimulIDE */
    s->cpu_freq_hz = 0;
    s->apb_freq_hz = 0;
    simuSetApbFreq(ESP32S3_APB_PLL_FREQ_HZ);

    /* Initialize the IRQs */
    s->levels = 0;
    for (int i = 0 ; i < ESP32S3_SYSTEM_CPU_INTR_COUNT; i++) {
        qemu_irq_lower(s->irqs[i]);
    }
}

static void esp32s3_clock_realize(DeviceState *dev, Error **errp)
{
    /* Initialize the registers */
    esp32s3_clock_reset(dev);
}

static void esp32s3_clock_init(Object *obj)
{
    ESP32S3ClockState *s = ESP32S3_CLOCK(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &esp32s3_clock_ops, s,
                          TYPE_ESP32S3_CLOCK, A_SYSTEM_COMB_PVT_ERR_HVT_SITE3 + sizeof(uint32_t));
    sysbus_init_mmio(sbd, &s->iomem);

    /* Initialize the output IRQ lines used to manually trigger interrupts */
    for (uint64_t i = 0; i < ESP32S3_SYSTEM_CPU_INTR_COUNT; i++) {
        sysbus_init_irq(sbd, &s->irqs[i]);
    }
}

static void esp32s3_clock_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ESP32S3ClockClass* esp32s3_clock = ESP32S3_CLOCK_CLASS(klass);

    device_class_set_legacy_reset(dc, esp32s3_clock_reset);
    dc->realize = esp32s3_clock_realize;

    esp32s3_clock->get_ext_dev_enc_dec_ctrl = esp32s3_clock_get_ext_dev_enc_dec_ctrl;
}

static const TypeInfo esp32s3_cache_info = {
    .name = TYPE_ESP32S3_CLOCK,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ESP32S3ClockState),
    .instance_init = esp32s3_clock_init,
    .class_init = esp32s3_clock_class_init,
    .class_size = sizeof(ESP32S3ClockClass)
};

static void esp32s3_cache_register_types(void)
{
    type_register_static(&esp32s3_cache_info);
}

type_init(esp32s3_cache_register_types)
