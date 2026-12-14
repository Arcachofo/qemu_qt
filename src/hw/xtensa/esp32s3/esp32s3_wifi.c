#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/error-report.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "hw/xtensa/esp32/esp32_wlan.h"
#include "hw/xtensa/esp32s3/esp32s3_rng.h"
#include "hw/xtensa/esp32s3/esp32s3_wifi.h"
#include "exec/address-spaces.h"
#include "target/xtensa/cpu.h"
#include "system/simuliface.h"

/*
 * DMA descriptor format used by the S3 Wi-Fi MAC. The descriptor is fetched
 * from guest memory; do not expose it as part of the shared network backend.
 * The precise S3 field semantics still need confirmation from an S3 driver
 * trace.
 */
typedef struct Esp32s3WifiDmaDesc {
    unsigned size:12;
    unsigned length:12;
    unsigned :6;
    unsigned eof:1;
    unsigned owner:1;
    uint32_t address;
    uint32_t next;
} QEMU_PACKED Esp32s3WifiDmaDesc;

/* Layout from ESP32-S3 esp_wifi_types_native.h (IDF 5.5), with hardware
 * destination-match bits used by wDev_ProcessRxSucData() at 0x42099808
 * in the wifi_connect firmware. The public callback header reserves them. */
typedef struct Esp32s3WifiRxCtrl {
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
} QEMU_PACKED Esp32s3WifiRxCtrl;

QEMU_BUILD_BUG_ON(sizeof(Esp32s3WifiDmaDesc) != 12);
QEMU_BUILD_BUG_ON(sizeof(Esp32s3WifiRxCtrl) != 48);
QEMU_BUILD_BUG_ON(ESP32S3_WIFI_BASE + ESP32S3_WIFI_REGS_SIZE !=
                  DR_REG_NRX_BASE);
QEMU_BUILD_BUG_ON(ESP32S3_WIFI_MAC_BASE + ESP32S3_WIFI_MAC_REGS_SIZE >
                  ESP32S3_RNG_BASE - 0x7c);

/* The S3 HAL register offsets are firmware-observed; IRQ bits remain provisional. */
#define ESP32S3_WIFI_TX_DONE       0x00000080
#define ESP32S3_WIFI_RX_DONE       0x01004024
#define ESP32S3_WIFI_DRAM_BASE     0x3fc00000
#define ESP32S3_WIFI_DRAM_MASK     0x000fffff
#define ESP32S3_WIFI_RX_DESC_ADDR_MASK 0x000fffff

#define ESP32S3_MMIO_TRACE_END  (ESP32S3_IO_START_ADDR + 0xd1000)
#define ESP32S3_MMIO_TRACE_SLOTS \
    ((ESP32S3_MMIO_TRACE_END - ESP32S3_IO_START_ADDR) / sizeof(uint32_t))

#if ESP32S3_WIFI_DIAGNOSTICS
static uint32_t esp32s3_wifi_mmio_reads[ESP32S3_MMIO_TRACE_SLOTS];
static uint32_t esp32s3_wifi_mmio_writes[ESP32S3_MMIO_TRACE_SLOTS];
#endif

void esp32s3_wifi_trace_mmio(const char *source, hwaddr addr, bool is_write,
                             unsigned int size, uint64_t value)
{
#if ESP32S3_WIFI_DIAGNOSTICS
    uint32_t *counts;
    uint32_t count;
    size_t slot;
    uint64_t pc = 0;
    int cpu_index = -1;

    if (addr < ESP32S3_IO_START_ADDR || addr >= ESP32S3_MMIO_TRACE_END) {
        return;
    }
    slot = (addr - ESP32S3_IO_START_ADDR) / sizeof(uint32_t);

    counts = is_write ? esp32s3_wifi_mmio_writes : esp32s3_wifi_mmio_reads;
    count = __atomic_add_fetch(&counts[slot], 1, __ATOMIC_RELAXED);
    if (current_cpu) {
        pc = XTENSA_CPU(current_cpu)->env.pc;
        cpu_index = current_cpu->cpu_index;
    }

    /* Keep every device-window write so TX/channel commands are not skipped;
     * sample repeated reads and generic fallback writes to limit log volume. */
    if ((is_write && (!strcmp(source, "adapter") ||
                      !strcmp(source, "mac"))) ||
        count <= 4 || (count & (count - 1)) == 0) {
        fprintf(stderr,
                "[esp32s3-mmio] src=%s %s addr=0x%08" PRIx64
                " size=%u value=0x%" PRIx64 " cpu=%d pc=0x%08" PRIx64
                " count=%u\n",
                source, is_write ? "write" : "read", (uint64_t)addr,
                size, value, cpu_index, pc, count);
        fflush(stderr);
    }
#else
    (void)source;
    (void)addr;
    (void)is_write;
    (void)size;
    (void)value;
#endif
}

