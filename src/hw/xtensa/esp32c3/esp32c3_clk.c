/*
 * ESP32-C3 CPU Clock and Reset emulation
 *
 * Copyright (c) 2023 Espressif Systems (Shanghai) Co. Ltd.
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
#include "hw/xtensa/esp32c3/esp32c3_clk.h"
#include "hw/xtensa/esp32c3/esp32c3_clk_defs.h"


#define CLOCK_DEBUG      0
#define CLOCK_WARNING    0
#define SYSCON_TRACE     0

#define ESP32C3_SYSCON_WIFI_CLK_EN 0x014
#define ESP32C3_SYSCON_WIFI_RST_EN 0x018
#define ESP32C3_SYSCON_WIFI_CLK_EN_RESET 0xfffce030

static uint32_t esp32c3_read_cpu_intr(ESP32C3ClockState *s, uint32_t index)
{
    return (s->levels >> index) & 1;
}


static void esp32c3_write_cpu_intr(ESP32C3ClockState *s, uint32_t index, uint32_t value)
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

static uint32_t esp32c3_clock_get_ext_dev_enc_dec_ctrl(ESP32C3ClockState *s)
{
    return s->sys_ext_dev_enc_dec_ctrl;
}

static uint64_t esp32c3_clock_read(void *opaque, hwaddr addr, unsigned int size)
{
    ESP32C3ClockState *s = ESP32C3_CLOCK(opaque);
    uint64_t r = 0;

    switch(addr) {
        case A_SYSTEM_CPU_PER_CONF:
            r = s->cpuperconf;
            break;
        case A_SYSTEM_SYSCLK_CONF:
            r = s->sysclk;
            break;
        case A_SYSTEM_CPU_INTR_FROM_CPU_0:
        case A_SYSTEM_CPU_INTR_FROM_CPU_1:
        case A_SYSTEM_CPU_INTR_FROM_CPU_2:
        case A_SYSTEM_CPU_INTR_FROM_CPU_3:
            r = esp32c3_read_cpu_intr(s, (addr - A_SYSTEM_CPU_INTR_FROM_CPU_0) / sizeof(uint32_t));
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

static void esp32c3_clock_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned int size)
{
    ESP32C3ClockState *s = ESP32C3_CLOCK(opaque);

    switch(addr) {
        case A_SYSTEM_CPU_INTR_FROM_CPU_0:
        case A_SYSTEM_CPU_INTR_FROM_CPU_1:
        case A_SYSTEM_CPU_INTR_FROM_CPU_2:
        case A_SYSTEM_CPU_INTR_FROM_CPU_3:
            esp32c3_write_cpu_intr(s, (addr - A_SYSTEM_CPU_INTR_FROM_CPU_0) / sizeof(uint32_t), value);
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

static uint64_t esp32c3_syscon_read(void *opaque, hwaddr addr,
                                   unsigned int size)
{
    ESP32C3ClockState *s = ESP32C3_CLOCK(opaque);

    if (size != 4 || (addr & 3)) {
        return 0;
    }

    switch (addr) {
    case ESP32C3_SYSCON_WIFI_CLK_EN:
#if SYSCON_TRACE
        qemu_log("esp32c3-syscon: WIFI_CLK_EN -> 0x%08x\n",
                 s->wifi_clk_en);
#endif
        return s->wifi_clk_en;
    case ESP32C3_SYSCON_WIFI_RST_EN:
#if SYSCON_TRACE
        qemu_log("esp32c3-syscon: WIFI_RST_EN -> 0x%08x\n",
                 s->wifi_rst_en);
#endif
        return s->wifi_rst_en;
    default:
        return 0;
    }
}

static void esp32c3_syscon_write(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned int size)
{
    ESP32C3ClockState *s = ESP32C3_CLOCK(opaque);

    if (size != 4 || (addr & 3)) {
        return;
    }

    switch (addr) {
    case ESP32C3_SYSCON_WIFI_CLK_EN:
        s->wifi_clk_en = value;
#if SYSCON_TRACE
        qemu_log("esp32c3-syscon: WIFI_CLK_EN <- 0x%08x\n",
                 s->wifi_clk_en);
#endif
        break;
    case ESP32C3_SYSCON_WIFI_RST_EN:
        s->wifi_rst_en = value;
#if SYSCON_TRACE
        qemu_log("esp32c3-syscon: WIFI_RST_EN <- 0x%08x\n",
                 s->wifi_rst_en);
#endif
        break;
    default:
        break;
    }
}

static const MemoryRegionOps esp32c3_clock_ops = {
    .read =  esp32c3_clock_read,
    .write = esp32c3_clock_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static const MemoryRegionOps esp32c3_syscon_ops = {
    .read = esp32c3_syscon_read,
    .write = esp32c3_syscon_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32c3_clock_reset(DeviceState *dev)
{
    ESP32C3ClockState *s = ESP32C3_CLOCK(dev);
    /* On board reset, set the proper clocks and dividers */
    s->sysclk = ( 1 << R_SYSTEM_SYSCLK_CONF_PRE_DIV_CNT_SHIFT) |
                (ESP32C3_CLK_SEL_PLL << R_SYSTEM_SYSCLK_CONF_SOC_CLK_SEL_SHIFT) |
                (40 << R_SYSTEM_SYSCLK_CONF_CLK_XTAL_FREQ_SHIFT) |
                ( 1 << R_SYSTEM_SYSCLK_CONF_CLK_DIV_EN_SHIFT);

    /* Divider for PLL clock and APB  frequency */
    s->cpuperconf = (ESP32C3_PERIOD_SEL_80 << R_SYSTEM_CPU_PER_CONF_CPUPERIOD_SEL_SHIFT) |
                    (ESP32C3_FREQ_SEL_PLL_480 << R_SYSTEM_CPU_PER_CONF_PLL_FREQ_SEL_SHIFT);

    /* ESP-IDF 5.5 C3 SYSCON reset values. */
    s->wifi_clk_en = ESP32C3_SYSCON_WIFI_CLK_EN_RESET;
    s->wifi_rst_en = 0;

    /* Initialize the IRQs */
    s->levels = 0;
    for (int i = 0 ; i < ESP32C3_SYSTEM_CPU_INTR_COUNT; i++) {
        qemu_irq_lower(s->irqs[i]);
    }
}

