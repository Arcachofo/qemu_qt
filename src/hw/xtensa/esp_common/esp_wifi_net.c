/**
 * QEMU WLAN access point emulation
 *
 * Copyright (c) 2008 Clemens Kolbitsch
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 * Modifications:
 *  2008-February-24  Clemens Kolbitsch :
 *                                  New implementation based on ne2000.c
 *  18/01/22 Martin Johnson : Modified for esp32 wifi emulation
 *  08/12/23 lcgamboa@yahoo.com : Modified for esp32c3, espnow and SoftAp wifi emulation
 */


#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "qemu/log.h"
#include "net/net.h"
#include "qemu/timer.h"
#include "system/simuliface.h"

#include "hw/xtensa/esp_common/esp_wifi_net.h"
#include "net/wifi-ap-options.h"
#include "hw/xtensa/esp_common/esp_wifi_packet.h"

// 50ms between beacons
#define BEACON_TIME 100000000
#define INTER_FRAME_TIME 5000000
#define WAIT_ACK_TIMEOUT 10000000
#define DEBUG 0
#define ENABLE_BEACON 1
#define DEBUG_DUMPFRAMES 0

static bool esp_wifi_trace_enabled(void)
{
    return false;
}

#define WIFI_TRACE(...) do { \
    if (esp_wifi_trace_enabled()) { \
        fprintf(stderr, "[esp-wifi-net] "); \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
        fflush(stderr); \
    } \
} while (0)
#define DEBUG_WIRESHARK_IMPORT 0

// color defines
#define BLACK 0
#define RED 1
#define GREEN 2
#define YELLOW 3
#define BLUE 4
#define MAGNETA 5
#define CYAN 6
#define WHITE 7
#define ANSI_DEFAULT() printf("\033[0m")
#define ANSI_COLOR(f, b) printf("\033[%d;%dm", (f) + 30, (b) + 40)
#define ANSI_FG_LCOLOR(f) printf("\033[0;%dm", (f) + 30)
#define ANSI_FG_HCOLOR(f) printf("\033[1;%dm", (f) + 30)

static access_point_info default_access_points[]={
    {"Simu_Wifi",1,-25,{0x10,0x01,0x00,0xc4,0x0a,0x56}},
    {"Espressif",5,-30,{0x10,0x01,0x00,0xc4,0x0a,0x51}},
    {"MasseyWifi",10,-40,{0x10,0x01,0x00,0xc4,0x0a,0x52}}
};

static access_point_info *configured_access_points;
static access_point_info *access_points = default_access_points;
static int nb_aps = sizeof(default_access_points)/sizeof(access_point_info);
static int configured_nb_aps;
static bool access_points_loaded;

static bool parse_ap_integer(const char *text, int *value)
{
    char *end;
    gint64 parsed = g_ascii_strtoll(text, &end, 10);

    if (text[0] == '\0' || *end != '\0' || parsed < INT_MIN || parsed > INT_MAX) {
        return false;
    }
    *value = parsed;
    return true;
}

static void load_configured_access_points(void)
{
    size_t option_count = qemu_wifi_ap_option_count();
    const int default_count = sizeof(default_access_points) /
                              sizeof(default_access_points[0]);

    if (access_points_loaded || option_count == 0) {
        return;
    }

    configured_access_points = g_new0(access_point_info,
                                      default_count + option_count);
    memcpy(configured_access_points, default_access_points,
           sizeof(default_access_points));
    configured_nb_aps = default_count;

    for (size_t i = 0; i < option_count; i++) {
        const char *spec = qemu_wifi_ap_option_get(i);
        g_auto(GStrv) fields = g_strsplit(spec, ",", -1);
        access_point_info *ap = &configured_access_points[configured_nb_aps];
        bool valid = true;

        ap->channel = 1;
        ap->sigstrength = -25;
        ap->mac_address[0] = 0x10;
        ap->mac_address[1] = 0x01;
        ap->mac_address[2] = 0x00;
        ap->mac_address[3] = 0xc4;
        ap->mac_address[4] = 0x0a;
        ap->mac_address[5] = 0x60 + i;

        for (char **field = fields; *field; field++) {
            g_strstrip(*field);
            g_auto(GStrv) key_value = g_strsplit(*field, "=", 2);

            if (!key_value[0] || !key_value[1]) {
                valid = false;
                break;
            }
            g_strstrip(key_value[0]);
            g_strstrip(key_value[1]);
            if (!strcmp(key_value[0], "ssid")) {
                g_free((char *)ap->ssid);
                ap->ssid = g_strdup(key_value[1]);
            } else if (!strcmp(key_value[0], "channel")) {
                valid = parse_ap_integer(key_value[1], &ap->channel);
            } else if (!strcmp(key_value[0], "rssi")) {
                valid = parse_ap_integer(key_value[1], &ap->sigstrength);
            } else {
                error_report("-wifi-ap: unknown field '%s'", key_value[0]);
                valid = false;
            }
            if (!valid) {
                break;
            }
        }

        if (!ap->ssid || ap->channel < 1 || ap->channel > 14) {
            valid = false;
        }
        if (!valid) {
            error_report("invalid -wifi-ap specification: %s", spec);
            g_free((char *)ap->ssid);
            ap->ssid = NULL;
            continue;
        }

        configured_nb_aps++;
    }

    if (configured_nb_aps > default_count) {
        access_points = configured_access_points;
        nb_aps = configured_nb_aps;
    } else {
        g_free(configured_access_points);
        configured_access_points = NULL;
    }
    access_points_loaded = true;
}

static void Esp32_WLAN_beacon_timer(void *opaque)
{ 
    struct mac80211_frame *frame;
    EspWifiNetState *s = opaque;

    load_configured_access_points();

    // only send a beacon if we are an access point
    if((ENABLE_BEACON)&&(s->mode == Esp32_Mode_Station)){
      if(s->ap_state!=Esp32_WLAN__STATE_STA_ASSOCIATED) {
        for(int i=0;i<nb_aps;i++){
          int ap = (i + s->beacon_ap)%nb_aps;
          if (access_points[ap].channel==s->channel) {
              memcpy(s->ap_macaddr,access_points[ap].mac_address,6);
              frame = Esp32_WLAN_create_beacon_frame(&access_points[ap],
                                                     getQemu_ns() / 1000);
              Esp32_WLAN_init_ap_frame(s, frame);
              Esp32_WLAN_insert_frame(s, frame);
              break;
          }
        }
        s->beacon_ap=(s->beacon_ap+1)%nb_aps;
      } 
    }
    timer_mod(s->beacon_timer, getQemu_ns() + BEACON_TIME);
}

