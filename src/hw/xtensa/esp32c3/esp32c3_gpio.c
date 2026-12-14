/*
 * ESP32-C3 GPIO emulation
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
#include "hw/xtensa/esp32c3/esp32c3_gpio.h"
#include "system/simuliface.h"

/* The C3 GPIO peripheral is at 0x60004000; the arena uses the low 20 bits. */
#define ESP32C3_GPIO_BRIDGE_BASE 0x00004000

/* Register offsets relative to DR_REG_GPIO_BASE. */
#define GPIO_OUT_REG                 0x004
#define GPIO_OUT_W1TS_REG            0x008
#define GPIO_OUT_W1TC_REG            0x00c
#define GPIO_ENABLE_REG              0x020
#define GPIO_ENABLE_W1TS_REG         0x024
#define GPIO_ENABLE_W1TC_REG         0x028
#define GPIO_STRAP_REG               0x038
#define GPIO_IN_REG                  0x03c
#define GPIO_IN1_REG                 0x040
#define GPIO_STATUS_REG              0x044
#define GPIO_STATUS_W1TS_REG         0x048
#define GPIO_STATUS_W1TC_REG         0x04c
#define GPIO_PCPU_INT_REG            0x05c
#define GPIO_PCPU_NMI_INT_REG        0x060
#define GPIO_PIN_REG_BASE            0x074
#define GPIO_FUNC_IN_SEL_CFG_BASE    0x130
#define GPIO_FUNC_OUT_SEL_CFG_BASE   0x554

#define GPIO_PIN_INT_TYPE_SHIFT      7
#define GPIO_PIN_INT_TYPE_MASK       0x7
#define GPIO_PIN_INT_ENA_GPIO        BIT(13)
#define GPIO_PIN_INT_ENA_NMI         BIT(14)

static uint32_t esp32c3_gpio_pin_irq_mask(ESP32C3GPIOState *s, uint32_t enable)
{
    uint32_t mask = 0;

    for (int pin = 0; pin < ESP32C3_GPIO_PIN_COUNT; pin++) {
        uint32_t pin_reg = s->gpio_pin[pin];
        if ((pin_reg & enable) && (s->gpio_status & BIT(pin))) {
            mask |= BIT(pin);
        }
    }
    return mask;
}

static void esp32c3_gpio_update_irq(ESP32C3GPIOState *s)
{
    bool irq = esp32c3_gpio_pin_irq_mask(s, GPIO_PIN_INT_ENA_GPIO) != 0;
    bool nmi = esp32c3_gpio_pin_irq_mask(s, GPIO_PIN_INT_ENA_NMI) != 0;

    qemu_set_irq(s->irq, irq);
    qemu_set_irq(s->nmi_irq, nmi);
}

static void esp32c3_gpio_latch_input_irq(ESP32C3GPIOState *s,
                                         uint pin, bool old_value,
                                         bool new_value)
{
    uint32_t pin_reg = s->gpio_pin[pin];
    uint int_type = (pin_reg >> GPIO_PIN_INT_TYPE_SHIFT) & GPIO_PIN_INT_TYPE_MASK;
    bool triggered;

    switch (int_type) {
    case 1: triggered = !old_value && new_value;  break; /* Rising edge */
    case 2: triggered =  old_value && !new_value; break; /* Falling edge */
    case 3: triggered =  old_value != new_value;  break; /* Any edge */
    case 4: triggered = !new_value;               break; /* Low level */
    case 5: triggered =  new_value;               break; /* High level */
    default: triggered = false;                   break;
    }

    if (triggered && (pin_reg & (GPIO_PIN_INT_ENA_GPIO | GPIO_PIN_INT_ENA_NMI)))
        s->gpio_status |= BIT(pin);
}

static void esp32c3_gpio_latch_active_levels(ESP32C3GPIOState *s)
{
    for (uint pin = 0; pin < ESP32C3_GPIO_PIN_COUNT; pin++) {
        uint32_t pin_reg = s->gpio_pin[pin];
        uint int_type = (pin_reg >> GPIO_PIN_INT_TYPE_SHIFT) &
                                GPIO_PIN_INT_TYPE_MASK;
        bool input = (s->gpio_in & BIT(pin)) != 0;

        if (((int_type == 4 && !input) || (int_type == 5 && input)) &&
            (pin_reg & (GPIO_PIN_INT_ENA_GPIO | GPIO_PIN_INT_ENA_NMI))) {
            s->gpio_status |= BIT(pin);
        }
    }
}

