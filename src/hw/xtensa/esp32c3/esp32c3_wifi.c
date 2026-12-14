#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "hw/xtensa/esp32c3/esp32c3_wifi.h"
#include "exec/address-spaces.h"
#include "system/simuliface.h"

#define ESP32C3_WIFI_DIAGNOSTICS 0

typedef struct Esp32C3WifiDmaDesc {
    unsigned size:12;
    unsigned length:12;
    unsigned :6;
    unsigned eof:1;
    unsigned owner:1;
    uint32_t address;
    uint32_t next;
} QEMU_PACKED Esp32C3WifiDmaDesc;

/* ESP-IDF 5.5.5 C3 wifi_pkt_rx_ctrl_t layout. The destination/BSSID match
 * flags occupy reserved bits 28..31 of the second word for the MAC driver. */
typedef struct Esp32C3WifiRxCtrl {
    signed rssi:8;
    unsigned rate:5;
    unsigned :1;
    unsigned sig_mode:2;
    unsigned :12;
    unsigned damatch0:1;
    unsigned damatch1:1;
    unsigned bssidmatch0:1;
    unsigned bssidmatch1:1;
    unsigned mcs:7;
    unsigned cwb:1;
    unsigned :16;
    unsigned smoothing:1;
    unsigned not_sounding:1;
    unsigned :1;
    unsigned aggregation:1;
    unsigned stbc:2;
    unsigned fec_coding:1;
    unsigned sgi:1;
    unsigned :8;
    unsigned ampdu_cnt:8;
    unsigned channel:4;
    unsigned secondary_channel:4;
    unsigned :8;
    unsigned timestamp:32;
    unsigned :32;
    signed noise_floor:8;
    unsigned :24;
    unsigned :32;
    unsigned :31;
    unsigned ant:1;
    unsigned :32;
    unsigned :32;
    unsigned :32;
    unsigned sig_len:12;
    unsigned :12;
    unsigned rx_state:8;
} QEMU_PACKED Esp32C3WifiRxCtrl;

QEMU_BUILD_BUG_ON(sizeof(Esp32C3WifiDmaDesc) != 12);
QEMU_BUILD_BUG_ON(sizeof(Esp32C3WifiRxCtrl) != 48);
QEMU_BUILD_BUG_ON(ESP32C3_WIFI_BASE + ESP32C3_WIFI_REGS_SIZE !=
                  DR_REG_BB_BASE);
QEMU_BUILD_BUG_ON(ESP32C3_WIFI_MAC_BASE != 0x60033000);

#if ESP32C3_WIFI_DIAGNOSTICS
static uint32_t esp32c3_wifi_mmio_reads[ESP32C3_WIFI_REGS_SIZE / sizeof(uint32_t)];
static uint32_t esp32c3_wifi_mmio_writes[ESP32C3_WIFI_REGS_SIZE / sizeof(uint32_t)];
static uint32_t esp32c3_wifi_mac_mmio_reads[ESP32C3_WIFI_MAC_REGS_SIZE /
                                            sizeof(uint32_t)];
static uint32_t esp32c3_wifi_mac_mmio_writes[ESP32C3_WIFI_MAC_REGS_SIZE /
                                             sizeof(uint32_t)];
#endif

static void esp32c3_wifi_trace_mmio(hwaddr addr, bool is_write,
                                     unsigned int size, uint64_t value)
{
#if ESP32C3_WIFI_DIAGNOSTICS
    uint32_t *counts = is_write ? esp32c3_wifi_mmio_writes :
                                  esp32c3_wifi_mmio_reads;
    size_t slot = addr / sizeof(uint32_t);
    uint32_t count = __atomic_add_fetch(&counts[slot], 1, __ATOMIC_RELAXED);

    if (count <= 4 || (count & (count - 1)) == 0) {
        fprintf(stderr,
                "esp32c3-wifi-mmio: %s addr=0x%08" PRIx64
                " size=%u value=0x%08" PRIx64 " count=%u\n",
                is_write ? "write" : "read",
                (uint64_t)(ESP32C3_WIFI_BASE + addr), size, value, count);
        fflush(stderr);
    }
#else
    (void)addr;
    (void)is_write;
    (void)size;
    (void)value;
#endif
}