/* Send one beacon for every configured AP on the current channel. Called when
 * the guest starts scanning a new channel, so each AP's beacon lands inside
 * its dwell instead of depending on the free-running 100 ms beacon timer. */
static void Esp32_WLAN_send_channel_beacons(EspWifiNetState *s)
{
    struct mac80211_frame *frame;

    if (!ENABLE_BEACON || s->mode != Esp32_Mode_Station ||
        s->ap_state == Esp32_WLAN__STATE_STA_ASSOCIATED) {
        return;
    }
    load_configured_access_points();
    for (int i = 0; i < nb_aps; i++) {
        if (access_points[i].channel != s->channel) {
            continue;
        }
        memcpy(s->ap_macaddr, access_points[i].mac_address, 6);
        frame = Esp32_WLAN_create_beacon_frame(&access_points[i],
                                               getQemu_ns() / 1000);
        Esp32_WLAN_init_ap_frame(s, frame);
        Esp32_WLAN_insert_frame(s, frame);
    }
}

static void Esp32_WLAN_inject_timer(void *opaque)
{
    EspWifiNetState *s = opaque;
    struct mac80211_frame *frame;

    frame = s->inject_queue;
    if (frame) {
        // remove from queue
        s->inject_queue_size--;
        s->inject_queue = frame->next_frame;
        /* Preserve the existing drop policy when no guest RX buffer is ready. */
        bool delivered = s->ops->receive_frame(s->opaque, frame,
                                                frame->frame_length,
                                                frame->signal_strength);
        WIFI_TRACE("RX to guest type=%u subtype=%u len=%u channel=%d state=%u delivered=%u",
                   frame->frame_control.type, frame->frame_control.sub_type,
                   frame->frame_length, s->channel, s->ap_state, delivered);
        free(frame);
    }
    if (s->inject_queue_size > 0) {
        // there are more packets... schedule
        // the timer for sending them as well
        timer_mod(s->inject_timer, getQemu_ns() + INTER_FRAME_TIME);
    } else {
        // we wait until a new packet schedules
        // us again
        s->inject_timer_running = 0;
    }

}

static void Esp32_WLAN_Wait_ACk_timer(void *opaque)
{
    EspWifiNetState *s = opaque;

    s->ops->tx_complete(s->opaque);
}

static void macprint(const uint8_t *p, const char * name) {
    printf("%s: %02x:%02x:%02x:%02x:%02x:%02x\n",name, p[0],p[1],p[2],p[3],p[4],p[5]);
}

static void buffer_print(uint8_t * b, unsigned size){
    for(int i=0;i < size ;i++) {
        if((i%16)==0) printf("%04x: ",i);
        printf("%02x ",b[i]);
        if((i%16)==15) printf("\n");
    }
    if((size%16)!=0)printf("\n");
}

static void infoprint(struct mac80211_frame *frame) {
    if(DEBUG_DUMPFRAMES) {
#if  (DEBUG_WIRESHARK_IMPORT == 0 )
        printf("\nFrame Info type:%d subtype:%d flags:%d duration:%d length:%d\n",frame->frame_control.type,
           frame->frame_control.sub_type,frame->frame_control.flags,frame->duration_id, frame->frame_length);

        printf("protocol_version: %i\n",frame->frame_control.protocol_version);    
        printf("type: %i ",frame->frame_control.type );
        switch (frame->frame_control.type)
        {
        case IEEE80211_TYPE_MGT:
            printf("MGT\n"); 
            break;
        case IEEE80211_TYPE_CTL:
            printf("CTL\n"); 
            break;
       case IEEE80211_TYPE_DATA:
            printf("DATA\n"); 
            break;
        }    
        printf("subtype: %i  ",frame->frame_control.sub_type);     
        switch (frame->frame_control.type)
        {
        case IEEE80211_TYPE_MGT:
            switch (frame->frame_control.sub_type)
            {
            case IEEE80211_TYPE_MGT_SUBTYPE_BEACON:
                printf("BEACON\n");
                break;
            case IEEE80211_TYPE_MGT_SUBTYPE_ACTION:
                printf("ACTION\n");
                break;                      
            case IEEE80211_TYPE_MGT_SUBTYPE_PROBE_REQ:
                printf("PROBE_REQ\n");
                break;       
            case IEEE80211_TYPE_MGT_SUBTYPE_PROBE_RESP:  
                printf("PROBE_RESP\n");
                break;     
            case IEEE80211_TYPE_MGT_SUBTYPE_AUTHENTICATION:
                printf("AUTHENTICATION\n");
                break;
            case IEEE80211_TYPE_MGT_SUBTYPE_DEAUTHENTICATION:
                printf("DEAUTHENTICATION\n");
                break;
            case IEEE80211_TYPE_MGT_SUBTYPE_ASSOCIATION_REQ:
                printf("ASSOCIATION_REQ\n");
                break;
            case IEEE80211_TYPE_MGT_SUBTYPE_ASSOCIATION_RESP:
                printf("ASSOCIATION_RESP\n");
                break;
            case IEEE80211_TYPE_MGT_SUBTYPE_DISASSOCIATION:
                printf("DISASSOCIATION\n");
                break;
            default:
                printf("---\n");
                break;
            }
            break;
        case IEEE80211_TYPE_CTL:
           switch (frame->frame_control.sub_type)
            {
            case IEEE80211_TYPE_CTL_SUBTYPE_ACK:
                printf("ACK\n");
                break;
            default:
                printf("---\n");
                break;
            }
            break;
       case IEEE80211_TYPE_DATA:
            switch (frame->frame_control.sub_type)
            {
            case IEEE80211_TYPE_DATA_SUBTYPE_DATA:
                printf("DATA\n");
                break;
            default:
                printf("---\n");
                break;
            }           
            break;
        }

        printf("flags: %i\n",frame->frame_control.flags);
        printf("duration_id: %i\n",frame->duration_id);
        macprint(frame->destination_address,"destination");
        macprint(frame->source_address,"source");
        macprint(frame->bssid_address,"bssid");
        printf("fragment_number: %u\n",frame->sequence_control.fragment_number);     
        printf("sequence_number : %u\n",frame->sequence_control.sequence_number);         
        
        switch (frame->frame_control.type)
        {
          case IEEE80211_TYPE_MGT:
            switch (frame->frame_control.sub_type)
            {        
              case IEEE80211_TYPE_MGT_SUBTYPE_BEACON:
                printf("beacon timestamp : %lu\n",(unsigned long) frame->beacon_info.timestamp);
                printf("beacon interval : %u\n",frame->beacon_info.interval);
                printf("beacon capability : %u\n",frame->beacon_info.capability);
                break;  
              default:
                if(frame->frame_length  > IEEE80211_HEADER_SIZE)
                   buffer_print((uint8_t *)frame->data_and_fcs, frame->frame_length - IEEE80211_HEADER_SIZE);
                break;
            }
            break; 
          case IEEE80211_TYPE_CTL:
            switch (frame->frame_control.sub_type)
            {        
              default:
                if(frame->frame_length  > IEEE80211_HEADER_SIZE)
                   buffer_print((uint8_t *)frame->data_and_fcs, frame->frame_length - IEEE80211_HEADER_SIZE);
                break;
            }
            break; 
            case IEEE80211_TYPE_DATA:
            switch (frame->frame_control.sub_type)
            {        
              default:
                printf("EtherType 0x%02X%02X\n",frame->data_and_fcs[6],frame->data_and_fcs[7]);
                if( frame->data_and_fcs[6]==8 && frame->data_and_fcs[7]==0x06) {
                    printf("ARP\n");
                    arp_header_t *header=(arp_header_t *)&frame->data_and_fcs[8];
                    printf("Operation %i\n", header->operation>>8);
                }
                if( frame->data_and_fcs[6]==8 && frame->data_and_fcs[7]==0x00) {
                    printf("IPV4\n");
                    ip_header_t *header=(ip_header_t *)&frame->data_and_fcs[8];
                    printf("Protocol: 0x%04X\n",header->protocol);
                    switch (header->protocol)
                    {
                    case 0x11:
                        printf("UDP\n");
                        break;
                    case 0x06:
                        printf("TCP\n");
                        break;
                    }
                }
                if( frame->data_and_fcs[6]==8 && frame->data_and_fcs[7]==0xdd) {
                    printf("IPV6\n");
                }
                if(frame->frame_length  > IEEE80211_HEADER_SIZE)
                   buffer_print((uint8_t *)frame->data_and_fcs, frame->frame_length - IEEE80211_HEADER_SIZE);
                break;
            }
            break;   
        }
        printf("frame_length : %u\n", frame->frame_length);
#else       
        uint8_t *b=(uint8_t *)frame;
        for(int i=0;i<frame->frame_length;i++) {
            if((i%16)==0) printf("\n%04x: ",i);
            printf("%02x ",b[i]);
        }
        printf("\n");
#endif        
    }
}

