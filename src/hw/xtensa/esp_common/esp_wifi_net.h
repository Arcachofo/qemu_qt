#pragma once

#include "hw/qdev-core.h"
#include "net/net.h"
#include "qemu/timer.h"
#include "hw/xtensa/esp_common/esp_wifi_frame.h"

/* Hardware owns guest memory, RX metadata, interrupt and PHY register handling. */
typedef struct EspWifiNetOps {
    /* False means no guest RX buffer was available; frame is borrowed. */
    bool (*receive_frame)(void *opaque, mac80211_frame *frame,
                          int length, int signal_strength);
    void (*tx_complete)(void *opaque);
    void (*set_ack_status)(void *opaque, bool ack);
} EspWifiNetOps;

#define Esp32_Mode_Station 0
#define Esp32_Mode_SoftAP  1

typedef struct EspWifiNetState {
    const EspWifiNetOps *ops;
    void *opaque;
    NICState *nic;
    uint32_t ap_state;
    int channel;
    unsigned probe_req_count;
    uint8_t mode;
    int beacon_ap;
    int inject_queue_size;
    mac80211_frame *inject_queue;
    int inject_timer_running;
    unsigned int inject_sequence_number;
    QEMUTimer *beacon_timer;
    QEMUTimer *inject_timer;
    QEMUTimer *wait_ack_timer;
    uint8_t ipaddr[4];
    uint8_t macaddr[6];
    uint8_t ap_ipaddr[4];
    uint8_t ap_macaddr[6];
    uint8_t associated_ap_macaddr[6];
    uint8_t softap_macaddr[6];
    access_point_info softap_info;
    char softap_ssid[64];
} EspWifiNetState;

void esp_wifi_net_init(EspWifiNetState *s, DeviceState *dev, NICConf *conf,
                      const EspWifiNetOps *ops, void *opaque);
void esp_wifi_net_reset(EspWifiNetState *s);
void esp_wifi_net_cleanup(EspWifiNetState *s);
void esp_wifi_net_set_station_mac(EspWifiNetState *s,
                                 const uint8_t macaddr[6]);
void esp_wifi_net_handle_frame(EspWifiNetState *s, mac80211_frame *frame);
