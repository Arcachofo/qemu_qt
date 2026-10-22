/*
 * ESP32-S3 I2C controller.
 *
 * The S3 high-performance I2C controllers share the C3 register layout,
 * command encodings, FIFO size, and master interrupt bits. Reuse that
 * transaction engine while giving the S3 its own QOM device type.
 */
#ifndef ESP32S3_I2C_H
#define ESP32S3_I2C_H

#include "hw/xtensa/esp32c3/esp32c3_i2c.h"

#define TYPE_ESP32S3_I2C "esp32s3.i2c"
#define ESP32S3_I2C(obj) ESP32C3_I2C(obj)

typedef ESP32C3I2CState ESP32S3I2CState;

#endif /* ESP32S3_I2C_H */