void Esp32_WLAN_insert_frame(EspWifiNetState *s, struct mac80211_frame *frame)
{
    struct mac80211_frame *i_frame;

    insertCRC(frame);
    if(DEBUG) {
        ANSI_FG_HCOLOR(GREEN);
        printf("---------------\n>IN Send Frame type:%d subtype:%d channel:%d ap_state:%d  time:%ld \n",frame->frame_control.type,frame->frame_control.sub_type,s->channel,s->ap_state,(unsigned long) getQemu_ns());
        ANSI_DEFAULT();
    }
    infoprint(frame);
    s->inject_queue_size++;
    i_frame = s->inject_queue;
    if (!i_frame) {
        s->inject_queue = frame;
    } else {
        while (i_frame->next_frame) {
            i_frame = i_frame->next_frame;
        }
        i_frame->next_frame = frame;
    }

    if (!s->inject_timer_running) {
        // if the injection timer is not
        // running currently, let's schedule
        // one run...
        s->inject_timer_running = 1;
        timer_mod(s->inject_timer, getQemu_ns() + INTER_FRAME_TIME);
    }

}

static _Bool Esp32_WLAN_can_receive(NetClientState *ncs)
{
    EspWifiNetState *s = qemu_get_nic_opaque(ncs);
    /*
    if (s->ap_state != Esp32_WLAN__STATE_ASSOCIATED  && s->ap_state != Esp32_WLAN__STATE_STA_ASSOCIATED) {
        // we are currently not connected
        // to the access point
        return 0;
    }
    */
    if (s->inject_queue_size > Esp32_WLAN__MAX_INJECT_QUEUE_SIZE) {
        // overload, please give me some time...
        return 0;
    }

    return 1;
}

static uint16_t esp_wifi_read_be16(const uint8_t *data)
{
    return ((uint16_t)data[0] << 8) | data[1];
}

static bool esp_wifi_valid_station_mac(const uint8_t macaddr[6]);

/* Trace only DHCP summary fields; don't dump packet payloads. */
static void esp_wifi_trace_dhcp(const char *direction, const uint8_t *packet,
                                size_t packet_size)
{
    const uint8_t *ip;
    const uint8_t *udp;
    const uint8_t *bootp;
    size_t ip_header_len;
    size_t ip_total_len;
    size_t udp_len;
    uint16_t ethertype;
    uint16_t src_port;
    uint16_t dst_port;
    unsigned message_type = 0;

    if (packet_size < 14 + 20) {
        return;
    }
    ethertype = esp_wifi_read_be16(packet + 12);
    if (ethertype != 0x0800) {
        return;
    }
    ip = packet + 14;
    ip_header_len = (ip[0] & 0x0f) * 4;
    ip_total_len = esp_wifi_read_be16(ip + 2);
    if ((ip[0] >> 4) != 4 || ip_header_len < 20 ||
        ip_header_len > packet_size - 14 || ip_total_len < ip_header_len ||
        ip_total_len > packet_size - 14 || ip[9] != 17) {
        return;
    }
    if (ip_total_len - ip_header_len < 8) {
        return;
    }
    udp = ip + ip_header_len;
    udp_len = esp_wifi_read_be16(udp + 4);
    src_port = esp_wifi_read_be16(udp);
    dst_port = esp_wifi_read_be16(udp + 2);
    if (udp_len < 8 + 240 || udp_len > ip_total_len - ip_header_len ||
        ((src_port != 67 && src_port != 68) ||
         (dst_port != 67 && dst_port != 68))) {
        return;
    }
    bootp = udp + 8;
    for (size_t offset = 8 + 240; offset < udp_len;) {
        uint8_t option = udp[offset++];
        uint8_t option_len;

        if (option == 0) {
            continue;
        }
        if (option == 255 || offset >= udp_len) {
            break;
        }
        option_len = udp[offset++];
        if (option_len > udp_len - offset) {
            break;
        }
        if (option == 53 && option_len == 1) {
            message_type = udp[offset];
            break;
        }
        offset += option_len;
    }
    WIFI_TRACE("%s DHCP type=%u xid=0x%08x chaddr=%02x:%02x:%02x:%02x:%02x:%02x yiaddr=%u.%u.%u.%u",
               direction, message_type,
               ((uint32_t)bootp[4] << 24) | ((uint32_t)bootp[5] << 16) |
                   ((uint32_t)bootp[6] << 8) | bootp[7],
               bootp[28], bootp[29], bootp[30], bootp[31], bootp[32],
               bootp[33], bootp[16], bootp[17], bootp[18], bootp[19]);
}