static uint32_t esp32c3_gpio_read_inputs(ESP32C3GPIOState *s)
{
    uint32_t new_input = readReg(ESP32C3_GPIO_BRIDGE_BASE + GPIO_IN_REG) & ESP32C3_GPIO_MASK;

    if( s->gpio_in == new_input ) return;
    uint32_t old_input = s->gpio_in;
    s->gpio_in = new_input;

    for (uint pin = 0; pin < ESP32C3_GPIO_PIN_COUNT; pin++) {
        bool old_value = (old_input & BIT(pin)) != 0;
        bool new_value = (new_input & BIT(pin)) != 0;
        if (old_value != new_value)
            esp32c3_gpio_latch_input_irq(s, pin, old_value, new_value);
    }

    esp32c3_gpio_latch_active_levels(s);
    esp32c3_gpio_update_irq(s);
    return new_input;
}

static uint64_t esp32c3_gpio_read(void *opaque, hwaddr addr, uint size)
{
    ESP32C3GPIOState *s = ESP32C3_GPIO(opaque);

    if (addr < GPIO_PIN_REG_BASE) {
        switch (addr) {
        case GPIO_OUT_REG:          return s->gpio_out;
        case GPIO_ENABLE_REG:       return s->gpio_enable;
        case GPIO_STRAP_REG:        return s->strap_reg;
        case GPIO_IN_REG:           return esp32c3_gpio_read_inputs(s);
        case GPIO_IN1_REG:          return 0; /* GPIOs 0-21 fit in the first input register. */
        case GPIO_STATUS_REG:       return s->gpio_status;
        case GPIO_PCPU_INT_REG:     return esp32c3_gpio_pin_irq_mask(s, GPIO_PIN_INT_ENA_GPIO);
        case GPIO_PCPU_NMI_INT_REG: return esp32c3_gpio_pin_irq_mask(s, GPIO_PIN_INT_ENA_NMI);
        default: break;
        }
    } else if (addr < GPIO_FUNC_IN_SEL_CFG_BASE) {
        uint pin = (addr - GPIO_PIN_REG_BASE) / 4;
        if (pin < ESP32C3_GPIO_PIN_COUNT) return s->gpio_pin[pin];
    } else if (addr < GPIO_FUNC_OUT_SEL_CFG_BASE) {
        uint func = (addr - GPIO_FUNC_IN_SEL_CFG_BASE) / 4;
        if (func < ARRAY_SIZE(s->gpio_in_sel)) return s->gpio_in_sel[func];
    } else {
        uint pin = (addr - GPIO_FUNC_OUT_SEL_CFG_BASE) / 4;
        if (pin < ESP32C3_GPIO_PIN_COUNT) return s->gpio_out_sel[pin];
    }

    qemu_log_mask(LOG_GUEST_ERROR, "%s: unsupported read at 0x%" HWADDR_PRIx "\n", TYPE_ESP32C3_GPIO, addr);
    return 0;
}

static write_OUT( ESP32C3GPIOState *s, uint32_t val )
{
    if( val == s->gpio_out ) return;
    s->gpio_out = val;

    writeReg( ESP32C3_GPIO_BRIDGE_BASE+GPIO_OUT_REG, val );
}

static write_ENABLE( ESP32C3GPIOState *s, uint32_t val )
{
    if( val == s->gpio_enable ) return;
    s->gpio_enable = val;

    writeReg( ESP32C3_GPIO_BRIDGE_BASE+GPIO_ENABLE_REG, val );
}

