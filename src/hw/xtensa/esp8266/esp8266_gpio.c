/*
 * ESP8266 GPIO emulation
 *
 * 17 pins (GPIO0-16). Register layout differs from the ESP32:
 * base 0x60000300, OUT/W1TS/W1TC then ENABLE/W1TS/W1TC.
 * Interrupt status is at 0x1c and is set/cleared through the write-one
 * registers at 0x20/0x24.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "hw/hw.h"
#include "hw/sysbus.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "hw/xtensa/esp8266/esp8266_gpio.h"
#include "system/simuliface.h"

#define ESP8266_GPIO_PINS 17
#define ESP8266_GPIO_MASK 0x1FFFF

/* Register offsets relative to 0x60000300 */
#define GPIO_OUT           0x00
#define GPIO_OUT_W1TS      0x04
#define GPIO_OUT_W1TC      0x08
#define GPIO_ENABLE        0x0C
#define GPIO_ENABLE_W1TS   0x10
#define GPIO_ENABLE_W1TC   0x14
#define GPIO_IN            0x18
#define GPIO_STATUS        0x1C
#define GPIO_STATUS_W1TS   0x20
#define GPIO_STATUS_W1TC   0x24
#define GPIO_PIN0          0x28
#define GPIO_BRIDGE_BASE   0x300

#define ESP8266_GPIO_STATUS_MASK 0xFFFF
#define ESP8266_GPIO_PIN_MASK    0x1FFF
#define ESP8266_GPIO_PIN_COUNT   16
#define ESP8266_GPIO_INT_SHIFT   7
#define ESP8266_GPIO_INT_MASK    0x7

static void esp8266_gpio_update_irq(Esp8266GpioState *s)
{
    qemu_set_irq(s->irq, (s->gpio_status & ESP8266_GPIO_STATUS_MASK) != 0);
}

static void esp8266_gpio_latch_input_irq(Esp8266GpioState *s, unsigned pin, bool old_value, bool new_value)
{
    uint32_t pin_reg = s->gpio_pin[pin];
    uint32_t int_type = (pin_reg >> ESP8266_GPIO_INT_SHIFT) & ESP8266_GPIO_INT_MASK;
    bool triggered;

    switch (int_type) {
    case 1: triggered = !old_value && new_value;  break; /* rising edge */
    case 2: triggered =  old_value && !new_value; break; /* falling edge */
    case 3: triggered =  old_value != new_value;  break; /* any edge */
    case 4: triggered = !new_value;               break; /* low level */
    case 5: triggered =  new_value;               break; /* high level */
    default: triggered = false;                   break;
    }

    if (triggered) s->gpio_status |= 1u << pin;
}

static void esp8266_gpio_latch_active_levels(Esp8266GpioState *s)
{
    for (unsigned pin = 0; pin < ESP8266_GPIO_PIN_COUNT; pin++) {
        uint32_t int_type = (s->gpio_pin[pin] >> ESP8266_GPIO_INT_SHIFT) & ESP8266_GPIO_INT_MASK;
        bool input = (s->gpio_in & (1u << pin)) != 0;

        if ((int_type == 4 && !input) || (int_type == 5 && input))
            s->gpio_status |= 1u << pin;
    }
}

void esp8266_gpio_set_input(Esp8266GpioState *s, uint32_t value)
{
    uint32_t old_value = s->gpio_in;
    uint32_t new_value = value & ESP8266_GPIO_MASK;

    if (old_value == new_value) return;

    s->gpio_in = new_value;
    for (unsigned pin = 0; pin < ESP8266_GPIO_PIN_COUNT; pin++) {
        bool old_input = old_value & (1u << pin);
        bool new_input = new_value & (1u << pin);
        if (old_input != new_input)
            esp8266_gpio_latch_input_irq(s, pin, old_input, new_input);
    }
    esp8266_gpio_latch_active_levels(s);
    esp8266_gpio_update_irq(s);
}

static uint64_t esp8266_gpio_read(void *opaque, hwaddr addr, unsigned int size)
{
    Esp8266GpioState *gpioS = ESP8266_GPIO(opaque);
    uint64_t r = 0;

    switch (addr) {
    case GPIO_OUT:      r = gpioS->gpio_out;      break;
    case GPIO_ENABLE:   r = gpioS->gpio_enable;   break;
    case GPIO_IN:
        esp8266_gpio_set_input(gpioS, readReg(GPIO_BRIDGE_BASE + GPIO_IN) & ESP8266_GPIO_MASK);
        r = gpioS->gpio_in;
        /* Fixed boot-mode strap, not yet derived from GPIO0/2/15. Bits 18:16 = 3
         * and 31:29 = 6 give boot mode (3,6): SPI flash boot. */
        r |= 0xC0030000u;
        break;
    case GPIO_STATUS:   r = gpioS->gpio_status;   break;
    case GPIO_STATUS_W1TS:
    case GPIO_STATUS_W1TC:
        /* Write-one registers read as zero. */
        break;
    default:
        if (addr >= GPIO_PIN0 &&
            addr < GPIO_PIN0 + 4 * ESP8266_GPIO_PIN_COUNT) {
            r = gpioS->gpio_pin[(addr - GPIO_PIN0) / 4];
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: unknown read addr=0x%" HWADDR_PRIx "\n", __func__, addr);
        }
        break;
    }
    return r;
}