static void esp32s3_wifi_update_irq(Esp32s3WifiState *s)
{
    qemu_set_irq(s->irq, s->raw_interrupt != 0);
}

static void esp32s3_wifi_raise_interrupt(Esp32s3WifiState *s,
                                         uint32_t status)
{
    s->raw_interrupt |= status;
    esp32s3_wifi_update_irq(s);
}

static uint64_t esp32s3_wifi_read(void *opaque, hwaddr addr,
                                  unsigned int size)
{
    Esp32s3WifiState *s = ESP32S3_WIFI(opaque);
    uint32_t value;

    if (addr >= ESP32S3_WIFI_REGS_SIZE || (addr & 3)) {
        return 0;
    }

    value = s->registers[addr / sizeof(uint32_t)];
    esp32s3_wifi_trace_mmio("adapter", ESP32S3_WIFI_BASE + addr, false,
                            size, value);

    return value;
}

static void esp32s3_wifi_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned int size)
{
    Esp32s3WifiState *s = ESP32S3_WIFI(opaque);
    uint32_t reg_value = value;

    if (addr >= ESP32S3_WIFI_REGS_SIZE || (addr & 3)) {
        return;
    }

    s->registers[addr / sizeof(uint32_t)] = reg_value;
    esp32s3_wifi_trace_mmio("adapter", ESP32S3_WIFI_BASE + addr, true,
                            size, reg_value);
}

static bool esp32s3_wifi_read_tx_frame(uint32_t link,
                                       mac80211_frame *frame,
                                       Esp32s3WifiDmaDesc *desc)
{
    hwaddr desc_addr = ESP32S3_WIFI_DRAM_BASE |
                       (link & ESP32S3_WIFI_DRAM_MASK);
    size_t wire_capacity = IEEE80211_HEADER_SIZE +
                           sizeof(frame->data_and_fcs);

    if (address_space_read(&address_space_memory, desc_addr,
                           MEMTXATTRS_UNSPECIFIED, desc,
                           sizeof(*desc)) != MEMTX_OK ||
        !desc->length || desc->length > wire_capacity) {
        return false;
    }
    /* In the S3 firmware trace, the second management TX has length=30 and
     * size=28. The descriptor size field is not a TX length bound here; only
     * cap the actual wire length against the host frame storage. */
    if (address_space_read(&address_space_memory, desc->address,
                           MEMTXATTRS_UNSPECIFIED, frame,
                           desc->length) != MEMTX_OK) {
        return false;
    }

    frame->frame_length = desc->length;
    frame->next_frame = NULL;
    return true;
}

static void esp32s3_wifi_sync_station_mac(Esp32s3WifiState *s);

static uint64_t esp32s3_wifi_mac_read(void *opaque, hwaddr addr,
                                      unsigned int size)
{
    Esp32s3WifiState *s = ESP32S3_WIFI(opaque);
    uint32_t value;

    if (addr >= ESP32S3_WIFI_MAC_REGS_SIZE || (addr & 3)) {
        return 0;
    }

    value = s->mac_registers[addr / sizeof(uint32_t)];
    if (addr == A_ESP32S3_WIFI_MAC_READY_STATUS) {
        value |= 1;
    } else if (addr == A_ESP32S3_WIFI_MAC_DMA_INT_STATUS ||
               addr == A_ESP32S3_WIFI_MAC_DMA_INT_CLR) {
        value = s->raw_interrupt;
    } else if (addr == A_ESP32S3_WIFI_MAC_TXQ_COMPLETE_CLR) {
        value = 0;
    }

    esp32s3_wifi_trace_mmio("mac", ESP32S3_WIFI_MAC_BASE + addr, false,
                            size, value);
    return value;
}