static void esp32c3_wifi_trace_mac_mmio(hwaddr addr, bool is_write,
                                         unsigned int size, uint64_t value)
{
#if ESP32C3_WIFI_DIAGNOSTICS
    uint32_t *counts = is_write ? esp32c3_wifi_mac_mmio_writes :
                                  esp32c3_wifi_mac_mmio_reads;
    size_t slot = addr / sizeof(uint32_t);
    uint32_t count = __atomic_add_fetch(&counts[slot], 1, __ATOMIC_RELAXED);

    if (count <= 4 || (count & (count - 1)) == 0) {
        fprintf(stderr,
                "esp32c3-wifi-mac-mmio: %s addr=0x%08" PRIx64
                " size=%u value=0x%08" PRIx64 " count=%u\n",
                is_write ? "write" : "read",
                (uint64_t)(ESP32C3_WIFI_MAC_BASE + addr), size, value, count);
        fflush(stderr);
    }
#else
    (void)addr;
    (void)is_write;
    (void)size;
    (void)value;
#endif
}

static void esp32c3_wifi_update_irq(Esp32C3WifiState *s)
{
    qemu_set_irq(s->irq, s->raw_interrupt != 0);
}

static void esp32c3_wifi_raise_irq(Esp32C3WifiState *s, uint32_t status)
{
    s->raw_interrupt |= status;
    esp32c3_wifi_update_irq(s);
}

void esp32c3_wifi_set_channel(Esp32C3WifiState *s, unsigned int channel)
{
    if (channel >= 1 && channel <= 14) {
        s->net.channel = channel;
    }
}

static void esp32c3_wifi_register_mac(Esp32C3WifiState *s,
                                      hwaddr low_reg, hwaddr high_reg,
                                      uint8_t address[6])
{
    uint32_t low = s->mac_registers[low_reg / sizeof(uint32_t)];
    uint32_t high = s->mac_registers[high_reg / sizeof(uint32_t)];

    address[0] = low;
    address[1] = low >> 8;
    address[2] = low >> 16;
    address[3] = low >> 24;
    address[4] = high;
    address[5] = high >> 8;
}

static bool esp32c3_wifi_matches_address(Esp32C3WifiState *s,
                                         const uint8_t address[6],
                                         hwaddr low_reg, hwaddr high_reg)
{
    uint8_t filter[6];

    esp32c3_wifi_register_mac(s, low_reg, high_reg, filter);
    return !memcmp(address, BROADCAST, sizeof(filter)) ||
           !memcmp(address, filter, sizeof(filter));
}

static uint64_t esp32c3_wifi_read(void *opaque, hwaddr addr,
                                 unsigned int size)
{
    Esp32C3WifiState *s = ESP32C3_WIFI(opaque);
    uint32_t value;

    if (addr >= ESP32C3_WIFI_REGS_SIZE || (addr & 3) || size != 4) {
        return 0;
    }

    value = s->registers[addr / sizeof(uint32_t)];
    switch (addr) {
    case A_C3_WIFI_DMA_IN_STATUS:
        value = 0;
        break;
    case A_C3_WIFI_DMA_INT_STATUS:
    case A_C3_WIFI_DMA_INT_CLR:
        value = s->raw_interrupt;
        break;
    case A_C3_WIFI_STATUS:
    case A_C3_WIFI_DMA_OUT_STATUS:
        value = 1;
        break;
    default:
        break;
    }

    esp32c3_wifi_trace_mmio(addr, false, size, value);
    return value;
}

static bool esp32c3_wifi_read_tx_frame(uint32_t outlink,
                                       mac80211_frame *frame,
                                       Esp32C3WifiDmaDesc *desc)
{
    hwaddr desc_addr = ESP32C3_WIFI_DMA_ADDRESS_BASE |
                       (outlink & ESP32C3_WIFI_DMA_ADDRESS_MASK);

    if (address_space_read(&address_space_memory, desc_addr,
                           MEMTXATTRS_UNSPECIFIED, desc,
                           sizeof(*desc)) != MEMTX_OK ||
        !desc->length || desc->length > ESP32C3_WIFI_MAX_FRAME_SIZE) {
        return false;
    }

    if (address_space_read(&address_space_memory, desc->address,
                           MEMTXATTRS_UNSPECIFIED, frame,
                           desc->length) != MEMTX_OK) {
        return false;
    }

    frame->frame_length = desc->length;
    frame->next_frame = NULL;
    return true;
}

