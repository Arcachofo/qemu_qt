/*
 * ESP32-S3 GPIO emulation
 *
 * Copyright (c) 2023 Espressif Systems (Shanghai) Co. Ltd.
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/hw.h"
#include "hw/sysbus.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "hw/xtensa/esp32s3/esp32s3_gpio.h"
#include "system/simuliface.h"

/* The S3 GPIO peripheral is at 0x60004000; the arena uses low 20-bit addresses. */
#define ESP32S3_GPIO_BRIDGE_BASE       0x00044000

/* Register offsets relative to DR_REG_GPIO_BASE. */
#define GPIO_OUT_REG                   0x004
#define GPIO_OUT_W1TS_REG              0x008
#define GPIO_OUT_W1TC_REG              0x00c
#define GPIO_OUT1_REG                  0x010
#define GPIO_OUT1_W1TS_REG             0x014
#define GPIO_OUT1_W1TC_REG             0x018
#define GPIO_ENABLE_REG                0x020
#define GPIO_ENABLE_W1TS_REG           0x024
#define GPIO_ENABLE_W1TC_REG           0x028
#define GPIO_ENABLE1_REG               0x02c
#define GPIO_ENABLE1_W1TS_REG          0x030
#define GPIO_ENABLE1_W1TC_REG          0x034
#define GPIO_STRAP_REG                 0x038
#define GPIO_IN_REG                    0x03c
#define GPIO_IN1_REG                   0x040
#define GPIO_STATUS_REG                0x044
#define GPIO_STATUS_W1TS_REG           0x048
#define GPIO_STATUS_W1TC_REG           0x04c
#define GPIO_STATUS1_REG               0x050
#define GPIO_STATUS1_W1TS_REG          0x054
#define GPIO_STATUS1_W1TC_REG          0x058
#define GPIO_PCPU_INT_REG              0x05c
#define GPIO_PCPU_NMI_INT_REG          0x060
#define GPIO_PCPU_INT1_REG             0x068
#define GPIO_PCPU_NMI_INT1_REG         0x06c
#define GPIO_PIN_REG_BASE              0x074
#define GPIO_FUNC_IN_SEL_CFG_BASE      0x154
#define GPIO_FUNC_OUT_SEL_CFG_BASE     0x554

/* The S3 interrupt enable bits are shared by both CPU cores. */
#define GPIO_PIN_INT_TYPE_SHIFT        7
#define GPIO_PIN_INT_TYPE_MASK         0x7
#define GPIO_PIN_INT_ENA_GPIO          BIT(13)
#define GPIO_PIN_INT_ENA_NMI           BIT(14)

static uint32_t esp32s3_gpio_pin_irq_mask(ESP32S3GPIOState *s, uint bank, uint32_t enable)
{
    uint32_t mask = 0;
    uint start = bank ? 32 : 0;
    uint end = bank ? ESP32S3_GPIO_PIN_COUNT : 32;

    for (uint pin = start; pin < end; pin++) {
        uint bit = pin - start;
        uint32_t pin_reg = s->gpio_pin[pin];
        if ((pin_reg & enable) && (s->gpio_status[bank] & BIT(bit))) {
            mask |= BIT(bit);
        }
    }
    return mask;
}

static void esp32s3_gpio_update_irq(ESP32S3GPIOState *s)
{
    for (uint bank = 0; bank < ESP32S3_GPIO_BANK_COUNT; bank++) {
        bool irq = esp32s3_gpio_pin_irq_mask(s, bank, GPIO_PIN_INT_ENA_GPIO) != 0;
        bool nmi = esp32s3_gpio_pin_irq_mask(s, bank, GPIO_PIN_INT_ENA_NMI ) != 0;
        qemu_set_irq(s->irq[bank], irq);
        qemu_set_irq(s->nmi_irq[bank], nmi);
    }
}

static void esp32s3_gpio_latch_input_irq(ESP32S3GPIOState *s, uint pin, bool old_value, bool new_value)
{
    uint bank = pin / 32;
    uint bit = pin % 32;
    uint32_t pin_reg = s->gpio_pin[pin];
    uint int_type = (pin_reg >> GPIO_PIN_INT_TYPE_SHIFT) &
                            GPIO_PIN_INT_TYPE_MASK;
    bool triggered;

    switch (int_type) {
    case 1: /* Rising edge */
        triggered = !old_value && new_value;
        break;
    case 2: /* Falling edge */
        triggered = old_value && !new_value;
        break;
    case 3: /* Any edge */
        triggered = old_value != new_value;
        break;
    case 4: /* Low level */
        triggered = !new_value;
        break;
    case 5: /* High level */
        triggered = new_value;
        break;
    default:
        triggered = false;
        break;
    }

    if (triggered && (pin_reg & (GPIO_PIN_INT_ENA_GPIO |
                                 GPIO_PIN_INT_ENA_NMI))) {
        s->gpio_status[bank] |= BIT(bit);
    }
}