static void esp32s3_wifi_mac_write(void *opaque, hwaddr addr, uint64_t value,
                                   unsigned int size)
{
    Esp32s3WifiState *s = ESP32S3_WIFI(opaque);
    uint32_t reg_value = value;

    if (addr >= ESP32S3_WIFI_MAC_REGS_SIZE || (addr & 3)) {
        return;
    }

    if (addr == A_ESP32S3_WIFI_MAC_READY_STATUS) {
        reg_value |= 1;
    }
    /* Store before dispatch: the backend may complete TX synchronously and
     * update the outlink register from inside esp_wifi_net_handle_frame(). */
    s->mac_registers[addr / sizeof(uint32_t)] = reg_value;
    if (addr == A_ESP32S3_WIFI_MAC_RX_CONTROL) {
        /* S3 hal_mac_rx_set_dscr_reload() sets bit 0 and
         * hal_mac_rx_is_dscr_reload() polls it until hardware clears it.
         * Descriptor fetches are synchronous here, so complete the request
         * immediately while preserving the other RX control bits. */
        s->mac_registers[addr / sizeof(uint32_t)] &=
            ~R_ESP32S3_WIFI_MAC_RX_CONTROL_DSCR_RELOAD_MASK;
    } else if (addr == A_ESP32S3_WIFI_MAC_RX_BASE) {
        s->dma_inlink_address = reg_value;
    } else if (addr == A_ESP32S3_WIFI_MAC_DMA_INT_CLR) {
        s->raw_interrupt &= ~reg_value;
        esp32s3_wifi_update_irq(s);
    } else if (addr == A_ESP32S3_WIFI_MAC_TXQ_COMPLETE_CLR) {
        s->mac_registers[A_ESP32S3_WIFI_MAC_TXQ_COMPLETE / sizeof(uint32_t)] &=
            ~(reg_value & R_ESP32S3_WIFI_MAC_TXQ_COMPLETE_QUEUES_MASK);
    } else if (addr == A_ESP32S3_WIFI_MAC_ADDR1_LOW ||
               addr == A_ESP32S3_WIFI_MAC_ADDR1_HIGH) {
        esp32s3_wifi_sync_station_mac(s);
    } else if (addr <= A_ESP32S3_WIFI_MAC_DMA_OUTLINK &&
               addr >= A_ESP32S3_WIFI_MAC_DMA_OUTLINK -
                       (ESP32S3_WIFI_TX_QUEUE_COUNT - 1) *
                       ESP32S3_WIFI_TX_OUTLINK_STRIDE &&
               (A_ESP32S3_WIFI_MAC_DMA_OUTLINK - addr) %
                   ESP32S3_WIFI_TX_OUTLINK_STRIDE == 0 &&
               (reg_value & 0xc0000000)) {
        Esp32s3WifiDmaDesc desc = { 0 };
        mac80211_frame frame = { 0 };
        hwaddr desc_addr = ESP32S3_WIFI_DRAM_BASE |
                           (reg_value & ESP32S3_WIFI_DRAM_MASK);

        s->tx_frames++;
        if (esp32s3_wifi_read_tx_frame(reg_value, &frame, &desc)) {
            /* Network TX may complete synchronously; mark it pending first. */
            s->tx_pending_queue = (A_ESP32S3_WIFI_MAC_DMA_OUTLINK - addr) /
                                  ESP32S3_WIFI_TX_OUTLINK_STRIDE;
            s->tx_pending = true;
#if ESP32S3_WIFI_DIAGNOSTICS
            fprintf(stderr,
                    "[esp32s3-wifi] TX #%u desc=0x%08" PRIx64
                    " data=0x%08" PRIx32 " len=%u type=%u subtype=%u"
                    " channel=%u queue=%u\n",
                    s->tx_frames, (uint64_t)desc_addr, desc.address,
                    frame.frame_length, frame.frame_control.type,
                    frame.frame_control.sub_type, s->net.channel,
                    s->tx_pending_queue);
            fflush(stderr);
#endif
            esp_wifi_net_handle_frame(&s->net, &frame);
        } else {
#if ESP32S3_WIFI_DIAGNOSTICS
            fprintf(stderr,
                    "[esp32s3-wifi] TX #%u invalid desc=0x%08" PRIx64
                    " outlink=0x%08" PRIx32 " data=0x%08" PRIx32
                    " len=%u size=%u\n",
                    s->tx_frames, (uint64_t)desc_addr, reg_value,
                    desc.address, desc.length, desc.size);
            fflush(stderr);
#endif
        }
    }
    esp32s3_wifi_trace_mmio("mac", ESP32S3_WIFI_MAC_BASE + addr, true,
                            size, value);
}

