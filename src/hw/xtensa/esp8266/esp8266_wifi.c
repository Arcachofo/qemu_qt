/*
 * ESP8266 Wi-Fi subsystem: the WDEV register aperture (MAC timer,
 * interrupt status and TX queue registers), the RF and PHY register
 * windows, and the optional esp8266_wifi NIC.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/guest-random.h"
#include "qemu/timer.h"
#include "system/simuliface.h"
#include "hw/hw.h"
#include "hw/irq.h"
#include "hw/sysbus.h"
#include "hw/qdev-properties.h"
#include "net/net.h"
#include "qemu/bswap.h"
#include "exec/address-spaces.h"
#include "target/xtensa/cpu.h"
#include "core-lx106/core-isa.h"
#include "hw/xtensa/esp_common/esp_wifi_net.h"
#include "hw/xtensa/esp8266/esp8266_wifi.h"
#include "hw/xtensa/esp8266/esp8266.h"

/* The WDEV/MAC interrupt line depends on the SDK build:
 *  - NONOS SDK: wDev_ProcessFiq is attached to ETS interrupt 0 during wDev init
 *    (ets_isr_attach(0, wDev_ProcessFiq, 0), call site 0x402361dd): extint 0.
 *  - ESP-AT v2.2.2.0: wDev_ProcessFiq is called from the NMI path
 *    (nmi_reentried, 0x40100d8e -> 0x40100dc1): extint 12 (core int 14, NMI).
 * The firmware is identified by the lmacTxFrame prologue of ESP-AT. */
#define ESP_AT_LMAC_TX_FN 0x401033a8
static const uint8_t esp_at_lmac_tx_prologue[8] = {
    0x12, 0xc1, 0xd0, 0xe2, 0x61, 0x08, 0x30, 0xe0 };

/* Must not be called from the interrupt raise path: during ROM boot the
 * image is not mapped yet and the read is rejected (and aborts the boot under
 * -d guest_errors). Called from the first guest WDEV write instead. */
static int esp8266_wdev_irq_index_detect(void)
{
    uint8_t code[sizeof(esp_at_lmac_tx_prologue)];

    if (address_space_read(&address_space_memory, ESP_AT_LMAC_TX_FN,
                           MEMTXATTRS_UNSPECIFIED, code,
                           sizeof(code)) == MEMTX_OK &&
        !memcmp(code, esp_at_lmac_tx_prologue, sizeof(code))) {
        return 12;
    }
    return 0;
}

#define WDEV_IRQ(ms) xtensa_get_extints(&(ms)->cpu->env)[(ms)->wdev.irq_index]

/* The ESP8266 Wi-Fi MAC/PHY control block is exposed through the WDEV
 * aperture.  Keep its register state separate from DPORT and the AHB SLC
 * (SDIO) block; the SLC is not the Wi-Fi MAC. */
#define ESP8266_WDEV_RAND 0x0e44
#define ESP8266_WDEV_MAC_TIME_LO 0x1048
#define ESP8266_WDEV_MAC_TIME_HI 0x104c
#define ESP8266_WDEV_MAC_TIMER1_CTRL 0x10c8
#define ESP8266_WDEV_MAC_TIMER1_CMP_LO 0x10cc
#define ESP8266_WDEV_MAC_TIMER1_CMP_HI 0x10d0
#define ESP8266_WDEV_NOW 0x0c00
#define ESP8266_WDEV_INT_STATUS 0x0c20
#define ESP8266_WDEV_INT_CLEAR 0x0c24
#define ESP8266_WDEV_MAC_TIMER1_INT BIT(26)

/* All time reads use getQemu_ns() (SimulIDE virtual time) and all timers use
 * QEMU_CLOCK_VIRTUAL, so guest time is consistent and follows simulated
 * execution. */
static uint64_t esp8266_wdev_mac_ticks(Esp8266MachineState *ms)
{
    uint64_t now = getQemu_ns();

    return (now - ms->wdev.mac_epoch_ns) / 1000;
}

static void esp8266_cpu_irq_log(Esp8266MachineState *ms, const char *tag)
{
    CPUXtensaState *env;

    if (!qemu_loglevel_mask(LOG_ESP_IRQ)) {
        return;
    }
    env = &ms->cpu->env;
    qemu_log_mask(LOG_ESP_IRQ, "esp8266-irq: %s PS=0x%08x INTENABLE=0x%08x "
                  "INTSET=0x%08x EXCM=%d INTLEVEL=%u\n", tag,
                  env->sregs[PS], env->sregs[INTENABLE], env->sregs[INTSET],
                  !!(env->sregs[PS] & PS_EXCM),
                  env->sregs[PS] & PS_INTLEVEL);
}

static void esp8266_wdev_mac_timer_cb(void *opaque)
{
    Esp8266WdevState *s = ESP8266_WDEV(opaque);
    Esp8266MachineState *ms = s->ms;

    ms->wdev.reg[ESP8266_WDEV_MAC_TIMER1_CTRL / 4] &= ~BIT(31);
    ms->wdev.reg[ESP8266_WDEV_INT_STATUS / 4] |=
        ESP8266_WDEV_MAC_TIMER1_INT;
    qemu_log_mask(LOG_ESP_IRQ, "esp8266-wdev: MAC timer1 fired status=0x%08x "
                  "irq_active=%d\n",
                  ms->wdev.reg[ESP8266_WDEV_INT_STATUS / 4],
                  ms->wdev.mac_irq_active);
    esp8266_cpu_irq_log(ms, "timer1");
    if (!ms->wdev.mac_irq_active) {
        ms->wdev.mac_irq_active = true;
        qemu_irq_raise(WDEV_IRQ(ms));
    }
}

static void esp8266_wdev_mac_timer_schedule(Esp8266MachineState *ms)
{
    uint64_t target =
        ((uint64_t)ms->wdev.reg[ESP8266_WDEV_MAC_TIMER1_CMP_HI / 4] << 32) |
        ms->wdev.reg[ESP8266_WDEV_MAC_TIMER1_CMP_LO / 4];
    uint64_t now = esp8266_wdev_mac_ticks(ms);
    uint64_t delay = target > now ? target - now : 1;
    uint64_t deadline = getQemu_ns() + delay * 1000;

    timer_mod(&ms->wdev.mac_timer, deadline);
}

static uint64_t esp8266_wdev_read(void *opaque, hwaddr addr, unsigned size)
{
    Esp8266WdevState *s = ESP8266_WDEV(opaque);
    Esp8266MachineState *ms = s->ms;
    uint32_t value;

    if ((size != 1 && size != 2 && size != 4) ||
        addr + size > ESP8266_WDEV_SIZE || addr / 4 >= ARRAY_SIZE(ms->wdev.reg)) {
        return 0;
    }
    hwaddr reg_addr = addr & ~3;

    /* WDEV's random register is used by the radio stack as entropy. */
    if (reg_addr == ESP8266_WDEV_RAND) {
        qemu_guest_getrandom_nofail(&value, sizeof(value));
    } else if (reg_addr == ESP8266_WDEV_NOW) {
        /* WDEV_NOW is the free-running microsecond counter used by the SDK
         * for system_get_time(). Keep it on QEMU's virtual clock so guest
         * time follows simulated CPU execution. */
        value = (uint32_t)(getQemu_ns() / 1000);
    } else if (reg_addr == ESP8266_WDEV_MAC_TIME_LO) {
        value = esp8266_wdev_mac_ticks(ms);
    } else if (reg_addr == ESP8266_WDEV_MAC_TIME_HI) {
        value = esp8266_wdev_mac_ticks(ms) >> 32;
    } else {
        value = ms->wdev.reg[reg_addr / 4];
    }

    uint32_t count = ++ms->wdev.access_count[reg_addr / 4];
    if (count <= 4 || (count & (count - 1)) == 0) {
        qemu_log_mask(LOG_ESP_MMIO,
                      "esp8266-wdev: read addr=0x%04" HWADDR_PRIx
                      " size=%u value=0x%08x count=%u\n",
                      addr, size, value, count);
    }
    unsigned shift = (addr & 3) * 8;
    uint32_t mask = size == 4 ? UINT32_MAX : (1u << (size * 8)) - 1;
    return (value >> shift) & mask;
}