static void esp32c3_clock_realize(DeviceState *dev, Error **errp)
{
    /* Initialize the registers */
    esp32c3_clock_reset(dev);
}

static void esp32c3_clock_init(Object *obj)
{
    ESP32C3ClockState *s = ESP32C3_CLOCK(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &esp32c3_clock_ops, s,
                          TYPE_ESP32C3_CLOCK, A_SYSTEM_COMB_PVT_ERR_HVT_SITE3 + sizeof(uint32_t));
    sysbus_init_mmio(sbd, &s->iomem);

    /* The Wi-Fi clock/reset registers occupy the first 0x20 bytes of SYSCON. */
    memory_region_init_io(&s->syscon_iomem, obj, &esp32c3_syscon_ops, s,
                          "esp32c3-syscon-wifi-clock", 0x020);
    sysbus_init_mmio(sbd, &s->syscon_iomem);

    /* Initialize the output IRQ lines used to manually trigger interrupts */
    for (uint64_t i = 0; i < ESP32C3_SYSTEM_CPU_INTR_COUNT; i++) {
        sysbus_init_irq(sbd, &s->irqs[i]);
    }
}

static void esp32c3_clock_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ESP32C3ClockClass* esp32c3_clock = ESP32C3_CLOCK_CLASS(klass);

    dc->legacy_reset = esp32c3_clock_reset;
    dc->realize = esp32c3_clock_realize;

    esp32c3_clock->get_ext_dev_enc_dec_ctrl = esp32c3_clock_get_ext_dev_enc_dec_ctrl;
}

static const TypeInfo esp32c3_cache_info = {
    .name = TYPE_ESP32C3_CLOCK,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ESP32C3ClockState),
    .instance_init = esp32c3_clock_init,
    .class_init = esp32c3_clock_class_init,
    .class_size = sizeof(ESP32C3ClockClass)
};

static void esp32c3_cache_register_types(void)
{
    type_register_static(&esp32c3_cache_info);
}

type_init(esp32c3_cache_register_types)
