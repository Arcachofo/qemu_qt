/*
 * ESP32-S3 I2C device type.
 *
 * The ESP32-S3 and ESP32-C3 use the same legacy high-performance I2C
 * register/command interface. The C3 device supplies the common MMIO,
 * FIFO, timer, and SimulIDE bridge implementation; this subtype gives the
 * S3 SoC an explicit S3-specific device type.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "hw/xtensa/esp32s3/esp32s3_i2c.h"

static void esp32s3_i2c_init(Object *obj)
{
    ESP32S3I2CState *s = ESP32S3_I2C(obj);

    /* S3 selects the I2C module source (40 MHz XTAL or 8 MHz RC_FAST). */
    s->has_clk_conf = true;
    s->clock_hz = 40000000U;
    s->clk_conf_reg = 1 << 21; /* SCLK active, XTAL selected, divide by one */
}

static const TypeInfo esp32s3_i2c_type_info = {
    .name = TYPE_ESP32S3_I2C,
    .parent = TYPE_ESP32C3_I2C,
    .instance_size = sizeof(ESP32S3I2CState),
    .instance_init = esp32s3_i2c_init,
};

static void esp32s3_i2c_register_types(void)
{
    type_register_static(&esp32s3_i2c_type_info);
}

type_init(esp32s3_i2c_register_types)