static void esp32c3_wifi_start_tx(Esp32C3WifiState *s, uint32_t outlink)
{
    Esp32C3WifiDmaDesc desc = { 0 };
    mac80211_frame frame = { 0 };

    if (!(outlink & 0xc0000000)) {
        return;
    }

#if ESP32C3_WIFI_DIAGNOSTICS
    s->tx_frames++;
#endif
    if (!esp32c3_wifi_read_tx_frame(outlink, &frame, &desc)) {
        hwaddr desc_addr = ESP32C3_WIFI_DMA_ADDRESS_BASE |
                           (outlink & ESP32C3_WIFI_DMA_ADDRESS_MASK);

        qemu_log_mask(LOG_GUEST_ERROR,
                      "esp32c3-wifi: invalid TX descriptor "
                      "outlink=0x%08x desc=0x%08x len=%u\n",
                      outlink, (uint32_t)desc_addr, desc.length);
        return;
    }

#if ESP32C3_WIFI_DIAGNOSTICS
    if (s->tx_frames <= 32 || (s->tx_frames & (s->tx_frames - 1)) == 0) {
        fprintf(stderr,
                "esp32c3-wifi-tx: frame=%u type=%u subtype=%u len=%u"
                " addr1=%02x:%02x:%02x:%02x:%02x:%02x"
                " addr2=%02x:%02x:%02x:%02x:%02x:%02x"
                " addr3=%02x:%02x:%02x:%02x:%02x:%02x\n",
                s->tx_frames, frame.frame_control.type,
                frame.frame_control.sub_type, frame.frame_length,
                frame.destination_address[0], frame.destination_address[1],
                frame.destination_address[2], frame.destination_address[3],
                frame.destination_address[4], frame.destination_address[5],
                frame.source_address[0], frame.source_address[1],
                frame.source_address[2], frame.source_address[3],
                frame.source_address[4], frame.source_address[5],
                frame.bssid_address[0], frame.bssid_address[1],
                frame.bssid_address[2], frame.bssid_address[3],
                frame.bssid_address[4], frame.bssid_address[5]);
        fflush(stderr);
    }
#endif
    s->tx_pending = true;
    esp_wifi_net_handle_frame(&s->net, &frame);
}

static uint64_t esp32c3_wifi_mac_read(void *opaque, hwaddr addr,
                                     unsigned int size)
{
    Esp32C3WifiState *s = ESP32C3_WIFI(opaque);
    uint32_t value;

    if (addr >= ESP32C3_WIFI_MAC_REGS_SIZE || (addr & 3) || size != 4) {
        return 0;
    }

    value = s->mac_registers[addr / sizeof(uint32_t)];
    switch (addr) {
    case A_C3_WIFI_MAC_RX_CONTROL:
        value &= ~R_C3_WIFI_MAC_RX_CONTROL_DSCR_RELOAD_MASK;
        break;
    case A_C3_WIFI_MAC_RX_BASE:
        value = s->dma_inlink_address;
        break;
    case A_C3_WIFI_MAC_TXQ_COMPLETE_CLR:
        value = 0;
        break;
    case A_C3_WIFI_MAC_TXQ_COMPLETE:
        break;
    case A_C3_WIFI_MAC_DMA_INT_STATUS:
    case A_C3_WIFI_MAC_DMA_INT_CLR:
        value = s->raw_interrupt;
        break;
    case A_C3_WIFI_DMA_OUT_STATUS:
        value = 1;
        break;
    default:
        break;
    }

    esp32c3_wifi_trace_mac_mmio(addr, false, size, value);
    return value;
}

