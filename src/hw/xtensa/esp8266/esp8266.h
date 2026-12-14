#pragma once

#include "hw/hw.h"
#include "hw/boards.h"
#include "hw/sysbus.h"
#include "target/xtensa/cpu.h"
#include "hw/xtensa/esp8266/esp8266_iomux.h"
#include "hw/xtensa/esp8266/esp8266_rtc.h"
#include "hw/xtensa/esp8266/esp8266_i2c.h"
#include "hw/xtensa/esp8266/esp8266_dport.h"
#include "hw/xtensa/esp8266/esp8266_spi.h"
#include "hw/xtensa/esp8266/esp8266_hspi.h"
#include "hw/xtensa/esp8266/esp8266_wifi.h"

#define TYPE_ESP8266_MACHINE MACHINE_TYPE_NAME("esp8266-simul")

OBJECT_DECLARE_SIMPLE_TYPE(Esp8266MachineState, ESP8266_MACHINE)

struct Esp8266MachineState {
    MachineState parent;
    XtensaCPU *cpu;
    DeviceState *uart[2];
    DeviceState *gpio;
    Esp8266DportState dport;
    Esp8266IomuxState iomux;
    Esp8266RtcState rtc;
    Esp8266I2CState i2c;
    Esp8266SpiState spi;
    Esp8266HspiState hspi;
    Esp8266WdevState wdev;
    Esp8266WifiState *wifi;
    uint32_t fw_entry;
    bool rom_loaded;
    /* A "-drive if=mtd" image was loaded into the SPI flash: the mask ROM
     * boots it from flash, exactly as on hardware. */
    bool flash_drive;
};