/*
 * ESP8266 Wi-Fi MAC device (esp8266_wifi).
 *
 * The 802.11 AP/STA logic is shared with ESP32/C3/S3 (esp_wifi_net.c). The
 * chip side follows the NONOS SDK's wDev_ProcessFiq (libpp wdev.o), which
 * is attached to interrupt index 0 (IRQ 0, the WDEV MAC line):
 *  - WDEV mailbox 0x08 (0x3ff20008): guest-seeded RX DMA position. The SDK
 *    builds a 72-block lldesc chain (wDev_Rxbuf_Init -> ROM lldesc_build_chain)
 *    linked via the per-node next pointer at offset 8, arms every node with
 *    owner=1, and points mailbox 0x08 at the first block. The MAC walks that
 *    chain internally; the register is (re)written only when the free list is
 *    recycled (wDev_FetchRxLink count==0 path, wDev_AppendRxBlocks).
 *  - A frame is written into the owner=1 node at the MAC's current position;
 *    the node then gets eof=1, owner=0 (length = hdr+frame), and mailbox 0x14
 *    (0x3ff20014, wDev_ProcessFiq's completion head) is set to the filled node.
 *  - wDev_ProcessFiq requires [node+8] != 0 at ISR entry (panic 0x46a/0x48b):
 *    the delivered node must still have its chain successor. wDev_FetchRxLink
 *    zeros [node+8] while unlinking a consumed node, so the MAC must capture
 *    the successor before raising the interrupt.
 *  - RX status = BIT(8) of 0x3ff20c20 (the a13 == 0x100 event in
 *    wDev_ProcessFiq).
 *  - TX queue registers: WDEV 0x0da8..0x0db8 (Tx_Copy2Queue/lmacTxFrame).
 * RX layout and status bit are inferred from the SDK disassembly and have
 * not been verified against hardware behaviour.
 */
#define ESP8266_WIFI_RX_HEAD_REG    0x08   /* guest: next RX desc pointer */
#define ESP8266_WIFI_RX_DONE_REG    0x14   /* hw:    last completed RX desc */
#define ESP8266_WIFI_RX_STATUS      BIT(8)
#define ESP8266_WIFI_TX_START_STATUS BIT(18)
#define ESP8266_WIFI_TX_STATUS      BIT(19)
#define ESP8266_WIFI_RX_HDR_SIZE    12
/* Upper bound on RX descriptors used by one frame (DMA chain length). */
#define ESP8266_WIFI_RX_CHAIN_MAX   8
#define ESP8266_AT_SCAN_COUNT       0x3ffeb458
#define ESP8266_AT_WIFI_STATE       0x3ffeae0c
#define ESP8266_AT_SCAN_LIST_OFF    224
#define ESP8266_AT_BSS_NEXT_OFF     0
#define ESP8266_AT_BSS_BSSID_OFF    4
#define ESP8266_AT_BSS_SSID_OFF     10
#define ESP8266_AT_BSS_SSID_LEN_OFF 42
#define ESP8266_AT_BSS_CHANNEL_OFF  43
#define ESP8266_AT_BSS_RSSI_OFF     44
#define ESP8266_AT_SCAN_LOG_MAX     16
#define ESP8266_LMAC_FLAG_OFF       17
#define ESP8266_WIFI_TX_DELAY_NS    10000000
#define ESP8266_WIFI_TX_START_GAP_NS 1000000
/* Per-AC TX queue registers: qbase(ac) = 0x3ff20a00 - 24*ac;
 * desc code at qbase+0x3c0 (bits 12-21), control/kick at qbase+0x3c4
 * (bits 30-31 kick). Observed AC0 kick: 0x0dc0=0, 0x0dc4|=0xc0000000. */
#define ESP8266_WDEV_TXQ_CTRL_LO    0x0d7c  /* AC3 control */
#define ESP8266_WDEV_TXQ_CTRL_HI    0x0dc4  /* AC0 control */


static uint32_t esp8266_wifi_ld32(hwaddr addr)
{
    uint32_t v = 0;

    address_space_read(&address_space_memory, addr, MEMTXATTRS_UNSPECIFIED,
                       &v, sizeof(v));
    return le32_to_cpu(v);
}

static bool esp8266_wifi_scan_read(hwaddr addr, void *buf, size_t size)
{
    return address_space_read(&address_space_memory, addr,
                              MEMTXATTRS_UNSPECIFIED, buf, size) == MEMTX_OK;
}

/* ESP-AT v2.2.2.0 net80211 scan-result layout, verified from esp-at.map and
 * esp-at.elf. The table is a linked list of BSS nodes; scannum is the API's
 * result count. Keep this diagnostic disabled for other firmware layouts. */
