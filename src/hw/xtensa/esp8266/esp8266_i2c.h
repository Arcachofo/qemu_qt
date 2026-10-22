#pragma once

#include "hw/hw.h"
#include "hw/sysbus.h"

#define TYPE_ESP8266_I2C "i2c.esp8266"
OBJECT_DECLARE_SIMPLE_TYPE(Esp8266I2CState, ESP8266_I2C)

#define ESP8266_I2C_BASE 0x60000d00
#define ESP8266_I2C_SIZE 0x100

struct Esp8266I2CState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t reg[0x40];
    uint32_t access_count[0x40];
    uint8_t device_reg[0x100][0x100];
};

void esp8266_i2c_reset(Esp8266I2CState *s);