static ssize_t Esp32_WLAN_receive(NetClientState *ncs,
                                    const uint8_t *buf, size_t size)
{
    EspWifiNetState *s = qemu_get_nic_opaque(ncs);
    struct mac80211_frame *frame;
    if (!Esp32_WLAN_can_receive(ncs)) {
        // this should not happen, but in
        // case it does, let's simply drop
        // the packet
        return -1;
    }

    if (!s) {
        return -1;
    }
    WIFI_TRACE("NIC RX len=%zu ethertype=%02x%02x channel=%d mode=%u state=%u",
               size, size >= 14 ? buf[12] : 0, size >= 14 ? buf[13] : 0,
               s->channel, s->mode, s->ap_state);
    esp_wifi_trace_dhcp("NIC RX", buf, size);
    qemu_log_mask(LOG_ESP_WIFI, "esp-wifi-net: NIC RX len=%zu ethertype=%02x%02x\n",
                  size, size >= 14 ? buf[12] : 0, size >= 14 ? buf[13] : 0);
    if (qemu_loglevel_mask(LOG_ESP_WIFI) && size >= 34 &&
        buf[12] == 0x08 && buf[13] == 0x00) {
        /* IPv4 summary: protocol, src/dst address, UDP/TCP ports. */
        unsigned ihl = (buf[14] & 0x0f) * 4;
        uint8_t proto = buf[23];
        unsigned l4 = 14 + ihl;
        unsigned sport = 0, dport = 0;
        if (size >= l4 + 4) {
            sport = (buf[l4] << 8) | buf[l4 + 1];
            dport = (buf[l4 + 2] << 8) | buf[l4 + 3];
        }
        qemu_log_mask(LOG_ESP_WIFI, "esp-wifi-net: NIC RX ipv4 proto=%u "
                      "src=%u.%u.%u.%u:%u dst=%u.%u.%u.%u:%u len=%zu\n",
                      proto, buf[26], buf[27], buf[28], buf[29], sport,
                      buf[30], buf[31], buf[32], buf[33], dport, size);
    }
    /*
     * A 802.3 packet comes from the qemu network. The
     * access points turns it into a 802.11 frame and
     * forwards it to the wireless device
     */
    frame = Esp32_WLAN_create_data_packet(s, buf, size);
    if (frame) {
        if(s->mode == Esp32_Mode_Station){
            memcpy(s->ap_macaddr,s->associated_ap_macaddr,6);
        
            if(s->ap_state==Esp32_WLAN__STATE_STA_ASSOCIATED) {
                /* Ethernet packets entering from the network are AP-to-STA
                 * (FromDS), not STA-to-AP (ToDS). */
                frame->frame_control.flags=2;
                // if it's an arp request put the correct reply mac address in the packet 
                if( frame->data_and_fcs[6]==8 && frame->data_and_fcs[7]==6) {
                    memcpy(frame->data_and_fcs+16,s->macaddr,6);
                }
            }
        }
        else{
            memcpy(frame->destination_address, s->softap_macaddr,6);
            if(s->ap_state==Esp32_WLAN__STATE_STA_ASSOCIATED) {
                frame->frame_control.flags=1;
                // if it's an arp request put the correct reply mac address in the packet 
                if( frame->data_and_fcs[6]==8 && frame->data_and_fcs[7]==6) {
                    memcpy(frame->data_and_fcs+16,s->ap_macaddr,6);
                }
            }
        }


        if(((buf[12] & 0xE0) == IEEE80211_ENCAPSULATED)&&(buf[13] == ((IEEE80211_TYPE_MGT << 4)|IEEE80211_TYPE_MGT_SUBTYPE_ACTION)))
        {
          unsigned long ethernet_frame_size;
          unsigned char ethernet_frame[1518];
          struct mac80211_frame *reply = NULL;

          //discard packages from others channels
          if((buf[12] & 0x0F) != s->channel) return -1;
          //discard packages originated from the same mac address
          if(!memcmp(&buf[6],s->macaddr,6)) return -1;
          //check destination
          if((memcmp(&buf[0],BROADCAST,6))&&(memcmp(&buf[0],s->macaddr,6))) return -1;

          //action frame  
          Esp32_WLAN_init_ap_frame(s, frame);
          memcpy(frame->data_and_fcs, buf+14, size-14);   
          memcpy(frame->destination_address, &buf[0], 6);
          memcpy(frame->source_address, &buf[6], 6);
          memset(frame->bssid_address, 0xff, 6);
          frame->frame_control.type= IEEE80211_TYPE_MGT;
          frame->frame_control.sub_type= IEEE80211_TYPE_MGT_SUBTYPE_ACTION;
          frame->frame_control.flags=  ((buf[12] & 0xF0) == IEEE80211_ENCAPSULATED_PROTECTED) ? 0x40 : 00;
          frame->duration_id= 0 ;
          frame->frame_length-=12;
          Esp32_WLAN_insert_frame(s, frame);


           //if destination is broadcast, don´t send ack 
          if(!memcmp(&buf[0],BROADCAST,6)) return size;

          //Send Ack
          reply = Esp32_WLAN_create_ack();
          memcpy(reply->destination_address, &buf[6], 6);
          memcpy(reply->source_address, s->macaddr, 6);
          memset(reply->bssid_address, 0xff, 6);
          reply->duration_id=0;

          if(DEBUG) {
            ANSI_FG_HCOLOR(RED);
            macprint(reply->destination_address,"---------------\n<OUT ACK send: dest ");
            ANSI_DEFAULT();
          }
          infoprint(reply);
           /*
            * The access point uses the 802.11 frame
            * and sends a 802.3 frame into the network...
            * This packet is then understandable by
            * qemu-slirp
            *
            * If we ever want the access point to offer
            * some services, it can be added here!!
            */
          // ethernet header type
          ethernet_frame[12] = IEEE80211_ENCAPSULATED | s->channel;
          ethernet_frame[13] = ((IEEE80211_TYPE_CTL << 4)|IEEE80211_TYPE_CTL_SUBTYPE_ACK); 

          memcpy(&ethernet_frame[0], reply->destination_address, 6);
          memcpy(&ethernet_frame[6], reply->source_address, 6);

          // add size of ethernet header
          ethernet_frame_size = 14;
          /*
           * Send 802.3 frame
           */
          qemu_send_packet(qemu_get_queue(s->nic), ethernet_frame, ethernet_frame_size);

          return size; 
        }

        if(((buf[12] & 0xF0)== IEEE80211_ENCAPSULATED)&&(buf[13] == ((IEEE80211_TYPE_CTL << 4)|IEEE80211_TYPE_CTL_SUBTYPE_ACK)))
        {

          //discard packages from others channels
          if((buf[12] & 0x0F) != s->channel) return -1;
          //discard packages originated from the same mac address
          if(!memcmp(&buf[6],s->macaddr,6)) return -1;
          //check destination
          if(memcmp(&buf[0],s->macaddr,6)) return -1;

          s->ops->set_ack_status(s->opaque, true);
          timer_mod_anticipate(s->wait_ack_timer, getQemu_ns());

          Esp32_WLAN_init_ap_frame(s, frame); 
          memcpy(frame->destination_address, &buf[0], 6);
          memcpy(frame->source_address, &buf[6], 6);
          memset(frame->bssid_address, 0xff, 6); 
          frame->frame_control.type= IEEE80211_TYPE_CTL;
          frame->frame_control.sub_type= IEEE80211_TYPE_CTL_SUBTYPE_ACK;
          frame->frame_control.flags= 0; 
          frame->duration_id= 0 ;
          frame->frame_length = 10;

          if(DEBUG) {
            ANSI_FG_HCOLOR(GREEN);
            macprint(&buf[6],"---------------\n>IN ACK received: source");
            ANSI_DEFAULT();
          }
          infoprint(frame);
          //ACK is not inserted in DMA
          return size; 
        }
        Esp32_WLAN_init_ap_frame(s, frame);
        if (s->mode == Esp32_Mode_Station &&
            frame->frame_control.type == IEEE80211_TYPE_DATA &&
            (s->ap_state == Esp32_WLAN__STATE_ASSOCIATED ||
             s->ap_state == Esp32_WLAN__STATE_STA_ASSOCIATED)) {
            /* Ethernet packets arriving from the QEMU network become a
             * three-address FromDS frame: Addr1=station, Addr2=BSSID/AP,
             * Addr3=original Ethernet source. */
            memcpy(frame->destination_address, s->macaddr, 6);
            memcpy(frame->source_address, s->ap_macaddr, 6);
            memcpy(frame->bssid_address, buf + 6, 6);
            frame->frame_control.flags = 0x02;
        }
        Esp32_WLAN_insert_frame(s, frame);
    }
    return size;
}
static void Esp32_WLAN_cleanup(NetClientState *ncs) { }