static void esp8266_wifi_log_scan_table(Esp8266WifiState *s,
                                        const char *reason)
{
    uint16_t count_le, count;
    uint32_t head;
    uint32_t seen[ESP8266_AT_SCAN_LOG_MAX];
    unsigned nseen = 0;

    if (!s->esp_at_scan_layout || !qemu_loglevel_mask(LOG_ESP_SCAN)) {
        return;
    }
    if (!esp8266_wifi_scan_read(ESP8266_AT_SCAN_COUNT, &count_le,
                                sizeof(count_le))) {
        return;
    }
    count = le16_to_cpu(count_le);
    head = esp8266_wifi_ld32(ESP8266_AT_WIFI_STATE +
                             ESP8266_AT_SCAN_LIST_OFF);
    qemu_log_mask(LOG_ESP_SCAN,
                  "esp8266-wifi: t=%lld scan-table reason=%s count=%u head=0x%08x\n",
                  (long long)qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
                  reason, count, head);

    while (head && nseen < ESP8266_AT_SCAN_LOG_MAX) {
        uint8_t bssid[6], ssid_len, channel, rssi_raw;
        char ssid[33];
        bool repeated = false;

        if (head < 0x3ffe8000 || head >= 0x40000000) {
            qemu_log_mask(LOG_ESP_SCAN,
                          "esp8266-wifi: scan-table invalid-node=0x%08x\n",
                          head);
            break;
        }
        for (unsigned i = 0; i < nseen; i++) {
            if (seen[i] == head) {
                repeated = true;
                break;
            }
        }
        if (repeated) {
            qemu_log_mask(LOG_ESP_SCAN,
                          "esp8266-wifi: scan-table cycle node=0x%08x\n",
                          head);
            break;
        }
        seen[nseen++] = head;
        if (!esp8266_wifi_scan_read(head + ESP8266_AT_BSS_BSSID_OFF,
                                    bssid, sizeof(bssid)) ||
            !esp8266_wifi_scan_read(head + ESP8266_AT_BSS_SSID_LEN_OFF,
                                    &ssid_len, sizeof(ssid_len)) ||
            !esp8266_wifi_scan_read(head + ESP8266_AT_BSS_CHANNEL_OFF,
                                    &channel, sizeof(channel)) ||
            !esp8266_wifi_scan_read(head + ESP8266_AT_BSS_RSSI_OFF,
                                    &rssi_raw, sizeof(rssi_raw)) ||
            !esp8266_wifi_scan_read(head + ESP8266_AT_BSS_SSID_OFF, ssid,
                                    MIN((size_t)ssid_len, sizeof(ssid) - 1))) {
            qemu_log_mask(LOG_ESP_SCAN,
                          "esp8266-wifi: scan-table unreadable node=0x%08x\n",
                          head);
            break;
        }
        ssid[MIN((size_t)ssid_len, sizeof(ssid) - 1)] = '\0';
        for (size_t i = 0; ssid[i]; i++) {
            if (!g_ascii_isprint(ssid[i])) {
                ssid[i] = '.';
            }
        }
        qemu_log_mask(LOG_ESP_SCAN,
                      "esp8266-wifi: scan-table[%u] node=0x%08x "
                      "bssid=%02x:%02x:%02x:%02x:%02x:%02x channel=%u "
                      "rssi=%d ssid=\"%s\"\n",
                      nseen - 1, head, bssid[0], bssid[1], bssid[2],
                      bssid[3], bssid[4], bssid[5], channel,
                      (int8_t)rssi_raw, ssid);
        head = esp8266_wifi_ld32(head + ESP8266_AT_BSS_NEXT_OFF);
    }
    if (head) {
        qemu_log_mask(LOG_ESP_SCAN,
                      "esp8266-wifi: scan-table truncated after %u nodes\n",
                      nseen);
    }
}

static void esp8266_wifi_st32(hwaddr addr, uint32_t v)
{
    v = cpu_to_le32(v);
    address_space_write(&address_space_memory, addr, MEMTXATTRS_UNSPECIFIED,
                        &v, sizeof(v));
}

static void esp8266_wifi_raise_status(Esp8266MachineState *ms, uint32_t bits)
{
    ms->wdev.reg[ESP8266_WDEV_INT_STATUS / 4] |= bits;
    qemu_log_mask(LOG_ESP_IRQ, "esp8266-wdev: raise status bits=0x%08x "
                  "status=0x%08x irq_active=%d\n", bits,
                  ms->wdev.reg[ESP8266_WDEV_INT_STATUS / 4],
                  ms->wdev.mac_irq_active);
    esp8266_cpu_irq_log(ms, "raise");
    if (!ms->wdev.mac_irq_active) {
        ms->wdev.mac_irq_active = true;
        qemu_irq_raise(WDEV_IRQ(ms));
    }
}