static void esp32s3_gpio_latch_active_levels(ESP32S3GPIOState *s)
{
    for (uint pin = 0; pin < ESP32S3_GPIO_PIN_COUNT; pin++) {
        uint bank = pin / 32;
        uint bit = pin % 32;
        uint32_t pin_reg = s->gpio_pin[pin];
        uint int_type = (pin_reg >> GPIO_PIN_INT_TYPE_SHIFT) & GPIO_PIN_INT_TYPE_MASK;
        bool input = (s->gpio_in[bank] & BIT(bit)) != 0;

        if (((int_type == 4 && !input) || (int_type == 5 && input)) &&
            (pin_reg & (GPIO_PIN_INT_ENA_GPIO | GPIO_PIN_INT_ENA_NMI))) {
            s->gpio_status[bank] |= BIT(bit);
        }
    }
}

static uint32_t esp32s3_gpio_read_inputs(ESP32S3GPIOState *s, uint bank)
{
    uint32_t old_input = s->gpio_in[bank];
    uint32_t new_input = old_input;
    hwaddr input_reg = bank ? GPIO_IN1_REG : GPIO_IN_REG;

    new_input = readReg(ESP32S3_GPIO_BRIDGE_BASE + input_reg) & ESP32S3_GPIO_BANK_MASK(bank);

    s->gpio_in[bank] = new_input;
    uint start = bank ? 32 : 0;
    uint end = bank ? ESP32S3_GPIO_PIN_COUNT : 32;
    for (uint pin = start; pin < end; pin++) {
        uint bit = pin - start;
        bool old_value = (old_input & BIT(bit)) != 0;
        bool new_value = (new_input & BIT(bit)) != 0;
        if (old_value != new_value)
            esp32s3_gpio_latch_input_irq(s, pin, old_value, new_value);
    }

    esp32s3_gpio_latch_active_levels(s);
    esp32s3_gpio_update_irq(s);
    return new_input;
}

static uint64_t esp32s3_gpio_read(void *opaque, hwaddr addr, uint size)
{
    ESP32S3GPIOState *s = ESP32S3_GPIO(opaque);

    switch (addr) {
    case GPIO_OUT_REG:           return s->gpio_out[0];
    case GPIO_OUT1_REG:          return s->gpio_out[1];
    case GPIO_ENABLE_REG:        return s->gpio_enable[0];
    case GPIO_ENABLE1_REG:       return s->gpio_enable[1];
    case GPIO_STRAP_REG:         return s->strap_mode;
    case GPIO_IN_REG:            return esp32s3_gpio_read_inputs(s, 0);
    case GPIO_IN1_REG:           return esp32s3_gpio_read_inputs(s, 1);
    case GPIO_STATUS_REG:        return s->gpio_status[0];
    case GPIO_STATUS1_REG:       return s->gpio_status[1];
    case GPIO_PCPU_INT_REG:      return esp32s3_gpio_pin_irq_mask(s, 0, GPIO_PIN_INT_ENA_GPIO);
    case GPIO_PCPU_NMI_INT_REG:  return esp32s3_gpio_pin_irq_mask(s, 0, GPIO_PIN_INT_ENA_NMI);
    case GPIO_PCPU_INT1_REG:     return esp32s3_gpio_pin_irq_mask(s, 1, GPIO_PIN_INT_ENA_GPIO);
    case GPIO_PCPU_NMI_INT1_REG: return esp32s3_gpio_pin_irq_mask(s, 1, GPIO_PIN_INT_ENA_NMI);
    default: break;
    }

    if (addr >= GPIO_PIN_REG_BASE && addr < GPIO_FUNC_IN_SEL_CFG_BASE - 8) {
        uint pin = (addr - GPIO_PIN_REG_BASE) / sizeof(uint32_t);
        if (pin < ESP32S3_GPIO_REG_PIN_COUNT) return s->gpio_pin[pin];
    } else if (addr >= GPIO_FUNC_IN_SEL_CFG_BASE
            && addr < GPIO_FUNC_OUT_SEL_CFG_BASE) {
        uint func = (addr - GPIO_FUNC_IN_SEL_CFG_BASE) / sizeof(uint32_t);
        if (func < ARRAY_SIZE(s->gpio_in_sel)) return s->gpio_in_sel[func];
    } else if (addr >= GPIO_FUNC_OUT_SEL_CFG_BASE) {
        uint pin = (addr - GPIO_FUNC_OUT_SEL_CFG_BASE) / sizeof(uint32_t);
        if (pin < ESP32S3_GPIO_REG_PIN_COUNT) return s->gpio_out_sel[pin];
    }

    qemu_log_mask(LOG_GUEST_ERROR, "%s: unsupported read at 0x%" HWADDR_PRIx "\n", TYPE_ESP32S3_GPIO, addr);
    return 0;
}

