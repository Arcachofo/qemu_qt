/*
 * ESP8266 internal-I2C register window (ROM-driven PHY access).
 *
 * The ROM configures the analog/RF front-end through a simple
 * read/write register protocol. Transactions are completed
 * synchronously so calibration polls observe a finished command.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/xtensa/esp8266/esp8266_i2c.h"
#include "target/xtensa/cpu.h"

static uint64_t esp8266_i2c_read(void *opaque, hwaddr addr, unsigned size)
{
    Esp8266I2CState *s = ESP8266_I2C(opaque);
    if( size != 4 || (addr & 3) || addr / 4 >= ARRAY_SIZE(s->reg) )
        return 0;

    uint32_t value = s->reg[addr / 4];

    uint32_t count = ++s->access_count[addr / 4];
    if (count <= 4 || (count & (count - 1)) == 0) {
        qemu_log_mask(LOG_ESP_MMIO,
                      "esp8266-i2c: read addr=0x%02" HWADDR_PRIx
                      " size=%u value=0x%08x count=%u pc=0x%08" PRIx64 "\n",
                      addr, size, value, count,
                      current_cpu ?
                      (uint64_t)XTENSA_CPU(current_cpu)->env.pc : 0);
    }

    return value;
}

static void esp8266_i2c_write(void *opaque, hwaddr addr, uint64_t value, unsigned size)
{
    Esp8266I2CState *s = ESP8266_I2C(opaque);
    if( size != 4 || (addr & 3) || addr / 4 >= ARRAY_SIZE(s->reg) )
        return;

    /* The ROM's internal-I2C engine dedicates one word per host ID. Bits
     * 0..7 select the PHY block, bits 8..15 its register, bits 16..23 carry
     * write data/result, bit 24 starts a write, and bit 25 reports busy.
     * Reads are started by writing only the block/register selector. Complete
     * these transactions synchronously so the ROM/PHY calibration polls see
     * a finished command. */
    uint32_t reg_value = value;
    uint8_t block = reg_value & 0xff;
    uint8_t reg = (reg_value >> 8) & 0xff;
    uint8_t data = (reg_value >> 16) & 0xff;

    if (reg_value & BIT(24)) {
        s->device_reg[block][reg] = data;
    } else {
        data = s->device_reg[block][reg];
    }
    /* Transactions complete synchronously. Busy (bits 25/26) always reads
     * back clear. Bit 24 reads back set after a write-start, which is the
     * "done" flag polled by the application for host 0x4c. */
    reg_value &= ~(BIT(24) | BIT(25) | BIT(26) | (0xffu << 16));
    if (value & BIT(24)) {
        reg_value |= BIT(24);
    }
    reg_value |= ((uint32_t)data << 16);
    s->reg[addr / 4] = reg_value;
    s->access_count[addr / 4]++;
    qemu_log_mask(LOG_ESP_MMIO, "esp8266-i2c: write addr=0x%02" HWADDR_PRIx
                  " size=%u value=0x%08" PRIx64 "\n",
                  addr, size, value);
}

static const MemoryRegionOps esp8266_i2c_ops = {
    .read = esp8266_i2c_read,
    .write = esp8266_i2c_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

void esp8266_i2c_reset(Esp8266I2CState *s)
{
    memset(s->reg, 0, sizeof(s->reg));
    memset(s->access_count, 0, sizeof(s->access_count));
    memset(s->device_reg, 0, sizeof(s->device_reg));
    /* The ROM's RF PLL calibration probe at block 0x62/register 7 waits for
     * the documented result bit. This model completes that known operation. */
    s->device_reg[0x62][0x07] = 0x80;
}

static void esp8266_i2c_init(Object *obj)
{
    Esp8266I2CState *s = ESP8266_I2C(obj);

    memory_region_init_io(&s->iomem, obj, &esp8266_i2c_ops, s,
                          "esp8266.i2c", ESP8266_I2C_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static const TypeInfo esp8266_i2c_info = {
    .name = TYPE_ESP8266_I2C,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp8266I2CState),
    .instance_init = esp8266_i2c_init,
};

static void esp8266_i2c_register_types(void)
{
    type_register_static(&esp8266_i2c_info);
}

type_init(esp8266_i2c_register_types)