static bool esp8266_wifi_receive_frame(void *opaque, mac80211_frame *frame,
                                       int length, int signal_strength)
{
    Esp8266WifiState *s = ESP8266_WIFI(opaque);
    Esp8266MachineState *ms = s->ms;
    uint32_t start, node;
    uint32_t total, have;
    uint32_t rx_ctrl[ESP8266_WIFI_RX_HDR_SIZE / 4];
    struct {
        uint32_t node, w0, buf, cap, next;
    } chain[ESP8266_WIFI_RX_CHAIN_MAX];
    unsigned nchain = 0;
    bool ok = true;

    /* Resume at the MAC's own DMA position; only re-seed from the
     * guest-programmed mailbox 0x08 after a dead end (recycled free list). */
    start = s->rx_pos ? s->rx_pos :
            ms->wdev.reg[ESP8266_WIFI_RX_HEAD_REG / 4];
    node = start;
    if (!(esp8266_wifi_ld32(node) & BIT(31))) {
        /* DMA stops at the first software-owned node. If that is our own
         * position the free list may have been recycled: try the guest
         * mailbox head before giving up. */
        node = ms->wdev.reg[ESP8266_WIFI_RX_HEAD_REG / 4];
        if (node == start || !(esp8266_wifi_ld32(node) & BIT(31))) {
            s->rx_pos = 0;
            qemu_log_mask(LOG_GUEST_ERROR, "esp8266-wifi: RX drop, no free node "
                          "(type=%u subtype=%u len=%d) pos=0x%08x head=0x%08x\n",
                          frame->frame_control.type,
                          frame->frame_control.sub_type, length, start,
                          ms->wdev.reg[ESP8266_WIFI_RX_HEAD_REG / 4]);
            return false;
        }
    }

    /* Gather the descriptor chain before writing anything, so a frame that
     * does not fit leaves every node untouched. Each node's successor is
     * captured here because the ISR unlinks completed nodes
     * (wDev_FetchRxLink zeros [node+8]). */
    total = ESP8266_WIFI_RX_HDR_SIZE + length;
    have = 0;
    {
        uint32_t cur = node;

        while (true) {
            if (nchain == ESP8266_WIFI_RX_CHAIN_MAX) {
                ok = false;
                break;
            }
            chain[nchain].node = cur;
            chain[nchain].w0 = esp8266_wifi_ld32(cur);
            chain[nchain].buf = esp8266_wifi_ld32(cur + 4);
            chain[nchain].next = esp8266_wifi_ld32(cur + 8);
            chain[nchain].cap = chain[nchain].w0 & 0xfff;
            if (!chain[nchain].buf || !chain[nchain].cap) {
                ok = false;
                break;
            }
            have += chain[nchain].cap;
            nchain++;
            if (have >= total) {
                break;
            }
            /* Continuation nodes must also be owned by the MAC. */
            cur = chain[nchain - 1].next;
            if (!cur || !(esp8266_wifi_ld32(cur) & BIT(31))) {
                ok = false;
                break;
            }
        }
    }
    if (!ok) {
        /* The SDK can replace/recycle its RX descriptor chain after the
         * current link reaches a short sentinel descriptor. Re-sync from
         * mailbox 0x08 on the next packet instead of pinning rx_pos there. */
        s->rx_pos = 0;
        qemu_log_mask(LOG_GUEST_ERROR, "esp8266-wifi: RX drop, node=0x%08x "
                      "buf=0x%08x capacity=%u needed=%u nodes=%u "
                      "(type=%u subtype=%u len=%d)\n",
                      node, chain[0].buf, have, total, nchain,
                      frame->frame_control.type,
                      frame->frame_control.sub_type, length);
        return false;
    }

    /* ESP8266 NONOS RxControl is 12 bytes; the 802.11 frame starts directly
     * after it. The SDK reads frame control at RX-buffer offset 12. */
    uint32_t match = 0;
    bool broadcast_bssid = !memcmp(frame->bssid_address, BROADCAST, 6);
    bool station_da = !memcmp(frame->destination_address, s->net.macaddr, 6);
    bool ap_bssid = !memcmp(frame->bssid_address, s->net.ap_macaddr, 6) ||
                    !memcmp(frame->bssid_address,
                            s->net.associated_ap_macaddr, 6);
    bool softap_da = !memcmp(frame->destination_address,
                             s->net.softap_macaddr, 6);
    bool softap_bssid = !memcmp(frame->bssid_address,
                                s->net.softap_macaddr, 6);

    /* SDK filter bank 0 belongs to the STA interface and bank 1 to the
     * SoftAP interface. Marking both banks for one frame makes libpp route
     * STA traffic through the SoftAP path (bit 31). */
    if (s->net.mode == Esp32_Mode_Station) {
        if (station_da || (frame->destination_address[0] & 1)) {
            match |= BIT(28); /* damatch0 */
        }
        if (broadcast_bssid || ap_bssid) {
            match |= BIT(30); /* bssidmatch0 */
        }
    } else {
        if (softap_da || (frame->destination_address[0] & 1)) {
            match |= BIT(29); /* damatch1 */
        }
        if (broadcast_bssid || softap_bssid) {
            match |= BIT(31); /* bssidmatch1 */
        }
    }

    /* Synthetic management frames use the 1 Mbps legacy rate. RxControl
     * sig_mode=0 denotes a legacy frame; one denotes 802.11n/HT. */
    /* The SDK adds 3 to this byte (0x402c0ffb) and then subtracts 96 when it
     * builds the scan RSSI (scan_parse_beacon). Encode dBm + 93 so the
     * reported RSSI equals signal_strength. */
    rx_ctrl[0] = (uint8_t)(signal_strength + 93) |
                 ((frame->destination_address[0] & 1) << 12) |
                 ((length & 0xfff) << 16) | match;
    rx_ctrl[1] = 0;
    rx_ctrl[2] = (uint32_t)(s->net.channel & 0xf) << 16;
    if (frame->frame_control.type == IEEE80211_TYPE_MGT &&
        frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_PROBE_RESP) {
        const uint8_t *wire = (const uint8_t *)frame;

        qemu_log_mask(LOG_ESP_WIFI, "esp8266-wifi: probe-response RX ctrl="
                      "%08x:%08x:%08x DA=%02x:%02x:%02x:%02x:%02x:%02x "
                      "BSSID=%02x:%02x:%02x:%02x:%02x:%02x\n",
                      rx_ctrl[0], rx_ctrl[1], rx_ctrl[2],
                      frame->destination_address[0],
                      frame->destination_address[1],
                      frame->destination_address[2],
                      frame->destination_address[3],
                      frame->destination_address[4],
                      frame->destination_address[5],
                      frame->bssid_address[0], frame->bssid_address[1],
                      frame->bssid_address[2], frame->bssid_address[3],
                      frame->bssid_address[4], frame->bssid_address[5]);
        qemu_log_mask(LOG_ESP_WIFI,
                      "esp8266-wifi: probe-response raw="
                      "%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x"
                      "%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x"
                      "%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x"
                      "%02x%02x%02x%02x%02x%02x%02x%02x\n",
                      wire[0], wire[1], wire[2], wire[3], wire[4], wire[5],
                      wire[6], wire[7], wire[8], wire[9], wire[10], wire[11],
                      wire[12], wire[13], wire[14], wire[15], wire[16],
                      wire[17], wire[18], wire[19], wire[20], wire[21],
                      wire[22], wire[23], wire[24], wire[25], wire[26],
                      wire[27], wire[28], wire[29], wire[30], wire[31],
                      wire[32], wire[33], wire[34], wire[35], wire[36],
                      wire[37], wire[38], wire[39], wire[40], wire[41],
                      wire[42], wire[43]);
    }
    if (frame->frame_control.type == IEEE80211_TYPE_MGT &&
        (frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_PROBE_RESP ||
         frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_BEACON)) {
        esp8266_wifi_log_scan_table(
            s, frame->frame_control.sub_type ==
               IEEE80211_TYPE_MGT_SUBTYPE_PROBE_RESP ?
               "before-probe-response" : "before-beacon");
    }
    /* Stream the RxControl header followed by the 802.11 frame across the
     * chain. Only the first node carries the header; each node is filled to
     * its size, and the last node holds the remainder. */
    {
        uint32_t sent = 0;

        for (unsigned i = 0; i < nchain; i++) {
            uint32_t n = chain[i].cap < total - sent ?
                         chain[i].cap : total - sent;
            uint32_t done = 0;

            if (sent < ESP8266_WIFI_RX_HDR_SIZE) {
                uint32_t h = ESP8266_WIFI_RX_HDR_SIZE - sent;

                if (h > n) {
                    h = n;
                }
                address_space_write(&address_space_memory, chain[i].buf,
                                    MEMTXATTRS_UNSPECIFIED,
                                    (const uint8_t *)rx_ctrl + sent, h);
                done = h;
            }
            if (done < n) {
                address_space_write(&address_space_memory,
                                    chain[i].buf + done,
                                    MEMTXATTRS_UNSPECIFIED,
                                    (const uint8_t *)frame +
                                    (sent + done - ESP8266_WIFI_RX_HDR_SIZE),
                                    n - done);
            }

            /* Hand the node back to software: offset=0, length=bytes in
             * this node, eof only on the last node, owner=0; size bits are
             * preserved. */
            uint32_t w0 = (chain[i].w0 & 0xfff) | ((n & 0xfff) << 12);
            if (i + 1 == nchain) {
                w0 |= BIT(30);
            }
            esp8266_wifi_st32(chain[i].node, w0);
            sent += n;
        }
    }
    /* Advance the DMA position past the chain (matches wDev_FetchRxLink's
     * [head+8] for the final node). */
    s->rx_pos = chain[nchain - 1].next;
    /* Flag arrival to wDev_ProcessFiq's completion-queue head. The completed
     * node is the eof node (last of the chain). */
    ms->wdev.reg[ESP8266_WIFI_RX_DONE_REG / 4] = chain[nchain - 1].node;

    qemu_log_mask(LOG_ESP_WIFI, "esp8266-wifi: t=%lld RX node=0x%08x buf=0x%08x "
                  "nodes=%u type=%u subtype=%u len=%d rssi=%d channel=%d "
                  "next=0x%08x\n",
                  (long long)qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
                  node, chain[0].buf, nchain, frame->frame_control.type,
                  frame->frame_control.sub_type, length, signal_strength,
                  s->net.channel, s->rx_pos);
    esp8266_wifi_raise_status(ms, ESP8266_WIFI_RX_STATUS);
    return true;
}

static void esp8266_wifi_start_next_tx(Esp8266WifiState *s);
static void esp8266_wifi_start_queued_frame(Esp8266WifiState *s,
                                            uint32_t entry, unsigned ac,
                                            uint32_t expected_len);

