#pragma once

#include "hw/hw.h"
#include "hw/registerfields.h"
#include "hw/sysbus.h"
#include "net/net.h"
#include "hw/xtensa/esp32s3/esp32s3_reg.h"
#include "hw/xtensa/esp_common/esp_wifi_net.h"

#define TYPE_ESP32S3_WIFI "esp32s3_wifi"
#define ESP32S3_WIFI_DIAGNOSTICS 0
#define ESP32S3_WIFI(obj) \
    OBJECT_CHECK(Esp32s3WifiState, (obj), TYPE_ESP32S3_WIFI)

/*
 * Keep this adapter's provisional MAC window below NRX. The S3 address map
 * places NRX at 0x6001cc00; no adapter MMIO is installed over that region.
 */
#define ESP32S3_WIFI_BASE                 (DR_REG_NRX_BASE - 0x0c00)
#define ESP32S3_WIFI_REGS_SIZE            (DR_REG_NRX_BASE - ESP32S3_WIFI_BASE)

/* Include the HAL's per-queue TX result words through offset 0x1320. */
#define ESP32S3_WIFI_MAC_BASE             DR_REG_WIFI_MAC_BASE
#define ESP32S3_WIFI_MAC_REGS_SIZE        0x1400
REG32(ESP32S3_WIFI_MAC_READY_STATUS, 0xd14);
REG32(ESP32S3_WIFI_MAC_DMA_INT_STATUS, 0xc3c);
REG32(ESP32S3_WIFI_MAC_DMA_INT_CLR,    0xc40);
REG32(ESP32S3_WIFI_MAC_DMA_OUTLINK,    0xd08);

/* hal_mac_get_txq_state(2) / hal_mac_clr_txq_state(2, mask). */
REG32(ESP32S3_WIFI_MAC_TXQ_COMPLETE_CLR, 0xcac);
REG32(ESP32S3_WIFI_MAC_TXQ_COMPLETE,     0xcb0);
    FIELD(ESP32S3_WIFI_MAC_TXQ_COMPLETE, QUEUES, 0, 4)

/* Queue q uses outlink 0xd08 - 8*q and result word 0x1320 - 0x4c*q.
 * hal_mac_get_txq_pmd() supplies the result to lmacProcessTxComplete(). */
REG32(ESP32S3_WIFI_MAC_TXQ0_RESULT, 0x1320);
#define ESP32S3_WIFI_TX_QUEUE_COUNT      4
#define ESP32S3_WIFI_TX_OUTLINK_STRIDE   8
#define ESP32S3_WIFI_TX_RESULT_STRIDE    0x4c

/* hal_mac_set_bssid() programs two low/high BSSID filter slots. */
REG32(ESP32S3_WIFI_MAC_BSSID0_LOW,  0x000);
REG32(ESP32S3_WIFI_MAC_BSSID0_HIGH, 0x004);
REG32(ESP32S3_WIFI_MAC_BSSID1_LOW,  0x008);
REG32(ESP32S3_WIFI_MAC_BSSID1_HIGH, 0x00c);

/* hal_mac_set_addr() programs two little-endian station address slots. */
REG32(ESP32S3_WIFI_MAC_ADDR0_LOW,  0x040);
REG32(ESP32S3_WIFI_MAC_ADDR0_HIGH, 0x044);
REG32(ESP32S3_WIFI_MAC_ADDR1_LOW,  0x048);
REG32(ESP32S3_WIFI_MAC_ADDR1_HIGH, 0x04c);

/* S3 Wi-Fi HAL requests descriptor reload through RX control bit 0. */
REG32(ESP32S3_WIFI_MAC_RX_CONTROL, 0x084);
    FIELD(ESP32S3_WIFI_MAC_RX_CONTROL, DSCR_RELOAD, 0, 1)

/* S3 Wi-Fi HAL programs the RX descriptor base at MAC offset 0x88. */
REG32(ESP32S3_WIFI_MAC_RX_BASE, 0x088);
REG32(ESP32S3_WIFI_MAC_RX_LAST, 0x090);

typedef struct Esp32s3WifiState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    MemoryRegion mac_iomem;
    qemu_irq irq;
    NICConf conf;
    EspWifiNetState net;

    uint32_t registers[ESP32S3_WIFI_REGS_SIZE / sizeof(uint32_t)];
    uint32_t mac_registers[ESP32S3_WIFI_MAC_REGS_SIZE / sizeof(uint32_t)];
    uint32_t raw_interrupt;
    uint32_t dma_inlink_address;
    uint32_t tx_frames;
    uint32_t tx_pending_queue;
    bool tx_pending;
    bool ack_status;
    bool net_initialized;
} Esp32s3WifiState;

/* Bounded debug trace shared by the Wi-Fi adapter and the SoC I/O fallback. */
void esp32s3_wifi_trace_mmio(const char *source, hwaddr addr, bool is_write,
                             unsigned int size, uint64_t value);