static void esp32c3_wifi_mac_write(void *opaque, hwaddr addr, uint64_t value,
                                   unsigned int size)
{
    Esp32C3WifiState *s = ESP32C3_WIFI(opaque);
    uint32_t reg_value = value;
    uint32_t queue;

    if (addr >= ESP32C3_WIFI_MAC_REGS_SIZE || (addr & 3) || size != 4) {
        return;
    }

    /* Store before dispatch because TX completion may be synchronous. */
    s->mac_registers[addr / sizeof(uint32_t)] = reg_value;
    esp32c3_wifi_trace_mac_mmio(addr, true, size, reg_value);

    switch (addr) {
    case A_C3_WIFI_MAC_RX_BASE:
        s->dma_inlink_address = reg_value;
        break;
    case A_C3_WIFI_MAC_RX_CONTROL:
        if (reg_value & R_C3_WIFI_MAC_RX_CONTROL_DSCR_RELOAD_MASK) {
            Esp32C3WifiDmaDesc desc = { 0 };

            if (s->dma_inlink_address &&
                address_space_read(&address_space_memory,
                                   s->dma_inlink_address,
                                   MEMTXATTRS_UNSPECIFIED, &desc,
                                   sizeof(desc)) == MEMTX_OK) {
                s->mac_registers[A_C3_WIFI_MAC_RX_NEXT /
                                 sizeof(uint32_t)] = desc.next;
                s->mac_registers[A_C3_WIFI_MAC_RX_LAST /
                                 sizeof(uint32_t)] =
                    s->dma_inlink_address & ESP32C3_WIFI_DMA_ADDRESS_MASK;
                s->mac_registers[A_C3_WIFI_MAC_RX_LAST_HIGH /
                                 sizeof(uint32_t)] =
                    s->dma_inlink_address & 0xfff00000;
            }
            /* Descriptor reload is synchronous in this model. */
            s->mac_registers[addr / sizeof(uint32_t)] &=
                ~R_C3_WIFI_MAC_RX_CONTROL_DSCR_RELOAD_MASK;
        }
        break;
    case A_C3_WIFI_MAC_DMA_INT_CLR:
        s->raw_interrupt &= ~reg_value;
        esp32c3_wifi_update_irq(s);
        break;
    case A_C3_WIFI_MAC_TXQ_COMPLETE_CLR:
        s->mac_registers[A_C3_WIFI_MAC_TXQ_COMPLETE / sizeof(uint32_t)] &=
            ~(reg_value & R_C3_WIFI_MAC_TXQ_COMPLETE_QUEUES_MASK);
        break;
    default:
        if (addr <= A_C3_WIFI_MAC_DMA_OUTLINK &&
            addr >= A_C3_WIFI_MAC_DMA_OUTLINK -
                    (ESP32C3_WIFI_TX_QUEUE_COUNT - 1) *
                    ESP32C3_WIFI_TX_OUTLINK_STRIDE &&
            (A_C3_WIFI_MAC_DMA_OUTLINK - addr) %
                    ESP32C3_WIFI_TX_OUTLINK_STRIDE == 0 &&
            (reg_value & 0xc0000000)) {
            queue = (A_C3_WIFI_MAC_DMA_OUTLINK - addr) /
                    ESP32C3_WIFI_TX_OUTLINK_STRIDE;
            s->tx_pending_queue = queue;
            esp32c3_wifi_start_tx(s, reg_value);
        }
        break;
    }
}

static void esp32c3_wifi_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned int size)
{
    Esp32C3WifiState *s = ESP32C3_WIFI(opaque);
    uint32_t reg_value = value;

    if (addr >= ESP32C3_WIFI_REGS_SIZE || (addr & 3) || size != 4) {
        return;
    }

    /* Store before dispatch: a TX completion may be delivered synchronously. */
    s->registers[addr / sizeof(uint32_t)] = reg_value;
    esp32c3_wifi_trace_mmio(addr, true, size, reg_value);

    switch (addr) {
    case A_C3_WIFI_DMA_INLINK:
        s->dma_inlink_address = reg_value;
        break;
    case A_C3_WIFI_DMA_INT_CLR:
        s->raw_interrupt &= ~reg_value;
        esp32c3_wifi_update_irq(s);
        break;
    case A_C3_WIFI_DMA_OUTLINK:
        s->tx_pending_queue = 0;
        esp32c3_wifi_start_tx(s, reg_value);
        break;
    default:
        break;
    }
}