static NetClientInfo net_info = {
    .type = NET_CLIENT_DRIVER_NIC,
    .size = sizeof(NICState),
    .can_receive = Esp32_WLAN_can_receive,
    .receive = Esp32_WLAN_receive,
    .cleanup = Esp32_WLAN_cleanup,
};

void esp_wifi_net_reset(EspWifiNetState *s) {
    load_configured_access_points();
    s->channel = 0;
    s->probe_req_count = 0;
    s->ap_state = Esp32_WLAN__STATE_NOT_AUTHENTICATED;
    s->beacon_ap=0;
    s->mode = Esp32_Mode_Station;
    memcpy(s->ap_macaddr,(uint8_t[]){0x10,0x13,0x46,0xbf,0x31,0x50},sizeof(s->ap_macaddr));

    s->inject_timer_running = 0;
    s->inject_sequence_number = 0;

    if (s->inject_timer) {
        timer_del(s->inject_timer);
    }
    if (s->wait_ack_timer) {
        timer_del(s->wait_ack_timer);
    }
    while (s->inject_queue) {
        mac80211_frame *frame = s->inject_queue;
        s->inject_queue = frame->next_frame;
        free(frame);
    }
    s->inject_queue_size = 0;
    WIFI_TRACE("backend reset channel=%d mode=%u state=%u",
               s->channel, s->mode, s->ap_state);
}

void esp_wifi_net_init(EspWifiNetState *s, DeviceState *dev, NICConf *conf,
                      const EspWifiNetOps *ops, void *opaque) {

    s->ops = ops;
    s->opaque = opaque;
    esp_wifi_net_reset(s);

    s->beacon_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, Esp32_WLAN_beacon_timer, s);
    timer_mod(s->beacon_timer, getQemu_ns() + BEACON_TIME);

    // setup the timer but only schedule
    // it when necessary...
    s->inject_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, Esp32_WLAN_inject_timer, s);

    s->wait_ack_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, Esp32_WLAN_Wait_ACk_timer, s);

    s->nic = qemu_new_nic(&net_info, conf, object_get_typename(OBJECT(dev)), dev->id, &dev->mem_reentrancy_guard, s);
    qemu_format_nic_info_str(qemu_get_queue(s->nic), s->macaddr);
    WIFI_TRACE("backend init model=%s id=%s mac=%02x:%02x:%02x:%02x:%02x:%02x",
               object_get_typename(OBJECT(dev)), dev->id ? dev->id : "",
               s->macaddr[0], s->macaddr[1], s->macaddr[2],
               s->macaddr[3], s->macaddr[4], s->macaddr[5]);
}