static bool esp32s3_wifi_matches_rx_address(Esp32s3WifiState *s,
                                           const uint8_t address[6],
                                           hwaddr low_reg, hwaddr high_reg)
{
    uint8_t macaddr[6];

    stl_le_p(macaddr, s->mac_registers[low_reg / sizeof(uint32_t)]);
    stw_le_p(macaddr + 4, s->mac_registers[high_reg / sizeof(uint32_t)]);
    return !memcmp(address, BROADCAST, sizeof(macaddr)) ||
           !memcmp(address, macaddr, sizeof(macaddr));
}

static void esp32s3_wifi_sync_station_mac(Esp32s3WifiState *s)
{
    uint8_t macaddr[6];

    /* The IDF 5.5 trace programs the nonzero network-side MAC in slot 1
     * (offsets 0x48/0x4c), while slot 0 remains the station RX address. Keep
     * the QEMU NIC identity synchronized with the nonzero slot. */
    stl_le_p(macaddr,
             s->mac_registers[A_ESP32S3_WIFI_MAC_ADDR1_LOW / sizeof(uint32_t)]);
    stw_le_p(macaddr + 4,
             s->mac_registers[A_ESP32S3_WIFI_MAC_ADDR1_HIGH / sizeof(uint32_t)]);
    esp_wifi_net_set_station_mac(&s->net, macaddr);
}

