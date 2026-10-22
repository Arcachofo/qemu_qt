#pragma once

#include "hw/hw.h"
#include "hw/sysbus.h"

#define TYPE_ESP8266_DPORT "dport.esp8266"
OBJECT_DECLARE_SIMPLE_TYPE(Esp8266DportState, ESP8266_DPORT)

#define ESP8266_DPORT_BASE 0x3ff00000
#define ESP8266_DPORT_SIZE 0x10000

struct Esp8266DportState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t reg[0x40];
};

void esp8266_dport_reset(Esp8266DportState *s);