void esp_wifi_net_cleanup(EspWifiNetState *s)
{
    esp_wifi_net_reset(s);
    timer_free(s->beacon_timer);
    timer_free(s->inject_timer);
    timer_free(s->wait_ack_timer);
    s->beacon_timer = NULL;
    s->inject_timer = NULL;
    s->wait_ack_timer = NULL;
    qemu_del_nic(s->nic);
    s->nic = NULL;
}

static void send_single_frame(EspWifiNetState *s, struct mac80211_frame *frame, struct mac80211_frame *reply) {
    reply->sequence_control.sequence_number = s->inject_sequence_number++ +0x730;
    reply->signal_strength=-10;

    if(frame) {
        memcpy(reply->destination_address, frame->source_address, 6);
        if(s->mode == Esp32_Mode_Station){
           memcpy(reply->source_address, s->macaddr, 6);
        }
        else{
           memcpy(reply->source_address, s->ap_macaddr, 6);      
        }
        memcpy(reply->bssid_address, frame->source_address, 6);
    }
    
    Esp32_WLAN_insert_frame(s, reply);
}

static bool esp_wifi_valid_station_mac(const uint8_t macaddr[6])
{
    static const uint8_t zero_mac[6] = { 0 };

    /* Station source addresses must be individual, non-zero MAC addresses. */
    return !(macaddr[0] & 1) && memcmp(macaddr, zero_mac, sizeof(zero_mac));
}

static void esp_wifi_net_sync_station_mac(EspWifiNetState *s,
                                          const uint8_t macaddr[6])
{
    if (s->mode != Esp32_Mode_Station ||
        !esp_wifi_valid_station_mac(macaddr) ||
        !memcmp(s->macaddr, macaddr, sizeof(s->macaddr))) {
        return;
    }

    WIFI_TRACE("learn station MAC old=%02x:%02x:%02x:%02x:%02x:%02x new=%02x:%02x:%02x:%02x:%02x:%02x",
               s->macaddr[0], s->macaddr[1], s->macaddr[2],
               s->macaddr[3], s->macaddr[4], s->macaddr[5],
               macaddr[0], macaddr[1], macaddr[2],
               macaddr[3], macaddr[4], macaddr[5]);

    memcpy(s->macaddr, macaddr, sizeof(s->macaddr));
    if (s->nic && s->nic->conf) {
        memcpy(s->nic->conf->macaddr.a, macaddr, sizeof(s->macaddr));
        qemu_format_nic_info_str(qemu_get_queue(s->nic), s->macaddr);
    }
}

void esp_wifi_net_set_station_mac(EspWifiNetState *s,
                                  const uint8_t macaddr[6])
{
    esp_wifi_net_sync_station_mac(s, macaddr);
}