static void esp8266_gpio_write(void *opaque, hwaddr addr, uint64_t value, unsigned int size)
{
    Esp8266GpioState *gpioS = ESP8266_GPIO(opaque);
    uint32_t val = value & ESP8266_GPIO_MASK;
//printf("esp8266_gpio_write\n");
    switch (addr) {
    case GPIO_OUT:
        gpioS->gpio_out = val;
        //printf("esp8266_gpio_write GPIO_OUT\n");
        writeReg(GPIO_BRIDGE_BASE + GPIO_OUT, gpioS->gpio_out);
        break;
    case GPIO_OUT_W1TS:
        gpioS->gpio_out |= val;
        writeReg(GPIO_BRIDGE_BASE + GPIO_OUT, gpioS->gpio_out);
        break;
    case GPIO_OUT_W1TC:
        gpioS->gpio_out &= ~val;
        writeReg(GPIO_BRIDGE_BASE + GPIO_OUT, gpioS->gpio_out);
        break;
    case GPIO_ENABLE:
        gpioS->gpio_enable = val;
        writeReg(GPIO_BRIDGE_BASE + GPIO_ENABLE, gpioS->gpio_enable);
        break;
    case GPIO_ENABLE_W1TS:
        gpioS->gpio_enable |= val;
        writeReg(GPIO_BRIDGE_BASE + GPIO_ENABLE, gpioS->gpio_enable);
        break;
    case GPIO_ENABLE_W1TC:
        gpioS->gpio_enable &= ~val;
        writeReg(GPIO_BRIDGE_BASE + GPIO_ENABLE, gpioS->gpio_enable);
        break;
    case GPIO_STATUS:
        /* STATUS is read-only; use W1TS/W1TC below. */
        break;
    case GPIO_STATUS_W1TS:
        gpioS->gpio_status |= val & ESP8266_GPIO_STATUS_MASK;
        esp8266_gpio_update_irq(gpioS);
        break;
    case GPIO_STATUS_W1TC:
        gpioS->gpio_status &= ~(val & ESP8266_GPIO_STATUS_MASK);
        esp8266_gpio_latch_active_levels(gpioS);
        esp8266_gpio_update_irq(gpioS);
        break;
    default:
        if (addr >= GPIO_PIN0 &&
            addr < GPIO_PIN0 + 4 * ESP8266_GPIO_PIN_COUNT) {
            unsigned pin = (addr - GPIO_PIN0) / 4;
            gpioS->gpio_pin[pin] = val & ESP8266_GPIO_PIN_MASK;
            /* Pad config (incl. PAD_DRIVER open-drain bit) goes to SimulIDE. */
            writeReg(GPIO_BRIDGE_BASE + addr, gpioS->gpio_pin[pin]);
            esp8266_gpio_latch_active_levels(gpioS);
            esp8266_gpio_update_irq(gpioS);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: unknown write addr=0x%" HWADDR_PRIx "\n", __func__, addr);
        }
        break;
    }
}

static const MemoryRegionOps esp8266_gpio_ops = {
    .read  = esp8266_gpio_read,
    .write = esp8266_gpio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp8266_gpio_reset(DeviceState *dev)
{
    Esp8266GpioState *gpioS = ESP8266_GPIO(dev);

    gpioS->gpio_out    = 0;
    gpioS->gpio_enable = 0;
    gpioS->gpio_status = 0;
    memset(gpioS->gpio_pin, 0, sizeof(gpioS->gpio_pin));
    qemu_set_irq(gpioS->irq, 0);
}

static void esp8266_gpio_init(Object *obj)
{
    Esp8266GpioState *gpioS = ESP8266_GPIO(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&gpioS->iomem, obj, &esp8266_gpio_ops, gpioS,
                          TYPE_ESP8266_GPIO, 0x100);
    sysbus_init_mmio(sbd, &gpioS->iomem);
    sysbus_init_irq(sbd, &gpioS->irq);
}

static Property esp8266_gpio_properties[] = {
    DEFINE_PROP_END_OF_LIST(),
};

static void esp8266_gpio_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, esp8266_gpio_reset);
    device_class_set_props(dc, esp8266_gpio_properties);
}

static const TypeInfo esp8266_gpio_info = {
    .name          = TYPE_ESP8266_GPIO,
    .parent        = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp8266GpioState),
    .instance_init = esp8266_gpio_init,
    .class_init    = esp8266_gpio_class_init,
};

static void esp8266_gpio_register_types(void)
{
    type_register_static(&esp8266_gpio_info);
}

type_init(esp8266_gpio_register_types)
