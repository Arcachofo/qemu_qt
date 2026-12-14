/*
 * ESP8266 RTC slow-domain register block (RTC_GPIO for the GPIO16 pad).
 *
 * GPIO16 input/output and the wake status are forwarded through
 * SimulIDE's shared-arena bridge (system/simuliface.h).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include "qemu/osdep.h"
#include "hw/xtensa/esp8266/esp8266_rtc.h"
#include "system/simuliface.h"

static uint64_t esp8266_rtc_read(void *opaque, hwaddr addr, unsigned size)
{
    Esp8266RtcState *s = ESP8266_RTC(opaque);
    if( size != 4 || (addr & 3) || addr / 4 >= ARRAY_SIZE(s->reg) )
        return 0;

    /* RTC_GPIO_IN_DATA bit 0 is the input state of GPIO16. */
    if( addr == 0x8c ) s->reg[addr / 4] = readReg(0x78c) & 1;

    /* The Arduino SDK polls RTC offset 0x28 while bringing the analog/RF
     * domain out of sleep. This machine does not model RTC sleep, so report
     * the awake status bit to let startup continue. */
    if( addr == 0x28 ) return s->reg[addr / 4] | 1;

    return s->reg[addr / 4];
}

static void esp8266_rtc_write(void *opaque, hwaddr addr, uint64_t value, unsigned size)
{
    Esp8266RtcState *s = ESP8266_RTC(opaque);
    if( size != 4 || (addr & 3) || addr / 4 >= ARRAY_SIZE(s->reg) )
        return;

    s->reg[addr / 4] = value;
    /* RTC_GPIO_OUT and RTC_GPIO_ENABLE control the module's GPIO16 pad. */
    if( addr == 0x68 || addr == 0x74 ) writeReg(0x700 + addr, value);
}

static const MemoryRegionOps esp8266_rtc_ops = {
    .read = esp8266_rtc_read,
    .write = esp8266_rtc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

void esp8266_rtc_reset(Esp8266RtcState *s)
{
    memset(s->reg, 0, sizeof(s->reg));
    /* Boot ROM reset cause. RTC_STATE1 (0x14), bits 3:0, holds the hardware
     * reset code (1 = power-on, per components/esp8266/include/esp8266/
     * rtc_register.h). Offset 0x08 is set to 6 as observed during boot; its
     * meaning is not identified yet. */
    s->reg[0x08 / 4] = 6;
    s->reg[0x14 / 4] = 1;
}

static void esp8266_rtc_init(Object *obj)
{
    Esp8266RtcState *s = ESP8266_RTC(obj);

    memory_region_init_io(&s->iomem, obj, &esp8266_rtc_ops, s, "esp8266.rtc", ESP8266_RTC_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static const TypeInfo esp8266_rtc_info = {
    .name = TYPE_ESP8266_RTC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp8266RtcState),
    .instance_init = esp8266_rtc_init,
};

static void esp8266_rtc_register_types(void)
{
    type_register_static(&esp8266_rtc_info);
}

type_init(esp8266_rtc_register_types)