static bool esp32s3_wifi_receive_frame(void *opaque, mac80211_frame *frame,
                                       int length, int signal_strength)
{
    Esp32s3WifiState *s = opaque;
    Esp32s3WifiDmaDesc desc;
    Esp32s3WifiRxCtrl *rx_ctrl;
    const uint8_t *bssid_address;
    uint8_t rx_destination[6];
    uint8_t rx_buffer[sizeof(Esp32s3WifiRxCtrl) +
                      IEEE80211_HEADER_SIZE + 2316];
    size_t header_length = sizeof(Esp32s3WifiRxCtrl);
    size_t dma_length;
    uint32_t rx_desc_address;

    if (!s->dma_inlink_address || length < 0 ||
        length > IEEE80211_HEADER_SIZE + 2316) {
        return false;
    }

    rx_desc_address = s->dma_inlink_address;
    if (address_space_read(&address_space_memory, rx_desc_address,
                           MEMTXATTRS_UNSPECIFIED, &desc,
                           sizeof(desc)) != MEMTX_OK) {
        return false;
    }

    dma_length = header_length + length;
    if (dma_length > desc.size || dma_length > sizeof(rx_buffer)) {
        return false;
    }

    memset(rx_buffer, 0, header_length);
    rx_ctrl = (Esp32s3WifiRxCtrl *)rx_buffer;
    rx_ctrl->rssi = signal_strength;
    rx_ctrl->rate = 11;
    rx_ctrl->sig_len = length;
    rx_ctrl->noise_floor = -97;
    rx_ctrl->channel = s->net.channel;
    rx_ctrl->timestamp = getQemu_ns() / 1000;
    memcpy(rx_destination, frame->destination_address, sizeof(rx_destination));
    if (s->net.mode == Esp32_Mode_Station &&
        s->net.ap_state == Esp32_WLAN__STATE_ASSOCIATED &&
        frame->frame_control.type == IEEE80211_TYPE_DATA) {
        /* The current S3 firmware uses address slot 0 as its station RX
         * address (zero in this trace); slot 1 is the separate 02:00:... MAC. */
        stl_le_p(rx_destination,
                 s->mac_registers[A_ESP32S3_WIFI_MAC_ADDR0_LOW /
                                  sizeof(uint32_t)]);
        stw_le_p(rx_destination + 4,
                 s->mac_registers[A_ESP32S3_WIFI_MAC_ADDR0_HIGH /
                                  sizeof(uint32_t)]);
    }
    /* The driver discards normal RX frames unless an enabled interface's
     * destination-match bit is set (wDev_ProcessRxSucData, 0x42099a62).
     * Use the guest's MAC registers, not the NIC's initial backend address. */
    rx_ctrl->damatch0 = esp32s3_wifi_matches_rx_address(s,
        rx_destination, A_ESP32S3_WIFI_MAC_ADDR0_LOW,
        A_ESP32S3_WIFI_MAC_ADDR0_HIGH);
    rx_ctrl->damatch1 = esp32s3_wifi_matches_rx_address(s,
        rx_destination, A_ESP32S3_WIFI_MAC_ADDR1_LOW,
        A_ESP32S3_WIFI_MAC_ADDR1_HIGH);
    /* For FromDS data frames the BSSID is Addr2; Addr3 carries the Ethernet
     * source. Management/other three-address frames use Addr3 as BSSID here. */
    bssid_address = frame->bssid_address;
    if (frame->frame_control.type == IEEE80211_TYPE_DATA &&
        (frame->frame_control.flags & 0x03) == 0x02) {
        bssid_address = frame->source_address;
    }
    rx_ctrl->bssidmatch0 = esp32s3_wifi_matches_rx_address(s,
        bssid_address, A_ESP32S3_WIFI_MAC_BSSID0_LOW,
        A_ESP32S3_WIFI_MAC_BSSID0_HIGH);
    rx_ctrl->bssidmatch1 = esp32s3_wifi_matches_rx_address(s,
        bssid_address, A_ESP32S3_WIFI_MAC_BSSID1_LOW,
        A_ESP32S3_WIFI_MAC_BSSID1_HIGH);

    memcpy(rx_buffer + header_length, frame, length);
    if (memcmp(rx_destination, frame->destination_address,
               sizeof(rx_destination))) {
        memcpy(rx_buffer + header_length +
                   offsetof(mac80211_frame, destination_address),
               rx_destination, sizeof(rx_destination));
    }
    if (address_space_write(&address_space_memory, desc.address,
                            MEMTXATTRS_UNSPECIFIED, rx_buffer,
                            dma_length) != MEMTX_OK) {
        return false;
    }

    desc.length = dma_length;
    desc.eof = 1;
    if (address_space_write(&address_space_memory, rx_desc_address,
                            MEMTXATTRS_UNSPECIFIED, &desc,
                            sizeof(uint32_t)) != MEMTX_OK) {
        return false;
    }

    /* HAL reconstructs RXDSCR_LAST from this low address and the high bits in
     * MAC register 0xc64. Publish it before raising the RX-complete IRQ. */
    s->mac_registers[A_ESP32S3_WIFI_MAC_RX_LAST / sizeof(uint32_t)] =
        rx_desc_address & ESP32S3_WIFI_RX_DESC_ADDR_MASK;
#if ESP32S3_WIFI_DIAGNOSTICS
    fprintf(stderr,
            "[esp32s3-wifi] RX desc=0x%08" PRIx32
            " last=0x%08" PRIx32 " next=0x%08" PRIx32
            " len=%zu rssi=%d da=%02x:%02x:%02x:%02x:%02x:%02x"
            " src=%02x:%02x:%02x:%02x:%02x:%02x"
            " addr3=%02x:%02x:%02x:%02x:%02x:%02x"
            " da_match=%u/%u bssid_match=%u/%u\n",
            rx_desc_address,
            s->mac_registers[A_ESP32S3_WIFI_MAC_RX_LAST / sizeof(uint32_t)],
            desc.next, dma_length, (int)rx_ctrl->rssi,
            rx_destination[0], rx_destination[1], rx_destination[2],
            rx_destination[3], rx_destination[4], rx_destination[5],
            frame->source_address[0], frame->source_address[1],
            frame->source_address[2], frame->source_address[3],
            frame->source_address[4], frame->source_address[5],
            frame->bssid_address[0], frame->bssid_address[1],
            frame->bssid_address[2], frame->bssid_address[3],
            frame->bssid_address[4], frame->bssid_address[5],
            (unsigned)rx_ctrl->damatch0,
            (unsigned)rx_ctrl->damatch1, (unsigned)rx_ctrl->bssidmatch0,
            (unsigned)rx_ctrl->bssidmatch1);
    fflush(stderr);
#endif

    s->dma_inlink_address = desc.next;
    /* IRQ source is S3 Wi-Fi MAC; bit layout remains the newer-family candidate. */
    esp32s3_wifi_raise_interrupt(s, ESP32S3_WIFI_RX_DONE);
    return true;
}

