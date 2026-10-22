#pragma once

#include "hw/registerfields.h"
#include "hw/sysbus.h"
#include "net/net.h"
#include "hw/xtensa/esp_common/esp_wifi_net.h"
#include "hw/xtensa/esp32c3/esp32c3_reg.h"

#define TYPE_ESP32C3_WIFI "esp32c3_wifi"
#define ESP32C3_WIFI(obj) \
    OBJECT_CHECK(Esp32C3WifiState, (obj), TYPE_ESP32C3_WIFI)

/* C3 PHY/NRX register window preceding the baseband window. */
#define ESP32C3_WIFI_BASE       DR_REG_WIFI_BASE
#define ESP32C3_WIFI_REGS_SIZE  0x1000
#define ESP32C3_WIFI_MAC_BASE   DR_REG_WIFI_MAC_BASE
#define ESP32C3_WIFI_MAC_REGS_SIZE 0x1400

REG32(C3_WIFI_DMA_IN_STATUS, 0x084);
REG32(C3_WIFI_DMA_INLINK, 0x088);
REG32(C3_WIFI_DMA_INT_STATUS, 0xc3c);
REG32(C3_WIFI_DMA_INT_CLR, 0xc40);
REG32(C3_WIFI_STATUS, 0xcb0);
REG32(C3_WIFI_DMA_OUTLINK, 0xd08);
REG32(C3_WIFI_DMA_OUT_STATUS, 0xd14);

REG32(C3_WIFI_MAC_RX_CONTROL, 0x084);
    FIELD(C3_WIFI_MAC_RX_CONTROL, DSCR_RELOAD, 0, 1)
REG32(C3_WIFI_MAC_RX_BASE, 0x088);
REG32(C3_WIFI_MAC_RX_NEXT, 0x08c);
REG32(C3_WIFI_MAC_RX_LAST, 0x090);
REG32(C3_WIFI_MAC_DMA_INT_STATUS, 0xc3c);
REG32(C3_WIFI_MAC_DMA_INT_CLR, 0xc40);
REG32(C3_WIFI_MAC_TXQ_COMPLETE_CLR, 0xcac);
REG32(C3_WIFI_MAC_TXQ_COMPLETE, 0xcb0);
    FIELD(C3_WIFI_MAC_TXQ_COMPLETE, QUEUES, 0, 4)
REG32(C3_WIFI_MAC_RX_LAST_HIGH, 0xc64);
REG32(C3_WIFI_MAC_DMA_OUTLINK, 0xd08);
REG32(C3_WIFI_MAC_TXQ0_RESULT, 0x1320);

#define ESP32C3_WIFI_TX_QUEUE_COUNT      4
#define ESP32C3_WIFI_TX_OUTLINK_STRIDE   8
#define ESP32C3_WIFI_TX_RESULT_STRIDE    0x4c

#define ESP32C3_WIFI_MAC_ADDR0_LOW       0x040
#define ESP32C3_WIFI_MAC_ADDR0_HIGH      0x044
#define ESP32C3_WIFI_MAC_ADDR1_LOW       0x048
#define ESP32C3_WIFI_MAC_ADDR1_HIGH      0x04c
#define ESP32C3_WIFI_BSSID0_LOW          0x000
#define ESP32C3_WIFI_BSSID0_HIGH         0x004
#define ESP32C3_WIFI_BSSID1_LOW          0x008
#define ESP32C3_WIFI_BSSID1_HIGH         0x00c

#define ESP32C3_WIFI_TX_DONE             0x00000080
#define ESP32C3_WIFI_RX_DONE             0x01004024
#define ESP32C3_WIFI_DMA_ADDRESS_BASE    0x3fc00000
#define ESP32C3_WIFI_DMA_ADDRESS_MASK    0x000fffff
#define ESP32C3_WIFI_MAX_FRAME_SIZE      (IEEE80211_HEADER_SIZE + 2316)

typedef struct Esp32C3WifiState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    MemoryRegion mac_iomem;
    qemu_irq irq;
    NICConf conf;
    EspWifiNetState net;

    uint32_t registers[ESP32C3_WIFI_REGS_SIZE / sizeof(uint32_t)];
    uint32_t mac_registers[ESP32C3_WIFI_MAC_REGS_SIZE / sizeof(uint32_t)];
    uint32_t raw_interrupt;
    uint32_t dma_inlink_address;
    uint32_t tx_frames;
    uint32_t rx_frames;
    uint32_t tx_pending_queue;
    bool tx_pending;
    bool ack_status;
    bool net_initialized;
} Esp32C3WifiState;

void esp32c3_wifi_set_channel(Esp32C3WifiState *s, unsigned int channel);