static bool esp32c3_wifi_receive_frame(void *opaque, mac80211_frame *frame,
                                       int length, int signal_strength)
{
    Esp32C3WifiState *s = opaque;
    Esp32C3WifiDmaDesc desc;
    Esp32C3WifiRxCtrl rx_ctrl;
    uint8_t rx_buffer[sizeof(rx_ctrl) + ESP32C3_WIFI_MAX_FRAME_SIZE];
    uint8_t rx_destination[6];
    const uint8_t *rx_bssid = frame->bssid_address;
    uint8_t mac0[6], mac1[6], bssid0[6], bssid1[6];
    size_t dma_length;
    uint32_t descriptor_address;

    if (!s->dma_inlink_address || length < 0 ||
        length > ESP32C3_WIFI_MAX_FRAME_SIZE) {
        return false;
    }

    descriptor_address = s->dma_inlink_address;
    if (address_space_read(&address_space_memory, descriptor_address,
                           MEMTXATTRS_UNSPECIFIED, &desc,
                           sizeof(desc)) != MEMTX_OK) {
        return false;
    }

    dma_length = sizeof(rx_ctrl) + length;
    if (!desc.size || dma_length > desc.size || dma_length > sizeof(rx_buffer)) {
        return false;
    }

    memset(&rx_ctrl, 0, sizeof(rx_ctrl));
    rx_ctrl.rssi = signal_strength;
    rx_ctrl.rate = 11;
    rx_ctrl.sig_len = length;
    rx_ctrl.noise_floor = -97;
    rx_ctrl.channel = s->net.channel;
    rx_ctrl.timestamp = getQemu_ns() / 1000;

    memcpy(rx_destination, frame->destination_address, sizeof(rx_destination));
    if ((frame->frame_control.flags & 0x03) == 0x02) {
        rx_bssid = frame->source_address;
    } else if ((frame->frame_control.flags & 0x03) == 0x01) {
        rx_bssid = frame->destination_address;
    }

    rx_ctrl.damatch0 = esp32c3_wifi_matches_address(
        s, rx_destination, ESP32C3_WIFI_MAC_ADDR0_LOW,
        ESP32C3_WIFI_MAC_ADDR0_HIGH);
    rx_ctrl.damatch1 = esp32c3_wifi_matches_address(
        s, rx_destination, ESP32C3_WIFI_MAC_ADDR1_LOW,
        ESP32C3_WIFI_MAC_ADDR1_HIGH);
    rx_ctrl.bssidmatch0 = esp32c3_wifi_matches_address(
        s, rx_bssid, ESP32C3_WIFI_BSSID0_LOW,
        ESP32C3_WIFI_BSSID0_HIGH);
    rx_ctrl.bssidmatch1 = esp32c3_wifi_matches_address(
        s, rx_bssid, ESP32C3_WIFI_BSSID1_LOW,
        ESP32C3_WIFI_BSSID1_HIGH);
    /* During station scanning the guest's BSSID slots may still contain its
     * own MAC. Treat matching beacons/probe responses as wildcard-BSSID hits;
     * otherwise the driver rejects scan results before it can program the AP
     * BSSID and begin authentication. */
    if (s->net.mode == Esp32_Mode_Station &&
        s->net.ap_state == Esp32_WLAN__STATE_NOT_AUTHENTICATED &&
        frame->frame_control.type == IEEE80211_TYPE_MGT &&
        (frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_BEACON ||
         frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_PROBE_RESP)) {
        rx_ctrl.bssidmatch0 |= rx_ctrl.damatch0;
        rx_ctrl.bssidmatch1 |= rx_ctrl.damatch1;
    }
    esp32c3_wifi_register_mac(s, ESP32C3_WIFI_MAC_ADDR0_LOW,
                              ESP32C3_WIFI_MAC_ADDR0_HIGH, mac0);
    esp32c3_wifi_register_mac(s, ESP32C3_WIFI_MAC_ADDR1_LOW,
                              ESP32C3_WIFI_MAC_ADDR1_HIGH, mac1);
    esp32c3_wifi_register_mac(s, ESP32C3_WIFI_BSSID0_LOW,
                              ESP32C3_WIFI_BSSID0_HIGH, bssid0);
    esp32c3_wifi_register_mac(s, ESP32C3_WIFI_BSSID1_LOW,
                              ESP32C3_WIFI_BSSID1_HIGH, bssid1);

#if ESP32C3_WIFI_DIAGNOSTICS
    s->rx_frames++;
    if (s->rx_frames <= 32 ||
        (s->rx_frames & (s->rx_frames - 1)) == 0) {
        fprintf(stderr,
                "esp32c3-wifi-rx: frame=%u type=%u subtype=%u len=%d"
                " channel=%d rssi=%d desc=0x%08x size=%u"
                " da_match=%u/%u bssid_match=%u/%u\n",
                s->rx_frames, frame->frame_control.type,
                frame->frame_control.sub_type, length, s->net.channel,
                signal_strength, descriptor_address, desc.size,
                (unsigned)rx_ctrl.damatch0, (unsigned)rx_ctrl.damatch1,
                (unsigned)rx_ctrl.bssidmatch0,
                (unsigned)rx_ctrl.bssidmatch1);
        fprintf(stderr,
                "esp32c3-wifi-rx: addr1=%02x:%02x:%02x:%02x:%02x:%02x"
                " addr2=%02x:%02x:%02x:%02x:%02x:%02x"
                " addr3=%02x:%02x:%02x:%02x:%02x:%02x"
                " mac0=%02x:%02x:%02x:%02x:%02x:%02x"
                " mac1=%02x:%02x:%02x:%02x:%02x:%02x"
                " bssid0=%02x:%02x:%02x:%02x:%02x:%02x"
                " bssid1=%02x:%02x:%02x:%02x:%02x:%02x\n",
                frame->destination_address[0], frame->destination_address[1],
                frame->destination_address[2], frame->destination_address[3],
                frame->destination_address[4], frame->destination_address[5],
                frame->source_address[0], frame->source_address[1],
                frame->source_address[2], frame->source_address[3],
                frame->source_address[4], frame->source_address[5],
                frame->bssid_address[0], frame->bssid_address[1],
                frame->bssid_address[2], frame->bssid_address[3],
                frame->bssid_address[4], frame->bssid_address[5],
                mac0[0], mac0[1], mac0[2], mac0[3], mac0[4], mac0[5],
                mac1[0], mac1[1], mac1[2], mac1[3], mac1[4], mac1[5],
                bssid0[0], bssid0[1], bssid0[2], bssid0[3], bssid0[4],
                bssid0[5], bssid1[0], bssid1[1], bssid1[2], bssid1[3],
                bssid1[4], bssid1[5]);
        fflush(stderr);
    }
#endif

    memcpy(rx_buffer, &rx_ctrl, sizeof(rx_ctrl));
    memcpy(rx_buffer + sizeof(rx_ctrl), frame, length);
    if (address_space_write(&address_space_memory, desc.address,
                            MEMTXATTRS_UNSPECIFIED, rx_buffer,
                            dma_length) != MEMTX_OK) {
        return false;
    }

    desc.length = dma_length;
    desc.eof = 1;
    /* The C3 driver gives descriptors to the MAC with owner=1. Return the
     * completed descriptor to the guest CPU along with EOF and the length. */
    desc.owner = 0;
    if (address_space_write(&address_space_memory, descriptor_address,
                            MEMTXATTRS_UNSPECIFIED, &desc,
                            sizeof(uint32_t)) != MEMTX_OK) {
        return false;
    }

    s->dma_inlink_address = desc.next;
    s->mac_registers[A_C3_WIFI_MAC_RX_NEXT / sizeof(uint32_t)] = desc.next;
    s->mac_registers[A_C3_WIFI_MAC_RX_LAST / sizeof(uint32_t)] =
        descriptor_address & ESP32C3_WIFI_DMA_ADDRESS_MASK;
    s->mac_registers[A_C3_WIFI_MAC_RX_LAST_HIGH / sizeof(uint32_t)] =
        descriptor_address & 0xfff00000;
    esp32c3_wifi_raise_irq(s, ESP32C3_WIFI_RX_DONE);
    return true;
}