static void write_OUT(ESP32S3GPIOState *s, uint bank, uint32_t value)
{
    uint32_t mask = ESP32S3_GPIO_BANK_MASK(bank);
    value &= mask;

    if( s->gpio_out[bank] == value ) return;
    s->gpio_out[bank] = value;

    uint64_t base = bank ? GPIO_OUT1_REG : GPIO_OUT_REG;
    writeReg( ESP32S3_GPIO_BRIDGE_BASE+base , s->gpio_out[bank]);
}

static void write_ENABLE(ESP32S3GPIOState *s, uint bank, uint32_t value )
{
    uint32_t mask = ESP32S3_GPIO_BANK_MASK(bank);
    value &= mask;

    if( s->gpio_enable[bank] == value ) return;
    s->gpio_enable[bank] = value;

    uint64_t base = bank ? GPIO_ENABLE1_REG : GPIO_ENABLE_REG;
    writeReg( ESP32S3_GPIO_BRIDGE_BASE +base, s->gpio_enable[bank]);
}

static void esp32s3_gpio_write_status(ESP32S3GPIOState *s, uint bank, hwaddr addr, uint32_t value)
{
    hwaddr base = bank ? GPIO_STATUS1_REG : GPIO_STATUS_REG;
    uint32_t mask = ESP32S3_GPIO_BANK_MASK(bank);

    if (addr == base) s->gpio_status[bank] = value & mask;
    else if (addr == base + 4) s->gpio_status[bank] |= value & mask;
    else {
        s->gpio_status[bank] &= ~(value & mask);
        esp32s3_gpio_latch_active_levels(s); /* An active level interrupt becomes pending again after clearing. */
    }
    esp32s3_gpio_update_irq(s);
}

