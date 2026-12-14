#pragma once

#include "hw/hw.h"
#include "hw/sysbus.h"

#define TYPE_ESP8266_HSPI "spi.esp8266.hspi"
OBJECT_DECLARE_SIMPLE_TYPE(Esp8266HspiState, ESP8266_HSPI)

/* HSPI (SPI1 in the SDK, REG_SPI_BASE(1)). Pads: GPIO12 MISO, GPIO13 MOSI,
 * GPIO14 CLK, GPIO15 CS, selected with IO_MUX function 2. */
#define ESP8266_HSPI_BASE 0x60000100
#define ESP8266_HSPI_SIZE 0x100

#define ESP8266_HSPI_REG_CNT (ESP8266_HSPI_SIZE / 4)

struct Esp8266HspiState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t reg[ESP8266_HSPI_REG_CNT];

    /* Cache of the last values pushed to the SimulIDE bridge, so that
     * unchanged settings are not resent on every transfer. */
    bool bridge_master;
    uint32_t bridge_clock;
    uint32_t bridge_config;
};

void esp8266_hspi_reset(Esp8266HspiState *s);