static void esp8266_wifi_tx_done_timer(void *opaque)
{
    Esp8266WifiState *s = ESP8266_WIFI(opaque);
    uint8_t queue_state = 0;
    uint8_t done = 2;
    uint32_t active_tx = 0;

    /* A hardware-success completion changes the LMAC queue entry state to 2.
     * For TX status bit 19, wDev_ProcessFiq reads the active AC index from
     * WDEV offset 0x14 before dispatching status 0 to lmacProcessTxSuccess. */
    if (s->tx_entry && s->lmac_table >= 0x30) {
        /* Preconditions checked by lmacIsActive/lmacProcessTxSuccess. */
        uint8_t active_ac = 0xff;
        uint32_t esf_ptr = 0, desc_ptr = 0, desc_word = 0;

        address_space_read(&address_space_memory, s->lmac_table - 0x30,
                           MEMTXATTRS_UNSPECIFIED, &active_ac, 1);
        esf_ptr = esp8266_wifi_ld32(s->lmac_table - 0x30 + 40);
        if (esf_ptr) {
            desc_ptr = esp8266_wifi_ld32(esf_ptr + 36);
            if (desc_ptr) {
                desc_word = esp8266_wifi_ld32(desc_ptr);
            }
        }
        qemu_log_mask(LOG_ESP_WIFI, "esp8266-wifi: TX-success precond "
                      "active_ac=%u p40=0x%08x p36=0x%08x desc=0x%08x\n",
                      active_ac, esf_ptr, desc_ptr, desc_word);
    }
    if (s->tx_entry) {
        address_space_read(&address_space_memory,
                           s->tx_entry + ESP8266_LMAC_FLAG_OFF,
                           MEMTXATTRS_UNSPECIFIED, &queue_state,
                           sizeof(queue_state));
        if (s->lmac_table >= 0x30) {
            active_tx = esp8266_wifi_ld32(s->lmac_table - 0x30 + 40);
        }
        address_space_write(&address_space_memory,
                            s->tx_entry + ESP8266_LMAC_FLAG_OFF,
                            MEMTXATTRS_UNSPECIFIED, &done, sizeof(done));
        qemu_log_mask(LOG_ESP_WIFI,
                      "esp8266-wifi: TX complete entry=0x%08x state=%u->2 active=0x%08x status=0x%08x\n",
                      s->tx_entry, queue_state, active_tx,
                      (uint32_t)ESP8266_WIFI_TX_STATUS);
        s->tx_entry = 0;
    }
    /* Do not write the AC index into RX_DONE (0x14): that register holds the
     * last completed RX node, and the SDK copies it into a global pointer that
     * must stay non-NULL (see the dev 1162 assert). */
    esp8266_wifi_raise_status(s->ms, ESP8266_WIFI_TX_STATUS);
    if (!s->tx_entry && s->tx_pending_count) {
        esp8266_wifi_start_next_tx(s);
    }
}

static void esp8266_wifi_tx_start_timer(void *opaque)
{
    Esp8266WifiState *s = ESP8266_WIFI(opaque);

    esp8266_wifi_start_next_tx(s);
}

static void esp8266_wifi_tx_complete(void *opaque)
{
    Esp8266WifiState *s = ESP8266_WIFI(opaque);

    if (s->tx_entry) {
        timer_mod(s->tx_complete_timer,
                  getQemu_ns() + ESP8266_WIFI_TX_DELAY_NS);
    }
}

static void esp8266_wifi_set_ack_status(void *opaque, bool ack)
{
}

static const EspWifiNetOps esp8266_wifi_net_ops = {
    .receive_frame = esp8266_wifi_receive_frame,
    .tx_complete = esp8266_wifi_tx_complete,
    .set_ack_status = esp8266_wifi_set_ack_status,
};

/* Called for every write to the per-AC TX queue registers
 * (qbase(ac)+0x3c0..0x3d4, ac=0..3 -> 0x0d78..0x0dd4). A kick is a write
 * to the control register (qbase+0x3c4) with bits 30-31 set. */
/* SDK lmac TX queue table: lmacTxFrame() stores the esf buffer pointer at
 * table[q]+0, the hardware AC at +4 and a "queued" flag at +17. The table
 * base is loaded from a literal pool entry used by lmacTxFrame(), located by
 * matching its prologue in IRAM (libpp lmac.o, NONOS SDK 2.2.x). */
#define ESP8266_LMAC_ENTRY_SIZE   36
#define ESP8266_LMAC_MAX_QUEUES   32
#define ESP8266_LMAC_AC_OFF       4
/* TX queue descriptor word: bits 0-11 hold the frame length, bits 12-15
 * carry descriptor flags/metadata (e.g. 0xb000 on authentication frames). */
#define ESP8266_TX_DESC_LEN_MASK  0x00000fff

/* Fixed-address fingerprints for known SDK builds. Each entry locates
 * lmacTxFrame by its link address, checks the first bytes of its prologue,
 * and reads the LMAC table pointer from the literal the function loads it
 * from (l32r a12). Used before the byte-signature search below.
 *
 * ESP-AT v2.2.2.0 (resources/ESP-WROOM-02-AT-V2.2.2.0, esp-at.elf):
 *   lmacTxFrame = 0x401033a8, literal = 0x40102f68 -> table 0x3ffebd28. */
typedef struct Esp8266LmacFingerprint {
    const char *name;
    uint32_t fn_addr;
    uint32_t literal_addr;
    uint8_t prologue[8];
    uint32_t esf_data_off;  /* ESF: frame buffer pointer */
    uint32_t esf_len_off;   /* ESF: u16 hdr_len, u16 body_len */
} Esp8266LmacFingerprint;

static const Esp8266LmacFingerprint esp8266_lmac_fixed[] = {
    /* ESF layout observed in the live ESF of this build: +0x0c holds the
     * frame pointer, +0x18 holds hdr=0x18, body=0x28 (64 bytes total). */
    { "ESP-AT v2.2.2.0", 0x401033a8, 0x40102f68,
      { 0x12, 0xc1, 0xd0, 0xe2, 0x61, 0x08, 0x30, 0xe0 },
      0x0c, 0x18 },
};

static bool esp8266_lmac_find_fixed(Esp8266WifiState *s)
{
    size_t i;

    for (i = 0; i < ARRAY_SIZE(esp8266_lmac_fixed); i++) {
        const Esp8266LmacFingerprint *fp = &esp8266_lmac_fixed[i];
        uint8_t code[sizeof(fp->prologue)];
        uint32_t table;

        if (address_space_read(&address_space_memory, fp->fn_addr,
                               MEMTXATTRS_UNSPECIFIED, code,
                               sizeof(code)) != MEMTX_OK ||
            memcmp(code, fp->prologue, sizeof(code))) {
            continue;
        }
        table = esp8266_wifi_ld32(fp->literal_addr);
        /* The LMAC table is a static object in SDK .bss (SRAM). */
        if (table < 0x3ffe8000 || table >= 0x40000000) {
            continue;
        }
        s->lmac_table = table;
        s->esf_data_off = fp->esf_data_off;
        s->esf_len_off = fp->esf_len_off;
        s->esp_at_scan_layout = true;
        qemu_log_mask(LOG_ESP_WIFI, "esp8266-wifi: lmac TX table at 0x%08x "
                      "(fixed fingerprint: %s)\n", table, fp->name);
        return true;
    }
    return false;
}

