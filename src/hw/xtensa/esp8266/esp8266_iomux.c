/*
 * ESP8266 IO_MUX / pad control registers.
 *
 * The pad mux registers are mirrored to SimulIDE's shared-arena bridge
 * (system/simuliface.h) so circuit-side modules see pin routing changes.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include "qemu/osdep.h"
#include "hw/xtensa/esp8266/esp8266_iomux.h"
#include "system/simuliface.h"

static uint64_t esp8266_iomux_read(void *opaque, hwaddr addr, unsigned size)
{
    Esp8266IomuxState *s = ESP8266_IOMUX(opaque);
    if( size != 4 || (addr & 3) || addr / 4 >= ARRAY_SIZE(s->reg) )
        return 0;
    return s->reg[addr / 4];
}

static void esp8266_iomux_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    Esp8266IomuxState *s = ESP8266_IOMUX(opaque);
    if( size != 4 || (addr & 3) || addr / 4 >= ARRAY_SIZE(s->reg) )
        return;

    s->reg[addr / 4] = value;
    /* Pad mux registers occupy the first 0x44 bytes. Forward them using the
     * normalized addresses consumed by SimulIDE's shared-arena modules. */
    if( addr >= 4 && addr <= 0x40 ) writeReg(0x800 + addr, value);
}

static const MemoryRegionOps esp8266_iomux_ops = {
    .read = esp8266_iomux_read,
    .write = esp8266_iomux_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

void esp8266_iomux_reset(Esp8266IomuxState *s)
{
    memset(s->reg, 0, sizeof(s->reg));
}

static void esp8266_iomux_init(Object *obj)
{
    Esp8266IomuxState *s = ESP8266_IOMUX(obj);

    memory_region_init_io(&s->iomem, obj, &esp8266_iomux_ops, s,
                          "esp8266.iomux", ESP8266_IOMUX_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static const TypeInfo esp8266_iomux_info = {
    .name = TYPE_ESP8266_IOMUX,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp8266IomuxState),
    .instance_init = esp8266_iomux_init,
};

static void esp8266_iomux_register_types(void)
{
    type_register_static(&esp8266_iomux_info);
}

type_init(esp8266_iomux_register_types)
