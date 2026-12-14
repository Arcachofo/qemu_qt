/*
 * ESP32 SENS (SAR ADC control) device
 *
 * Modified by SimulIDE, single-channel SAR ADC1 one-shot reads.
 *
 * Register state is kept locally. Writes to SENS_SAR_ATTEN1 and
 * SENS_SAR_MEAS_START1 are forwarded to SimulIDE, which knows the channel
 * and attenuation. Reads of SENS_SAR_MEAS_START1 ask SimulIDE for the
 * converted value of the pin voltage.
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
#include "hw/xtensa/esp32/esp32_reg.h"
#include "hw/xtensa/esp32/esp32_sens.h"
#include "system/simuliface.h"

// Offset of the SENS block from the SimulIDE IO window base (0x3FF00000)
#define SENS_IO_OFFSET     (DR_REG_SENS_BASE - 0x3FF00000)

#define SENS_SAR_ATTEN1_OFFSET      0x34  // 2 bits per pad, [1:0] = ADC1_CH0
#define SENS_SAR_MEAS_START1_OFFSET 0x54  // en_pad[30:19], start[17], done[16], data[15:0]

// Bits owned by the conversion result (done + data). All other bits are
// kept as written by software.
#define SENS_MEAS1_RESULT_MASK 0x1FFFF

static uint64_t esp32_sens_read( void *opaque, hwaddr addr, unsigned int size )
{
    Esp32SensState *s = ESP32_SENS( opaque );

    if( addr == SENS_SAR_MEAS_START1_OFFSET )
    {
        uint32_t result = (uint32_t)readReg( SENS_IO_OFFSET + addr ) & SENS_MEAS1_RESULT_MASK;
        return ( s->regs[addr/4] & ~SENS_MEAS1_RESULT_MASK ) | result;
    }

    return s->regs[addr/4];
}

static void esp32_sens_write( void *opaque, hwaddr addr, uint64_t value, unsigned int size )
{
    Esp32SensState *s = ESP32_SENS( opaque );

    s->regs[addr/4] = (uint32_t)value;

    if( addr == SENS_SAR_ATTEN1_OFFSET || addr == SENS_SAR_MEAS_START1_OFFSET )
        writeReg( SENS_IO_OFFSET + addr, value );
}

static const MemoryRegionOps esp32_sens_ops = {
    .read  = esp32_sens_read,
    .write = esp32_sens_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32_sens_reset( DeviceState *dev )
{
    Esp32SensState *s = ESP32_SENS( dev );

    for( unsigned i = 0; i < ESP32_SENS_SIZE / 4; ++i ) s->regs[i] = 0;
}

static void esp32_sens_realize( DeviceState *dev, Error **errp )
{
}

static void esp32_sens_init( Object *obj )
{
    Esp32SensState *s = ESP32_SENS( obj );
    SysBusDevice *sbd = SYS_BUS_DEVICE( obj );

    memory_region_init_io( &s->iomem, obj, &esp32_sens_ops, s,
                           TYPE_ESP32_SENS, ESP32_SENS_SIZE );
    sysbus_init_mmio( sbd, &s->iomem );

    for( unsigned i = 0; i < ESP32_SENS_SIZE / 4; ++i ) s->regs[i] = 0;
}

static void esp32_sens_class_init( ObjectClass *klass, void *data )
{
    DeviceClass *dc = DEVICE_CLASS( klass );

    device_class_set_legacy_reset( dc, esp32_sens_reset );
    dc->realize = esp32_sens_realize;
}

static const TypeInfo esp32_sens_info = {
    .name          = TYPE_ESP32_SENS,
    .parent        = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof( Esp32SensState ),
    .instance_init = esp32_sens_init,
    .class_init    = esp32_sens_class_init,
};

static void esp32_sens_register_types( void )
{
    type_register_static( &esp32_sens_info );
}

type_init( esp32_sens_register_types )