static void esp32c3_wifi_tx_complete(void *opaque)
{
    Esp32C3WifiState *s = opaque;
    uint32_t queue = s->tx_pending_queue;
    hwaddr result_reg;
    hwaddr outlink_reg;

    if (!s->tx_pending) {
        return;
    }

    if (queue >= ESP32C3_WIFI_TX_QUEUE_COUNT) {
        queue = 0;
    }
    result_reg = A_C3_WIFI_MAC_TXQ0_RESULT -
                 queue * ESP32C3_WIFI_TX_RESULT_STRIDE;
    outlink_reg = A_C3_WIFI_MAC_DMA_OUTLINK -
                  queue * ESP32C3_WIFI_TX_OUTLINK_STRIDE;
    s->mac_registers[result_reg / sizeof(uint32_t)] = 0;
    s->mac_registers[A_C3_WIFI_MAC_TXQ_COMPLETE / sizeof(uint32_t)] |=
        1U << queue;
    s->mac_registers[outlink_reg / sizeof(uint32_t)] &= ~0xc0000000U;
    if (queue == 0) {
        s->registers[A_C3_WIFI_DMA_OUTLINK / sizeof(uint32_t)] &=
            ~0xc0000000U;
    }
    s->tx_pending = false;
#if ESP32C3_WIFI_DIAGNOSTICS
    fprintf(stderr,
            "esp32c3-wifi-tx-complete: queue=%u bitmap=0x%08x result=0\n",
            queue,
            s->mac_registers[A_C3_WIFI_MAC_TXQ_COMPLETE / sizeof(uint32_t)]);
    fflush(stderr);
#endif
    esp32c3_wifi_raise_irq(s, ESP32C3_WIFI_TX_DONE);
}

