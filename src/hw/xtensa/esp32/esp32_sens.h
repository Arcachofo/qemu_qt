/*
 * ESP32 SENS (SAR ADC control) device
 *
 * Modified by SimulIDE, single-channel SAR ADC1 one-shot reads.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#pragma once

#include "hw/hw.h"
#include "hw/sysbus.h"

#define TYPE_ESP32_SENS "misc.esp32.sens"
#define ESP32_SENS(obj) OBJECT_CHECK(Esp32SensState, (obj), TYPE_ESP32_SENS)

#define ESP32_SENS_SIZE 0x400

typedef struct Esp32SensState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t regs[ESP32_SENS_SIZE / 4];
} Esp32SensState;