static bool esp8266_lmac_find_table(Esp8266WifiState *s)
{
    static const uint8_t sig[7] = { 0x12, 0xc1, 0xf0, 0xc9, 0x11, 0x09, 0x01 };
    static const uint8_t tail[9] = { 0x30, 0xc3, 0xb0, 0x00, 0xcc, 0xa0,
                                     0x02, 0x0c, 0x11 };
    const uint32_t base = 0x40100000, size = 0x20000;
    g_autofree uint8_t *buf = NULL;
    uint32_t off, hits = 0, table = 0;

    if (esp8266_lmac_find_fixed(s)) {
        return true;
    }

    buf = g_malloc(size);
    if (address_space_read(&address_space_memory, base,
                           MEMTXATTRS_UNSPECIFIED, buf, size) != MEMTX_OK) {
        return false;
    }
    for (off = 0; off + 19 <= size; off++) {
        int16_t imm;
        uint32_t lit, value;

        if (memcmp(buf + off, sig, sizeof(sig)) ||
            memcmp(buf + off + 10, tail, sizeof(tail)) ||
            (buf[off + 7] & 0x0f) != 1) {
            continue;
        }
        /* l32r a0, lit: lit = align4(pc+3) + sext(imm16) * 4 */
        imm = (int16_t)(buf[off + 8] | (buf[off + 9] << 8));
        lit = ((base + off + 7 + 3) & ~3u) + (int32_t)imm * 4;
        if (address_space_read(&address_space_memory, lit,
                               MEMTXATTRS_UNSPECIFIED, &value,
                               sizeof(value)) != MEMTX_OK) {
            continue;
        }
        table = le32_to_cpu(value);
        hits++;
    }
    if (hits != 1) {
        qemu_log_mask(LOG_ESP_WIFI, "esp8266-wifi: lmacTxFrame signature hits=%u\n",
                      hits);
        return false;
    }
    s->lmac_table = table;
    s->esf_data_off = 0x10;   /* NONOS 2.2.x layout */
    s->esf_len_off = 0x14;
    qemu_log_mask(LOG_ESP_WIFI, "esp8266-wifi: lmac TX table at 0x%08x\n", table);
    return true;
}

static void esp8266_wifi_start_queued_frame(Esp8266WifiState *s,
                                            uint32_t entry, unsigned ac,
                                            uint32_t expected_len)
{
    uint32_t esf, frame_addr, len;
    uint8_t lmac_state, active_state = 0;
    mac80211_frame *frame;
    uint16_t hdr_len, body_len;

    esf = esp8266_wifi_ld32(entry);
    frame_addr = esp8266_wifi_ld32(esf + s->esf_data_off);
    address_space_read(&address_space_memory, esf + s->esf_len_off,
                       MEMTXATTRS_UNSPECIFIED, &hdr_len, 2);
    address_space_read(&address_space_memory, esf + s->esf_len_off + 2,
                       MEMTXATTRS_UNSPECIFIED, &body_len, 2);
    hdr_len = le16_to_cpu(hdr_len);
    body_len = le16_to_cpu(body_len);
    len = (uint32_t)hdr_len + body_len;

    if (esf < 0x3ffe8000 || esf >= 0x40000000 ||
        frame_addr < 0x3ffe8000 || frame_addr >= 0x40000000 ||
        len != expected_len || len < IEEE80211_HEADER_SIZE ||
        len > IEEE80211_HEADER_SIZE + 2316) {
        qemu_log_mask(LOG_GUEST_ERROR, "esp8266-wifi: rejected queued frame "
                      "entry=0x%08x esf=0x%08x frame=0x%08x len=%u expected=%u\n",
                      entry, esf, frame_addr, len, expected_len);
        return;
    }
    frame = g_malloc0(sizeof(*frame));
    address_space_read(&address_space_memory, frame_addr,
                       MEMTXATTRS_UNSPECIFIED, frame, len);
    frame->frame_length = len;
    frame->next_frame = NULL;
    qemu_log_mask(LOG_ESP_WIFI,
                  "esp8266-wifi: guest TX type=%u subtype=%u len=%u DA=%02x:%02x:%02x:%02x:%02x:%02x\n",
                  frame->frame_control.type, frame->frame_control.sub_type,
                  len, frame->destination_address[0],
                  frame->destination_address[1],
                  frame->destination_address[2],
                  frame->destination_address[3],
                  frame->destination_address[4],
                  frame->destination_address[5]);
    if (frame->frame_control.type == IEEE80211_TYPE_MGT &&
        frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_PROBE_REQ) {
        esp8266_wifi_log_scan_table(s, "probe-request-channel-transition");
    }
    s->tx_entry = entry;
    s->tx_ac = ac;
    /* lmacIsActive() gates lmacProcessTxSuccess(). In this SDK image its
     * state byte is 0x30 bytes before the dynamically located TX table;
     * the hardware TX kick transitions the idle sentinel (8) to active. */
    address_space_read(&address_space_memory, s->lmac_table - 0x30,
                       MEMTXATTRS_UNSPECIFIED, &lmac_state, 1);
    if (lmac_state >= 8) {
        address_space_write(&address_space_memory, s->lmac_table - 0x30,
                            MEMTXATTRS_UNSPECIFIED, &active_state, 1);
    }
    esp_wifi_net_handle_frame(&s->net, frame);
    /* WDEV TX-start status dispatches lmacProcessTXStartData, which
     * transitions the LMAC entry from queued to in-flight and installs
     * the active exchange context needed by the later success event. */
    s->ms->wdev.reg[0x0c84 / 4] = (ac & 0xf) << 12;
    qemu_log_mask(LOG_ESP_WIFI,
                  "esp8266-wifi: TX start ac=%u lmac_state=%u->%u status=0x%08x\n",
                  ac, lmac_state, lmac_state >= 8 ? active_state : lmac_state,
                  (uint32_t)ESP8266_WIFI_TX_START_STATUS);
    esp8266_wifi_raise_status(s->ms, ESP8266_WIFI_TX_START_STATUS);
    g_free(frame);
}

static void esp8266_wifi_start_next_tx(Esp8266WifiState *s)
{
    uint32_t entry, len;
    unsigned ac, idx;

    if (s->tx_entry || !s->tx_pending_count) {
        return;
    }
    if (s->lmac_table >= 0x30 &&
        esp8266_wifi_ld32(s->lmac_table - 0x30 + 40)) {
        timer_mod(s->tx_start_timer,
                  getQemu_ns() + ESP8266_WIFI_TX_START_GAP_NS);
        return;
    }
    idx = s->tx_pending_head;
    entry = s->tx_pending_entry[idx];
    ac = s->tx_pending_ac[idx];
    len = s->tx_pending_len[idx];
    s->tx_pending_head = (idx + 1) % ESP8266_WIFI_TX_PENDING_MAX;
    s->tx_pending_count--;
    esp8266_wifi_start_queued_frame(s, entry, ac, len);
}

/* Hand the frame queued by lmacTxFrame() on hardware AC "ac" to the AP
 * model. Returns false (frame dropped) when the queue state does not match. */