void esp_wifi_net_handle_frame(EspWifiNetState *s, struct mac80211_frame *frame)
{
    struct mac80211_frame *reply = NULL;
    access_point_info *dummy_ap = &s->softap_info;
    char *ssid = s->softap_ssid;
    unsigned long ethernet_frame_size;
    unsigned char ethernet_frame[1518];

    WIFI_TRACE("guest TX type=%u subtype=%u len=%u channel=%d mode=%u state=%u",
               frame->frame_control.type, frame->frame_control.sub_type,
               frame->frame_length, s->channel, s->mode, s->ap_state);

    /* The frame's source address is the MAC the guest driver actually uses. */
    esp_wifi_net_sync_station_mac(s, frame->source_address);

    
    if(DEBUG){ 
        if((ENABLE_BEACON)||!((frame->frame_control.type == IEEE80211_TYPE_MGT)&&(frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_BEACON))){
            ANSI_FG_HCOLOR(RED);
            printf("-------------------------\n<OUT Handle Frame type:%d subtype:%d channel:%d ap_state:%d time:%ld \n",frame->frame_control.type,
                         frame->frame_control.sub_type,s->channel,s->ap_state,(unsigned long)  getQemu_ns());
            ANSI_DEFAULT();
        }
    }
    if((ENABLE_BEACON)||!((frame->frame_control.type == IEEE80211_TYPE_MGT)&&(frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_BEACON))){
        infoprint(frame);
    }
    access_point_info *ap_info=0;

    /* Only a station sends probe requests. The boot-time beacons of the
     * default SoftAP+STA mode flip s->mode to SoftAP, and nothing flips it
     * back after AT+CWMODE=1, so the AP lookup below was skipped. */
    if (frame->frame_control.type == IEEE80211_TYPE_MGT &&
        frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_PROBE_REQ &&
        s->mode != Esp32_Mode_Station) {
        s->mode = Esp32_Mode_Station;
        qemu_log_mask(LOG_ESP_SCAN, "esp-wifi-net: mode -> station (guest probe request)\n");
    }

    /* The guest scans channels 1..13 in order and sends one probe request
     * per channel, just before that channel is scanned. The probe request
     * carries no channel information, so the scan channel is inferred from
     * the probe sequence (probe k -> channel k, wrapping every 13). */
    /* Once associated (or in DHCP) the station stays on the AP's channel.
     * The SDK still sends background probe requests while connected; using
     * them to infer a channel moved s->channel away from the AP and broke the
     * data path (TCP segments were never acknowledged). */
    if (frame->frame_control.type == IEEE80211_TYPE_MGT &&
        frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_PROBE_REQ &&
        s->ap_state != Esp32_WLAN__STATE_ASSOCIATED &&
        s->ap_state != Esp32_WLAN__STATE_STA_ASSOCIATED &&
        s->ap_state != Esp32_WLAN__STATE_STA_DHCP) {
        int ch = (int)(s->probe_req_count % 13) + 1;
        s->probe_req_count++;
        if (s->channel != ch) {
            qemu_log_mask(LOG_ESP_SCAN, "esp-wifi-net: t=%lld scan channel %d -> %d\n",
                          (long long)qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
                          s->channel, ch);
        }
        s->channel = ch;
        /* One probe request per dwell: send this channel's beacons on every
         * probe, not only when the channel value changes. The first dwell
         * after boot starts on channel 1 already, so it has no change. */
        Esp32_WLAN_send_channel_beacons(s);
    }

    if(s->mode == Esp32_Mode_Station){
        for(int i=0;i<nb_aps;i++)
            if(access_points[i].channel==s->channel){
                ap_info=&access_points[i];
                break;
        }
    }

    s->ops->set_ack_status(s->opaque, true);
    if(frame->frame_control.type == IEEE80211_TYPE_MGT) {        
        switch(frame->frame_control.sub_type) {
            case IEEE80211_TYPE_MGT_SUBTYPE_BEACON:
                if(s->ap_state==Esp32_WLAN__STATE_NOT_AUTHENTICATED || s->ap_state==Esp32_WLAN__STATE_AUTHENTICATED) {
                    strncpy(ssid,(char *)frame->data_and_fcs+14,frame->data_and_fcs[13]);
                    if(DEBUG) printf("beacon from %s\n",ssid);
                    dummy_ap->ssid=ssid;
                    dummy_ap->channel = s->channel;
                    dummy_ap->sigstrength= -23;
                    memcpy(dummy_ap->mac_address,s->ap_macaddr,6) ;
                    memcpy(s->softap_macaddr,frame->bssid_address,6);
                    s->mode = Esp32_Mode_SoftAP;
                    s->ap_state=Esp32_WLAN__STATE_STA_NOT_AUTHENTICATED;
                    send_single_frame(s,frame,Esp32_WLAN_create_probe_request(dummy_ap));
                }
                break;
            case IEEE80211_TYPE_MGT_SUBTYPE_ACTION:    
                if(DEBUG) printf("action\n");
               /*
                * The access point uses the 802.11 frame
                * and sends a 802.3 frame into the network...
                * This packet is then understandable by
                * qemu-slirp
                *
                * If we ever want the access point to offer
                * some services, it can be added here!!
                */
                // ethernet header type
                ethernet_frame[12] = ((frame->frame_control.flags & 0x40) ? IEEE80211_ENCAPSULATED_PROTECTED : IEEE80211_ENCAPSULATED)| s->channel;
                ethernet_frame[13] = ((IEEE80211_TYPE_MGT << 4)|IEEE80211_TYPE_MGT_SUBTYPE_ACTION); 

                memcpy(&ethernet_frame[0], frame->destination_address, 6);
                memcpy(&ethernet_frame[6], s->macaddr, 6);

                // add packet content
                ethernet_frame_size = frame->frame_length -IEEE80211_HEADER_SIZE;

                if (ethernet_frame_size > sizeof(ethernet_frame)) {
                    ethernet_frame_size = sizeof(ethernet_frame);
                }
                memcpy(&ethernet_frame[14], &frame->data_and_fcs[0], ethernet_frame_size);
                // add size of ethernet header
                ethernet_frame_size += 14;
                /*
                * Send 802.3 frame
                */
                qemu_send_packet(qemu_get_queue(s->nic), ethernet_frame, ethernet_frame_size);
                 
                //if destination is not broadcast wait for ack 
                if(memcmp(&ethernet_frame[0],BROADCAST,6)){ 
                   s->ops->set_ack_status(s->opaque, false);
                   timer_mod(s->wait_ack_timer, getQemu_ns() + WAIT_ACK_TIMEOUT);
                   return;
                }
                break;
            case IEEE80211_TYPE_MGT_SUBTYPE_PROBE_RESP:
                ap_info=dummy_ap;
                strncpy(ssid,(char *)frame->data_and_fcs+14,frame->data_and_fcs[13]);
                if(DEBUG) printf("probe resp from %s\n",ssid);
                dummy_ap->ssid=ssid;
                s->ap_state=Esp32_WLAN__STATE_STA_NOT_AUTHENTICATED;
                send_single_frame(s,frame,Esp32_WLAN_create_deauthentication());
                send_single_frame(s,frame,Esp32_WLAN_create_authentication_request());
                break;
            case IEEE80211_TYPE_MGT_SUBTYPE_ASSOCIATION_RESP:
                if(DEBUG) printf("assoc resp\n");
                mac80211_frame *frame1=Esp32_WLAN_create_dhcp_discover(s);
                memcpy(frame1->bssid_address,BROADCAST,6);
                memcpy(frame1->source_address,frame->destination_address,6);
                memcpy(frame1->destination_address,frame->source_address,6);
                send_single_frame(s,0,frame1);
                s->ap_state=Esp32_WLAN__STATE_STA_DHCP;
                break;
            case IEEE80211_TYPE_MGT_SUBTYPE_DISASSOCIATION:
                DEBUG_PRINT_AP(("Received disassociation!\n"));
                send_single_frame(s,frame,Esp32_WLAN_create_disassociation());
                if (s->ap_state == Esp32_WLAN__STATE_ASSOCIATED || s->ap_state == Esp32_WLAN__STATE_STA_ASSOCIATED) {
                    s->ap_state = Esp32_WLAN__STATE_AUTHENTICATED;
                }
                break;
            case IEEE80211_TYPE_MGT_SUBTYPE_DEAUTHENTICATION:
                DEBUG_PRINT_AP(("Received deauthentication!\n"));
                //reply = Esp32_WLAN_create_authentication_response(ap_info);
                if (s->ap_state == Esp32_WLAN__STATE_AUTHENTICATED) {
                    s->ap_state = Esp32_WLAN__STATE_NOT_AUTHENTICATED;
                }
                break;
            case IEEE80211_TYPE_MGT_SUBTYPE_AUTHENTICATION:
                DEBUG_PRINT_AP(("Received authentication!\n"));
                if(frame->data_and_fcs[2]==2) { // response
                    send_single_frame(s,frame,Esp32_WLAN_create_association_request(dummy_ap));
                }
                break;
        }
        if(ap_info) {
            memcpy(s->ap_macaddr,ap_info->mac_address,6);
            switch(frame->frame_control.sub_type) {
                case IEEE80211_TYPE_MGT_SUBTYPE_PROBE_REQ:
                    DEBUG_PRINT_AP(("Received probe request!\n"));
                    WIFI_TRACE("probe request matched AP ssid=%s channel=%d",
                               ap_info->ssid, ap_info->channel);
                    reply = Esp32_WLAN_create_probe_response(ap_info,
                                                             getQemu_ns() / 1000);
                    break;
                case IEEE80211_TYPE_MGT_SUBTYPE_AUTHENTICATION:
                    DEBUG_PRINT_AP(("Received authentication req!\n"));
                    WIFI_TRACE("authentication request sequence=%u state=%u AP=%s",
                               frame->data_and_fcs[2], s->ap_state,
                               ap_info->ssid);
                    if(frame->data_and_fcs[2]==1) { // request
                        reply = Esp32_WLAN_create_authentication_response(ap_info);
                        if (s->ap_state == Esp32_WLAN__STATE_NOT_AUTHENTICATED) {
                            s->ap_state = Esp32_WLAN__STATE_AUTHENTICATED;
                            WIFI_TRACE("state transition: AUTHENTICATED");
                        }
                    } 
                break;
                case IEEE80211_TYPE_MGT_SUBTYPE_ASSOCIATION_REQ:
                    DEBUG_PRINT_AP(("Received association request!\n"));
                    WIFI_TRACE("association request state=%u AP=%s",
                               s->ap_state, ap_info->ssid);
                    reply = Esp32_WLAN_create_association_response(ap_info);
                    if (s->ap_state == Esp32_WLAN__STATE_AUTHENTICATED) {
                        s->ap_state = Esp32_WLAN__STATE_ASSOCIATED;
                        memcpy(s->associated_ap_macaddr,s->ap_macaddr,6);
                        WIFI_TRACE("state transition: ASSOCIATED AP=%02x:%02x:%02x:%02x:%02x:%02x",
                                   s->ap_macaddr[0], s->ap_macaddr[1],
                                   s->ap_macaddr[2], s->ap_macaddr[3],
                                   s->ap_macaddr[4], s->ap_macaddr[5]);
                    }
                    break;
            }
            if (reply) {
                reply->signal_strength=ap_info->sigstrength;
                memcpy(reply->destination_address, frame->source_address, 6);
                Esp32_WLAN_init_ap_frame(s, reply);
                Esp32_WLAN_insert_frame(s, reply);
            }
        }
    }
    if ((frame->frame_control.type == IEEE80211_TYPE_DATA) &&
        (frame->frame_control.sub_type == IEEE80211_TYPE_DATA_SUBTYPE_DATA)) {
        WIFI_TRACE("guest data TX len=%u channel=%d mode=%u state=%u",
                   frame->frame_length, s->channel, s->mode, s->ap_state);
        if(s->ap_state == Esp32_WLAN__STATE_STA_DHCP) {
            dhcp_request_t *req=(dhcp_request_t *)&frame->data_and_fcs[8];
            // check for a dhcp offer
            if(req->dhcp.bp_options[0]==0x35 && req->dhcp.bp_options[2]==0x2) {
                mac80211_frame *frame1=Esp32_WLAN_create_dhcp_request(s,req->dhcp.yiaddr);
                memcpy(frame1->bssid_address,BROADCAST,6);
                memcpy(frame1->source_address,s->ap_macaddr,6);
                memcpy(frame1->destination_address,frame->source_address,6);
                send_single_frame(s,0,frame1);
                //memcpy(s->ap_macaddr,(uint8_t[]){0x10,0x01,0x00,0xc4,0x0a,0x25},sizeof(s->ap_macaddr));
                //memcpy(s->associated_ap_macaddr,s->ap_macaddr,sizeof(s->ap_macaddr));
                memcpy(s->associated_ap_macaddr,s->macaddr,sizeof(s->macaddr));
                s->ap_state=Esp32_WLAN__STATE_STA_ASSOCIATED; 
                WIFI_TRACE("state transition: STA_ASSOCIATED DHCP address=%u.%u.%u.%u",
                           req->dhcp.yiaddr[0], req->dhcp.yiaddr[1],
                           req->dhcp.yiaddr[2], req->dhcp.yiaddr[3]);
                if(DEBUG) printf("Dhcp received addr %d.%d.%d.%d\n",req->dhcp.yiaddr[0],req->dhcp.yiaddr[1],req->dhcp.yiaddr[2],req->dhcp.yiaddr[3]);
            }
        } else if (s->ap_state == Esp32_WLAN__STATE_ASSOCIATED || s->ap_state == Esp32_WLAN__STATE_STA_ASSOCIATED) {
            /*
            * The access point uses the 802.11 frame
            * and sends a 802.3 frame into the network...
            * This packet is then understandable by
            * qemu-slirp
            *
            * If we ever want the access point to offer
            * some services, it can be added here!!
            */
            // ethernet header type
            ethernet_frame[12] = frame->data_and_fcs[6];
            ethernet_frame[13] = frame->data_and_fcs[7];

            /* Station-mode guest TX is ToDS: Ethernet source is the station,
             * and the original Ethernet destination is Addr3. */
            if (s->mode == Esp32_Mode_Station) {
                memcpy(&ethernet_frame[6], s->macaddr, 6);
            } else if (s->ap_state == Esp32_WLAN__STATE_ASSOCIATED) {
                memcpy(&ethernet_frame[6], s->ap_macaddr, 6);
            } else {
                memcpy(&ethernet_frame[6], s->macaddr, 6);
            }

            if (ethernet_frame[12] == 0x08 && ethernet_frame[13] == 0x06) {
                // for arp request, we use a broadcast
                memset(&ethernet_frame[0], 0xff, 6);
            } else if (s->mode == Esp32_Mode_Station) {
                memcpy(&ethernet_frame[0], frame->bssid_address, 6);
            } else {
                // otherwise we forward the packet to
                // where it really belongs
                memcpy(&ethernet_frame[0], frame->destination_address, 6);
            }

            // add packet content
            ethernet_frame_size = frame->frame_length - IEEE80211_HEADER_SIZE - 4 - 8;

            // for some reason, the packet is 22 bytes too small (??)
            ethernet_frame_size += 22;
            if (ethernet_frame_size > sizeof(ethernet_frame)) {
                ethernet_frame_size = sizeof(ethernet_frame);
            }
            memcpy(&ethernet_frame[14], &frame->data_and_fcs[8], ethernet_frame_size);
            // add size of ethernet header
            ethernet_frame_size += 14;
            /*
            * Send 802.3 frame
            */
            esp_wifi_trace_dhcp("guest TX NIC", ethernet_frame,
                                ethernet_frame_size);
            qemu_send_packet(qemu_get_queue(s->nic), ethernet_frame, ethernet_frame_size);
            WIFI_TRACE("forward guest data to NIC len=%lu ethertype=%02x%02x",
                       ethernet_frame_size, ethernet_frame[12],
                       ethernet_frame[13]);
        }
    }
    s->ops->tx_complete(s->opaque);
}