static void esp32c3_wifi_set_ack_status(void *opaque, bool ack)
{
    Esp32C3WifiState *s = opaque;

    /* The C3 adapter has no separate PHY device; retain semantic ACK state. */
    s->ack_status = ack;
}

static const EspWifiNetOps esp32c3_wifi_net_ops = {
    .receive_frame = esp32c3_wifi_receive_frame,
    .tx_complete = esp32c3_wifi_tx_complete,
    .set_ack_status = esp32c3_wifi_set_ack_status,
};

static const MemoryRegionOps esp32c3_wifi_ops = {
    .read = esp32c3_wifi_read,
    .write = esp32c3_wifi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static const MemoryRegionOps esp32c3_wifi_mac_ops = {
    .read = esp32c3_wifi_mac_read,
    .write = esp32c3_wifi_mac_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32c3_wifi_reset(DeviceState *dev)
{
    Esp32C3WifiState *s = ESP32C3_WIFI(dev);

    memset(s->registers, 0, sizeof(s->registers));
    memset(s->mac_registers, 0, sizeof(s->mac_registers));
    s->raw_interrupt = 0;
    s->dma_inlink_address = 0;
#if ESP32C3_WIFI_DIAGNOSTICS
    s->tx_frames = 0;
    s->rx_frames = 0;
#endif
    s->tx_pending_queue = 0;
    s->tx_pending = false;
    s->ack_status = false;
    qemu_set_irq(s->irq, 0);
    if (s->net_initialized) {
        esp_wifi_net_reset(&s->net);
    }
}

static void esp32c3_wifi_realize(DeviceState *dev, Error **errp)
{
    Esp32C3WifiState *s = ESP32C3_WIFI(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    memory_region_init_io(&s->iomem, OBJECT(dev), &esp32c3_wifi_ops, s,
                          TYPE_ESP32C3_WIFI, ESP32C3_WIFI_REGS_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    memory_region_init_io(&s->mac_iomem, OBJECT(dev), &esp32c3_wifi_mac_ops, s,
                          "esp32c3-wifi-mac", ESP32C3_WIFI_MAC_REGS_SIZE);
    sysbus_init_mmio(sbd, &s->mac_iomem);
    sysbus_init_irq(sbd, &s->irq);

    memcpy(s->net.macaddr, s->conf.macaddr.a, sizeof(s->net.macaddr));
    esp_wifi_net_init(&s->net, dev, &s->conf, &esp32c3_wifi_net_ops, s);
    s->net_initialized = true;
}

static void esp32c3_wifi_unrealize(DeviceState *dev)
{
    Esp32C3WifiState *s = ESP32C3_WIFI(dev);

    if (s->net_initialized) {
        esp_wifi_net_cleanup(&s->net);
        s->net_initialized = false;
    }
}

static Property esp32c3_wifi_properties[] = {
    DEFINE_NIC_PROPERTIES(Esp32C3WifiState, conf),
    DEFINE_PROP_END_OF_LIST(),
};

static void esp32c3_wifi_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = esp32c3_wifi_realize;
    dc->unrealize = esp32c3_wifi_unrealize;
    device_class_set_legacy_reset(dc, esp32c3_wifi_reset);
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
    dc->desc = "ESP32-C3 Wi-Fi MAC";
    device_class_set_props(dc, esp32c3_wifi_properties);
}

static const TypeInfo esp32c3_wifi_info = {
    .name = TYPE_ESP32C3_WIFI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp32C3WifiState),
    .class_init = esp32c3_wifi_class_init,
};

static void esp32c3_wifi_register_types(void)
{
    type_register_static(&esp32c3_wifi_info);
}

type_init(esp32c3_wifi_register_types)