static bool esp8266_wifi_send_queued_frame(Esp8266WifiState *s, unsigned ac,
                                           uint32_t expected_len)
{
    uint32_t q, entry, esf, frame_addr, len;
    unsigned idx;
    uint16_t hdr_len, body_len;

    if (!s->lmac_table_searched) {
        s->lmac_table_searched = true;
        esp8266_lmac_find_table(s);
    }
    if (!s->lmac_table) {
        return false;
    }
    expected_len &= ESP8266_TX_DESC_LEN_MASK;
    for (q = 0; q < ESP8266_LMAC_MAX_QUEUES; q++) {
        uint8_t hw_ac, flag;

        entry = s->lmac_table + q * ESP8266_LMAC_ENTRY_SIZE;
        address_space_read(&address_space_memory, entry + ESP8266_LMAC_AC_OFF,
                           MEMTXATTRS_UNSPECIFIED, &hw_ac, 1);
        address_space_read(&address_space_memory, entry + ESP8266_LMAC_FLAG_OFF,
                           MEMTXATTRS_UNSPECIFIED, &flag, 1);
        if (hw_ac != ac || flag != 1) {
            continue;
        }
        esf = esp8266_wifi_ld32(entry);
        frame_addr = esp8266_wifi_ld32(esf + s->esf_data_off);
        address_space_read(&address_space_memory, esf + s->esf_len_off,
                           MEMTXATTRS_UNSPECIFIED, &hdr_len, 2);
        address_space_read(&address_space_memory, esf + s->esf_len_off + 2,
                           MEMTXATTRS_UNSPECIFIED, &body_len, 2);
        hdr_len = le16_to_cpu(hdr_len);
        body_len = le16_to_cpu(body_len);
        len = (uint32_t)hdr_len + body_len;

        if (esf < 0x3ffe8000 || esf >= 0x40000000 ||
            frame_addr < 0x3ffe8000 || frame_addr >= 0x40000000 ||
            len != expected_len || len < IEEE80211_HEADER_SIZE ||
            len > IEEE80211_HEADER_SIZE + 2316) {
            qemu_log_mask(LOG_GUEST_ERROR, "esp8266-wifi: rejected queued frame "
                          "q=%u esf=0x%08x frame=0x%08x len=%u expected=%u\n",
                          q, esf, frame_addr, len, expected_len);
            continue;
        }
        if (s->tx_pending_count >= ESP8266_WIFI_TX_PENDING_MAX) {
            qemu_log_mask(LOG_GUEST_ERROR, "esp8266-wifi: TX pending queue full\n");
            return false;
        }
        idx = (s->tx_pending_head + s->tx_pending_count) %
              ESP8266_WIFI_TX_PENDING_MAX;
        s->tx_pending_entry[idx] = entry;
        s->tx_pending_ac[idx] = ac;
        s->tx_pending_len[idx] = expected_len;
        s->tx_pending_count++;
        esp8266_wifi_start_next_tx(s);
        return true;
    }
    return false;
}

static void esp8266_wifi_txq_write(Esp8266MachineState *ms, hwaddr reg,
                                   uint32_t value)
{
    static const uint8_t ctrl_reg[4] = { 0xc4, 0xac, 0x94, 0x7c };
    unsigned ac;
    uint32_t ctrl, desc_code;

    for (ac = 0; ac < 4; ac++) {
        if (reg == 0x0d00 + ctrl_reg[ac]) {
            break;
        }
    }
    if (ac == 4 || !(value & 0xc0000000)) {
        return;
    }
    ctrl = ms->wdev.reg[(0x0d00 + ctrl_reg[ac]) / 4];
    desc_code = (ms->wdev.reg[(0x0d00 + ctrl_reg[ac] - 4) / 4] >> 12) & 0x3ff;
    if (ms->wifi &&
        esp8266_wifi_send_queued_frame(ms->wifi, ac,
            ms->wdev.reg[(0x0d00 + ctrl_reg[ac] + 4) / 4])) {
        qemu_log_mask(LOG_ESP_WIFI, "esp8266-wifi: TX kick ac=%u ctrl=0x%08x "
                      "desc_code=%u forwarded\n", ac, ctrl, desc_code);
        return;
    }
    qemu_log_mask(LOG_ESP_WIFI, "esp8266-wifi: TX kick ac=%u ctrl=0x%08x "
                  "desc_code=%u not forwarded\n", ac, ctrl, desc_code);
}


static void esp8266_wifi_realize(DeviceState *dev, Error **errp)
{
    Esp8266WifiState *s = ESP8266_WIFI(dev);


    qemu_log_mask(LOG_ESP_WIFI,
                  "esp8266-wifi: backend revision=16 rx_ctrl=%u frame_offset=%u tx_start_irq=0x40000 tx_done_irq=0x80000\n",
                  ESP8266_WIFI_RX_HDR_SIZE, ESP8266_WIFI_RX_HDR_SIZE);
    s->tx_complete_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                        esp8266_wifi_tx_done_timer, s);
    s->tx_start_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                     esp8266_wifi_tx_start_timer, s);
    memcpy(s->net.macaddr, s->conf.macaddr.a, sizeof(s->net.macaddr));
    esp_wifi_net_init(&s->net, dev, &s->conf, &esp8266_wifi_net_ops, s);
    /* Placeholder until the ESP8266 channel register is decoded; the
     * emulated AP is on channel 1. esp_wifi_net_reset() clears it to 0. */
    s->net.channel = 1;
}

static void esp8266_wifi_unrealize(DeviceState *dev)
{
    Esp8266WifiState *s = ESP8266_WIFI(dev);

    timer_free(s->tx_complete_timer);
    s->tx_complete_timer = NULL;
    timer_free(s->tx_start_timer);
    s->tx_start_timer = NULL;
    esp_wifi_net_cleanup(&s->net);
}

static void esp8266_wifi_reset(DeviceState *dev)
{
    Esp8266WifiState *s = ESP8266_WIFI(dev);

    timer_del(s->tx_complete_timer);
    timer_del(s->tx_start_timer);
    s->tx_entry = 0;
    s->tx_pending_head = 0;
    s->tx_pending_count = 0;
    esp_wifi_net_reset(&s->net);
    s->net.channel = 1;
}

static Property esp8266_wifi_properties[] = {
    DEFINE_NIC_PROPERTIES(Esp8266WifiState, conf),
    DEFINE_PROP_END_OF_LIST(),
};

static void esp8266_wifi_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = esp8266_wifi_realize;
    dc->unrealize = esp8266_wifi_unrealize;
    device_class_set_legacy_reset(dc, esp8266_wifi_reset);
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
    dc->desc = "ESP8266 WiFi";
    device_class_set_props(dc, esp8266_wifi_properties);
}

static const TypeInfo esp8266_wifi_info = {
    .name = TYPE_ESP8266_WIFI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp8266WifiState),
    .class_init = esp8266_wifi_class_init,
};

static void esp8266_wifi_register_types(void)
{
    type_register_static(&esp8266_wifi_info);
}

type_init(esp8266_wifi_register_types)

static void esp8266_wdev_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned size)
{
    Esp8266WdevState *s = ESP8266_WDEV(opaque);
    Esp8266MachineState *ms = s->ms;

    if (!s->irq_route_set) {
        s->irq_index = esp8266_wdev_irq_index_detect();
        s->irq_route_set = true;
        qemu_log_mask(LOG_ESP_IRQ, "esp8266-wdev: WDEV line on extint %d\n",
                      s->irq_index);
    }
    if ((size != 1 && size != 2 && size != 4) ||
        addr + size > ESP8266_WDEV_SIZE || addr / 4 >= ARRAY_SIZE(ms->wdev.reg)) {
        return;
    }
    hwaddr reg_addr = addr & ~3;
    unsigned shift = (addr & 3) * 8;
    uint32_t mask = size == 4 ? UINT32_MAX : (1u << (size * 8)) - 1;
    uint32_t reg_mask = mask << shift;
    /* WDEV_NOW is a read-only hardware counter. */
    if (reg_addr != ESP8266_WDEV_NOW) {
        ms->wdev.reg[reg_addr / 4] =
            (ms->wdev.reg[reg_addr / 4] & ~reg_mask) |
            (((uint32_t)value & mask) << shift);
    }
    if (addr == ESP8266_WIFI_RX_HEAD_REG && size == 4 && ms->wifi) {
        /* This mailbox is updated when the SDK recycles its RX free list. */
        ms->wifi->rx_pos = value;
    }
    ms->wdev.access_count[reg_addr / 4]++;

    if (addr == ESP8266_WDEV_INT_CLEAR && size == 4) {
        ms->wdev.reg[ESP8266_WDEV_INT_STATUS / 4] &= ~(uint32_t)value;
        if (ms->wdev.mac_irq_active &&
            !ms->wdev.reg[ESP8266_WDEV_INT_STATUS / 4]) {
            ms->wdev.mac_irq_active = false;
            qemu_irq_lower(WDEV_IRQ(ms));
        }
    } else if (addr == ESP8266_WDEV_MAC_TIMER1_CTRL && size == 4) {
        if (value & BIT(31)) {
            esp8266_wdev_mac_timer_schedule(ms);
        } else {
            timer_del(&ms->wdev.mac_timer);
        }
    } else if (addr >= ESP8266_WDEV_TXQ_CTRL_LO - 4 &&
               addr <= ESP8266_WDEV_TXQ_CTRL_HI + 0x10 && size == 4) {
        esp8266_wifi_txq_write(ms, reg_addr, value);
    }

    if (addr == 0x6c && size == 4) {
        qemu_log_mask(LOG_ESP_MMIO,
                      "esp8266-wdev-ch: value=0x%08" PRIx64
                      " pc=0x%08x\n", value, ms->cpu->env.pc);
    }
    qemu_log_mask(LOG_ESP_MMIO,
                  "esp8266-wdev: write addr=0x%04" HWADDR_PRIx
                  " size=%u value=0x%08" PRIx64 "\n",
                  addr, size, value);
}