static void esp32s3_wifi_tx_complete(void *opaque)
{
    Esp32s3WifiState *s = opaque;
    uint32_t queue = s->tx_pending_queue;
    hwaddr result_reg;
    hwaddr outlink_reg;

    if (!s->tx_pending) {
        return;
    }

    result_reg = A_ESP32S3_WIFI_MAC_TXQ0_RESULT -
                 queue * ESP32S3_WIFI_TX_RESULT_STRIDE;
    outlink_reg = A_ESP32S3_WIFI_MAC_DMA_OUTLINK -
                  queue * ESP32S3_WIFI_TX_OUTLINK_STRIDE;
    /* lmacProcessTxComplete() first reads the queue bitmap at 0xcb0,
     * then the PMD result. Status nibble [15:12] == 0 selects TX success;
     * [31:28] == 0 describes no preceding MPDUs in this single-frame TX.
     * Publish both before the IRQ, otherwise the guest sees no completed TX. */
    s->mac_registers[result_reg / sizeof(uint32_t)] = 0;
    s->mac_registers[A_ESP32S3_WIFI_MAC_TXQ_COMPLETE / sizeof(uint32_t)] |=
        1U << queue;
    s->mac_registers[outlink_reg / sizeof(uint32_t)] &= ~0xc0000000U;

    s->tx_pending = false;
#if ESP32S3_WIFI_DIAGNOSTICS
    fprintf(stderr,
            "[esp32s3-wifi] TX complete queue=%u queues=0x%08" PRIx32
            " result_addr=0x%08" PRIx64 " result=0x00000000\n",
            queue,
            s->mac_registers[A_ESP32S3_WIFI_MAC_TXQ_COMPLETE / sizeof(uint32_t)],
            (uint64_t)(ESP32S3_WIFI_MAC_BASE + result_reg));
    fflush(stderr);
#endif
    esp32s3_wifi_raise_interrupt(s, ESP32S3_WIFI_TX_DONE);
}

static void esp32s3_wifi_set_ack_status(void *opaque, bool ack)
{
    Esp32s3WifiState *s = opaque;

    /* Retain the semantic status locally; S3 PHY status is not a separate QOM
     * device in this machine. */
    s->ack_status = ack;
}

static const EspWifiNetOps esp32s3_wifi_net_ops = {
    .receive_frame = esp32s3_wifi_receive_frame,
    .tx_complete = esp32s3_wifi_tx_complete,
    .set_ack_status = esp32s3_wifi_set_ack_status,
};

static const MemoryRegionOps esp32s3_wifi_ops = {
    .read = esp32s3_wifi_read,
    .write = esp32s3_wifi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static const MemoryRegionOps esp32s3_wifi_mac_ops = {
    .read = esp32s3_wifi_mac_read,
    .write = esp32s3_wifi_mac_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32s3_wifi_reset(DeviceState *dev)
{
    Esp32s3WifiState *s = ESP32S3_WIFI(dev);

    memset(s->registers, 0, sizeof(s->registers));
    memset(s->mac_registers, 0, sizeof(s->mac_registers));
    s->raw_interrupt = 0;
    s->dma_inlink_address = 0;
    s->tx_frames = 0;
    s->tx_pending_queue = 0;
    s->tx_pending = false;
    s->ack_status = false;
    qemu_set_irq(s->irq, 0);
    esp_wifi_net_reset(&s->net);
}

static void esp32s3_wifi_realize(DeviceState *dev, Error **errp)
{
    Esp32s3WifiState *s = ESP32S3_WIFI(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    memory_region_init_io(&s->iomem, OBJECT(dev), &esp32s3_wifi_ops, s,
                          TYPE_ESP32S3_WIFI, ESP32S3_WIFI_REGS_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    memory_region_init_io(&s->mac_iomem, OBJECT(dev), &esp32s3_wifi_mac_ops, s,
                          "esp32s3-wifi-mac", ESP32S3_WIFI_MAC_REGS_SIZE);
    sysbus_init_mmio(sbd, &s->mac_iomem);
    sysbus_init_irq(sbd, &s->irq);

    esp_wifi_net_init(&s->net, dev, &s->conf, &esp32s3_wifi_net_ops, s);
    s->net_initialized = true;
}

static void esp32s3_wifi_unrealize(DeviceState *dev)
{
    Esp32s3WifiState *s = ESP32S3_WIFI(dev);

    if (s->net_initialized) {
        esp_wifi_net_cleanup(&s->net);
        s->net_initialized = false;
    }
}

static Property esp32s3_wifi_properties[] = {
    DEFINE_NIC_PROPERTIES(Esp32s3WifiState, conf),
    DEFINE_PROP_END_OF_LIST(),
};

static void esp32s3_wifi_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = esp32s3_wifi_realize;
    dc->unrealize = esp32s3_wifi_unrealize;
    device_class_set_legacy_reset(dc, esp32s3_wifi_reset);
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
    dc->desc = "ESP32-S3 Wi-Fi MAC";
    device_class_set_props(dc, esp32s3_wifi_properties);
}

static const TypeInfo esp32s3_wifi_info = {
    .name = TYPE_ESP32S3_WIFI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp32s3WifiState),
    .class_init = esp32s3_wifi_class_init,
};

static void esp32s3_wifi_register_types(void)
{
    type_register_static(&esp32s3_wifi_info);
}

type_init(esp32s3_wifi_register_types)