static void esp32s3_gpio_write(void *opaque, hwaddr addr, uint64_t value, uint size)
{
    ESP32S3GPIOState *s = ESP32S3_GPIO(opaque);
    uint32_t val = value;

    switch (addr) {
    case GPIO_OUT_REG:          write_OUT(    s, 0,                   val); return;
    case GPIO_OUT_W1TS_REG:     write_OUT(    s, 0, s->gpio_out[0] |  val); return;
    case GPIO_OUT_W1TC_REG:     write_OUT(    s, 0, s->gpio_out[0] & ~val); return;
    case GPIO_OUT1_REG:         write_OUT(    s, 1,                   val); return;
    case GPIO_OUT1_W1TS_REG:    write_OUT(    s, 1, s->gpio_out[1] |  val); return;
    case GPIO_OUT1_W1TC_REG:    write_OUT(    s, 1, s->gpio_out[1] & ~val); return;
    case GPIO_ENABLE_REG:       write_ENABLE( s, 0,                      val); return;
    case GPIO_ENABLE_W1TS_REG:  write_ENABLE( s, 0, s->gpio_enable[0] |  val); return;
    case GPIO_ENABLE_W1TC_REG:  write_ENABLE( s, 0, s->gpio_enable[0] & ~val); return;
    case GPIO_ENABLE1_REG:      write_ENABLE( s, 1,                      val); return;
    case GPIO_ENABLE1_W1TS_REG: write_ENABLE( s, 1, s->gpio_enable[1] |  val); return;
    case GPIO_ENABLE1_W1TC_REG: write_ENABLE( s, 1, s->gpio_enable[1] & ~val); return;
    case GPIO_STATUS_REG:
    case GPIO_STATUS_W1TS_REG:
    case GPIO_STATUS_W1TC_REG: esp32s3_gpio_write_status(s, 0, addr, val); return;
    case GPIO_STATUS1_REG:
    case GPIO_STATUS1_W1TS_REG:
    case GPIO_STATUS1_W1TC_REG: esp32s3_gpio_write_status(s, 1, addr, val); return;
    default: break;
    }

    if (addr >= GPIO_PIN_REG_BASE && addr < GPIO_FUNC_IN_SEL_CFG_BASE - 8) {
        uint pin = (addr - GPIO_PIN_REG_BASE) / sizeof(uint32_t);
        if (pin < ESP32S3_GPIO_REG_PIN_COUNT) {
            s->gpio_pin[pin] = val;
            if (pin < ESP32S3_GPIO_PIN_COUNT) writeReg( ESP32S3_GPIO_BRIDGE_BASE +addr, val);
            esp32s3_gpio_latch_active_levels(s);
            esp32s3_gpio_update_irq(s);
            return;
        }
    } else if (addr >= GPIO_FUNC_IN_SEL_CFG_BASE &&
               addr < GPIO_FUNC_OUT_SEL_CFG_BASE) {
        uint func = (addr - GPIO_FUNC_IN_SEL_CFG_BASE) / sizeof(uint32_t);
        if (func < ARRAY_SIZE(s->gpio_in_sel)) {
            s->gpio_in_sel[func] = val;
            writeReg( ESP32S3_GPIO_BRIDGE_BASE +addr, val);
            return;
        }
    } else if (addr >= GPIO_FUNC_OUT_SEL_CFG_BASE) {
        uint pin = (addr - GPIO_FUNC_OUT_SEL_CFG_BASE) / sizeof(uint32_t);
        if (pin < ESP32S3_GPIO_REG_PIN_COUNT) {
            s->gpio_out_sel[pin] = val;
            if (pin < ESP32S3_GPIO_PIN_COUNT) writeReg( ESP32S3_GPIO_BRIDGE_BASE +addr, val);
            return;
        }
    }

    qemu_log_mask(LOG_GUEST_ERROR,  "%s: unsupported write at 0x%" HWADDR_PRIx " value=0x%" PRIx64 "\n", TYPE_ESP32S3_GPIO, addr, value);
}

static const MemoryRegionOps esp32s3_gpio_ops = {
    .read = esp32s3_gpio_read,
    .write = esp32s3_gpio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32s3_gpio_reset(DeviceState *dev)
{
    ESP32S3GPIOState *s = ESP32S3_GPIO(dev);

    memset(s->gpio_out, 0, sizeof(s->gpio_out));
    memset(s->gpio_enable, 0, sizeof(s->gpio_enable));
    memset(s->gpio_in, 0, sizeof(s->gpio_in));
    memset(s->gpio_status, 0, sizeof(s->gpio_status));
    memset(s->gpio_pin, 0, sizeof(s->gpio_pin));
    memset(s->gpio_in_sel, 0, sizeof(s->gpio_in_sel));
    memset(s->gpio_out_sel, 0, sizeof(s->gpio_out_sel));
    esp32s3_gpio_update_irq(s);
}

static Property esp32s3_gpio_properties[] = {
    DEFINE_PROP_UINT32("strap_mode", ESP32S3GPIOState, strap_mode, ESP32S3_STRAP_MODE_FLASH_BOOT),
    DEFINE_PROP_END_OF_LIST(),
};

static void esp32s3_gpio_init(Object *obj)
{
    ESP32S3GPIOState *s = ESP32S3_GPIO(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    s->strap_mode = ESP32S3_STRAP_MODE_FLASH_BOOT;
    memory_region_init_io(&s->iomem, obj, &esp32s3_gpio_ops, s, TYPE_ESP32S3_GPIO, 0x1000);
    sysbus_init_mmio(sbd, &s->iomem);
    for (uint i = 0; i < ESP32S3_GPIO_BANK_COUNT; i++) {
        sysbus_init_irq(sbd, &s->irq[i]);
        sysbus_init_irq(sbd, &s->nmi_irq[i]);
    }
}

static void esp32s3_gpio_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, esp32s3_gpio_reset);
    device_class_set_props(dc, esp32s3_gpio_properties);
}

static const TypeInfo esp32s3_gpio_info = {
    .name = TYPE_ESP32S3_GPIO,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ESP32S3GPIOState),
    .instance_init = esp32s3_gpio_init,
    .class_init = esp32s3_gpio_class_init,
    .class_size = sizeof(ESP32S3GPIOClass),
};

static void esp32s3_gpio_register_types(void)
{
    type_register_static(&esp32s3_gpio_info);
}

type_init(esp32s3_gpio_register_types)