static const MemoryRegionOps esp8266_wdev_ops = {
    .read = esp8266_wdev_read,
    .write = esp8266_wdev_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static uint64_t esp8266_wifi_rf_read(void *opaque, hwaddr addr, unsigned size)
{
    Esp8266WdevState *s = ESP8266_WDEV(opaque);
    Esp8266MachineState *ms = s->ms;

    if (size != 4 || (addr & 3) || addr / 4 >= ARRAY_SIZE(ms->wdev.rf_reg)) {
        return 0;
    }
    uint32_t value = ms->wdev.rf_reg[addr / 4];
    /* The mask-ROM RF serial engine polls bit 31 of RF register 0x7c after
     * each command. Complete that transaction synchronously in this model. */
    if (addr == 0x7c) {
        value |= BIT(31);
    }
    uint32_t count = ++ms->wdev.rf_access_count[addr / 4];
    if (count <= 4 || (count & (count - 1)) == 0) {
        qemu_log_mask(LOG_ESP_MMIO,
                      "esp8266-wifi-rf: read addr=0x%02" HWADDR_PRIx
                      " value=0x%08x count=%u\n", addr, value, count);
    }
    return value;
}

static void esp8266_wifi_rf_write(void *opaque, hwaddr addr, uint64_t value,
                                  unsigned size)
{
    Esp8266WdevState *s = ESP8266_WDEV(opaque);
    Esp8266MachineState *ms = s->ms;

    if (size != 4 || (addr & 3) || addr / 4 >= ARRAY_SIZE(ms->wdev.rf_reg)) {
        return;
    }
    ms->wdev.rf_reg[addr / 4] = value;
    ms->wdev.rf_access_count[addr / 4]++;
    qemu_log_mask(LOG_ESP_MMIO,
                  "esp8266-wifi-rf: write addr=0x%02" HWADDR_PRIx
                  " value=0x%08" PRIx64 " pc=0x%08x\n", addr, value,
                  ms->cpu->env.pc);
}

static const MemoryRegionOps esp8266_wifi_rf_ops = {
    .read = esp8266_wifi_rf_read,
    .write = esp8266_wifi_rf_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t esp8266_wifi_phy_read(void *opaque, hwaddr addr, unsigned size)
{
    Esp8266WdevState *s = ESP8266_WDEV(opaque);
    Esp8266MachineState *ms = s->ms;

    if (size != 4 || (addr & 3) || addr / 4 >= ARRAY_SIZE(ms->wdev.phy_reg)) {
        return 0;
    }
    uint32_t value = ms->wdev.phy_reg[addr / 4];
    /* Starting the PHY noise-floor measurement sets bit 1 in PHY register
     * 0x360. Hardware clears it when the sample completes; retire the busy
     * bit after returning one busy observation so the ROM's bounded wait can
     * advance. */
    if (addr == 0x360 && (value & BIT(1))) {
        ms->wdev.phy_reg[addr / 4] &= ~BIT(1);
    }
    uint32_t count = ++ms->wdev.phy_access_count[addr / 4];
    if (count <= 4 || (count & (count - 1)) == 0) {
        qemu_log_mask(LOG_ESP_MMIO,
                      "esp8266-wifi-phy: read addr=0x%03" HWADDR_PRIx
                      " value=0x%08x count=%u\n", addr, value, count);
    }
    return value;
}

static void esp8266_wifi_phy_write(void *opaque, hwaddr addr, uint64_t value,
                                   unsigned size)
{
    Esp8266WdevState *s = ESP8266_WDEV(opaque);
    Esp8266MachineState *ms = s->ms;

    if (size != 4 || (addr & 3) || addr / 4 >= ARRAY_SIZE(ms->wdev.phy_reg)) {
        return;
    }
    ms->wdev.phy_reg[addr / 4] = value;
    ms->wdev.phy_access_count[addr / 4]++;
    qemu_log_mask(LOG_ESP_MMIO,
                  "esp8266-wifi-phy: write addr=0x%03" HWADDR_PRIx
                  " value=0x%08" PRIx64 "\n", addr, value);
}

static const MemoryRegionOps esp8266_wifi_phy_ops = {
    .read = esp8266_wifi_phy_read,
    .write = esp8266_wifi_phy_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

void esp8266_wdev_reset(Esp8266WdevState *s)
{
    memset(s->reg, 0, sizeof(s->reg));
    memset(s->access_count, 0, sizeof(s->access_count));
    memset(s->rf_reg, 0, sizeof(s->rf_reg));
    memset(s->rf_access_count, 0, sizeof(s->rf_access_count));
    memset(s->phy_reg, 0, sizeof(s->phy_reg));
    memset(s->phy_access_count, 0, sizeof(s->phy_access_count));
    timer_del(&s->mac_timer);
    s->mac_epoch_ns = getQemu_ns();
    s->mac_irq_active = false;
    qemu_irq_lower(WDEV_IRQ(s->ms));
}

static void esp8266_wdev_init(Object *obj)
{
    Esp8266WdevState *s = ESP8266_WDEV(obj);

    timer_init_ns(&s->mac_timer, QEMU_CLOCK_VIRTUAL,
                  esp8266_wdev_mac_timer_cb, s);
    memory_region_init_io(&s->iomem, obj, &esp8266_wdev_ops, s,
                          "esp8266.wdev", ESP8266_WDEV_SIZE);
    memory_region_init_io(&s->rf, obj, &esp8266_wifi_rf_ops, s,
                          "esp8266.wifi-rf", ESP8266_WIFI_RF_SIZE);
    memory_region_init_io(&s->phy, obj, &esp8266_wifi_phy_ops, s,
                          "esp8266.wifi-phy", ESP8266_WIFI_PHY_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->rf);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->phy);
}

static const TypeInfo esp8266_wdev_info = {
    .name = TYPE_ESP8266_WDEV,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp8266WdevState),
    .instance_init = esp8266_wdev_init,
};

static void esp8266_wdev_register_types(void)
{
    type_register_static(&esp8266_wdev_info);
}

type_init(esp8266_wdev_register_types)
