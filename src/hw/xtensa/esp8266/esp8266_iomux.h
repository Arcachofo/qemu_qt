#pragma once

#include "hw/hw.h"
#include "hw/sysbus.h"

#define TYPE_ESP8266_IOMUX "iomux.esp8266"
OBJECT_DECLARE_SIMPLE_TYPE(Esp8266IomuxState, ESP8266_IOMUX)

#define ESP8266_IOMUX_BASE 0x60000800
/* Pad registers end at offset 0x40. Keep the window clear of UART1 at 0x60000f00. */
#define ESP8266_IOMUX_SIZE 0x100

struct Esp8266IomuxState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t reg[0x400];
};

void esp8266_iomux_reset(Esp8266IomuxState *s);