static void esp32c3_gpio_write(void *opaque, hwaddr addr, uint64_t value, uint size)
{
    ESP32C3GPIOState *s = ESP32C3_GPIO(opaque);
    uint32_t val = value & ESP32C3_GPIO_MASK;

    switch (addr) {
    case GPIO_OUT_REG:         write_OUT( s,                val ); return;
    case GPIO_OUT_W1TS_REG:    write_OUT( s, s->gpio_out |  val ); return;
    case GPIO_OUT_W1TC_REG:    write_OUT( s, s->gpio_out & ~val ); return;
    case GPIO_ENABLE_REG:      write_ENABLE( s,                   val ); return;
    case GPIO_ENABLE_W1TS_REG: write_ENABLE( s, s->gpio_enable |  val ); return;
    case GPIO_ENABLE_W1TC_REG: write_ENABLE( s, s->gpio_enable & ~val ); return;
    case GPIO_STATUS_REG:
        s->gpio_status = val;
        esp32c3_gpio_update_irq(s);
        return;
    case GPIO_STATUS_W1TS_REG:
        s->gpio_status |= val;
        esp32c3_gpio_update_irq(s);
        return;
    case GPIO_STATUS_W1TC_REG:
        s->gpio_status &= ~val;
        /* A still-active level interrupt immediately becomes pending again. */
        esp32c3_gpio_latch_active_levels(s);
        esp32c3_gpio_update_irq(s);
        return;
    default: break;
    }

    if (addr >= GPIO_PIN_REG_BASE && addr < GPIO_FUNC_IN_SEL_CFG_BASE) {
        uint pin = (addr - GPIO_PIN_REG_BASE) / 4;
        if (pin < ESP32C3_GPIO_PIN_COUNT) {
            s->gpio_pin[pin] = val;
            writeReg( ESP32C3_GPIO_BRIDGE_BASE +addr, val);
            esp32c3_gpio_latch_active_levels(s);
            esp32c3_gpio_update_irq(s);
            return;
        }
    } else if (addr >= GPIO_FUNC_IN_SEL_CFG_BASE &&
               addr < GPIO_FUNC_OUT_SEL_CFG_BASE) {
        uint func = (addr - GPIO_FUNC_IN_SEL_CFG_BASE) /
                            4;
        if (func < ARRAY_SIZE(s->gpio_in_sel)) {
            s->gpio_in_sel[func] = val;
            writeReg( ESP32C3_GPIO_BRIDGE_BASE +addr, val);
            return;
        }
    } else if (addr >= GPIO_FUNC_OUT_SEL_CFG_BASE) {
        uint pin = (addr - GPIO_FUNC_OUT_SEL_CFG_BASE) /
                           4;
        if (pin < ESP32C3_GPIO_PIN_COUNT) {
            s->gpio_out_sel[pin] = val;
            writeReg( ESP32C3_GPIO_BRIDGE_BASE +addr, val);
            return;
        }
    }

    qemu_log_mask(LOG_GUEST_ERROR, "%s: unsupported write at 0x%" HWADDR_PRIx " value=0x%"
                  PRIx64 "\n", TYPE_ESP32C3_GPIO, addr, value);
}

static const MemoryRegionOps esp32c3_gpio_ops = {
    .read = esp32c3_gpio_read,
    .write = esp32c3_gpio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32c3_gpio_reset(DeviceState *dev)
{
    ESP32C3GPIOState *s = ESP32C3_GPIO(dev);

    s->gpio_out = 0;
    s->gpio_enable = 0;
    s->gpio_in = 0;
    s->gpio_status = 0;
    s->strap_reg = s->strap_mode;
    memset(s->gpio_pin, 0, sizeof(s->gpio_pin));
    memset(s->gpio_in_sel, 0, sizeof(s->gpio_in_sel));
    memset(s->gpio_out_sel, 0, sizeof(s->gpio_out_sel));
    esp32c3_gpio_update_irq(s);
}

static void esp32c3_gpio_init(Object *obj)
{
    ESP32C3GPIOState *s = ESP32C3_GPIO(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    s->strap_mode = ESP32C3_STRAP_MODE_FLASH_BOOT;
    s->strap_reg = s->strap_mode;

    memory_region_init_io(&s->iomem, obj, &esp32c3_gpio_ops, s,
                          TYPE_ESP32C3_GPIO, 0x1000);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    sysbus_init_irq(sbd, &s->nmi_irq);
}

static Property esp32c3_gpio_properties[] = {
    DEFINE_PROP_UINT32("strap_mode", ESP32C3GPIOState, strap_mode,
                       ESP32C3_STRAP_MODE_FLASH_BOOT),
    DEFINE_PROP_END_OF_LIST(),
};

static void esp32c3_gpio_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, esp32c3_gpio_reset);
    device_class_set_props(dc, esp32c3_gpio_properties);
}

static const TypeInfo esp32c3_gpio_info = {
    .name = TYPE_ESP32C3_GPIO,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ESP32C3GPIOState),
    .instance_init = esp32c3_gpio_init,
    .class_init = esp32c3_gpio_class_init,
    .class_size = sizeof(ESP32C3GPIOClass),
};

static void esp32c3_gpio_register_types(void)
{
    type_register_static(&esp32c3_gpio_info);
}

type_init(esp32c3_gpio_register_types)
