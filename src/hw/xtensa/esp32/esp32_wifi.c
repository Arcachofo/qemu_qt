#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "qemu/guest-random.h"
#include "qapi/error.h"
#include "sysemu/sysemu.h"
#include "hw/hw.h"
#include "hw/irq.h"
#include "hw/sysbus.h"
#include "hw/xtensa/esp32/esp32_wifi.h"
#include "exec/address-spaces.h"
#include "hw/xtensa/esp32/esp32_wlan.h"
#include "hw/xtensa/esp32/esp32_phya.h"
#include "hw/qdev-properties.h"
#include "system/simuliface.h"

#define DEBUG 0

static bool esp32_wifi_trace_enabled(void)
{
    // I'm hacking it here bcos I'm too lazy to set an env var
    return false;
}

#define WIFI_TRACE(...) do { \
    if (esp32_wifi_trace_enabled()) { \
        fprintf(stderr, "[esp32-wifi-hw] "); \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
        fflush(stderr); \
    } \
} while (0)

/* Decode Ethernet/SNAP, IPv4, UDP and DHCP headers without logging payloads. */
static void esp32_wifi_trace_frame(const char *direction,
                                  const mac80211_frame *frame, int length,
                                  int channel)
{
    const uint8_t *llc;
    const uint8_t *ip;
    const uint8_t *udp;
    const uint8_t *bootp;
    size_t llc_length;
    size_t ip_available;
    size_t ip_header_length;
    size_t ip_total_length;
    size_t udp_length;
    uint16_t ethertype;
    uint16_t source_port;
    uint16_t dest_port;
    uint32_t xid;
    int dhcp_message_type = -1;

    if (!esp32_wifi_trace_enabled()) {
        return;
    }

    WIFI_TRACE("%s frame type=%u subtype=%u flags=0x%02x len=%d channel=%d",
               direction, (unsigned)frame->frame_control.type,
               (unsigned)frame->frame_control.sub_type,
               (unsigned)frame->frame_control.flags, length, channel);

    WIFI_TRACE("%s addr1=%02x:%02x:%02x:%02x:%02x:%02x addr2=%02x:%02x:%02x:%02x:%02x:%02x addr3=%02x:%02x:%02x:%02x:%02x:%02x",
               direction,
               frame->destination_address[0], frame->destination_address[1],
               frame->destination_address[2], frame->destination_address[3],
               frame->destination_address[4], frame->destination_address[5],
               frame->source_address[0], frame->source_address[1],
               frame->source_address[2], frame->source_address[3],
               frame->source_address[4], frame->source_address[5],
               frame->bssid_address[0], frame->bssid_address[1],
               frame->bssid_address[2], frame->bssid_address[3],
               frame->bssid_address[4], frame->bssid_address[5]);

    if (frame->frame_control.type == IEEE80211_TYPE_MGT &&
        frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_AUTHENTICATION &&
        length >= IEEE80211_HEADER_SIZE + 6 + 4) {
        const uint8_t *body = frame->data_and_fcs;

        WIFI_TRACE("%s authentication algorithm=%u sequence=%u status=%u",
                   direction, (unsigned)(body[0] | (body[1] << 8)),
                   (unsigned)(body[2] | (body[3] << 8)),
                   (unsigned)(body[4] | (body[5] << 8)));
        return;
    }

    if (frame->frame_control.type == IEEE80211_TYPE_MGT &&
        frame->frame_control.sub_type == IEEE80211_TYPE_MGT_SUBTYPE_ASSOCIATION_RESP &&
        length >= IEEE80211_HEADER_SIZE + 6 + 4) {
        const uint8_t *body = frame->data_and_fcs;
        size_t body_length = length - IEEE80211_HEADER_SIZE - 4;

        WIFI_TRACE("%s association response capability=0x%04x status=%u aid=0x%04x",
                   direction,
                   (unsigned)(body[0] | (body[1] << 8)),
                   (unsigned)(body[2] | (body[3] << 8)),
                   (unsigned)(body[4] | (body[5] << 8)));
        for (size_t offset = 6; offset + 2 <= body_length;) {
            uint8_t element_id = body[offset++];
            uint8_t element_length = body[offset++];

            if (element_length > body_length - offset) {
                WIFI_TRACE("%s association response IE %u truncated len=%u available=%zu",
                           direction, element_id, element_length,
                           body_length - offset);
                break;
            }
            WIFI_TRACE("%s association response IE id=%u len=%u",
                       direction, element_id, element_length);
            offset += element_length;
        }
        return;
    }

    if (frame->frame_control.type != IEEE80211_TYPE_DATA ||
        frame->frame_control.sub_type != IEEE80211_TYPE_DATA_SUBTYPE_DATA ||
        length < IEEE80211_HEADER_SIZE + 8 + 20 + 8 + 4) {
        return;
    }

    llc = frame->data_and_fcs;
    llc_length = length - IEEE80211_HEADER_SIZE - 4; /* Exclude FCS. */
    if (llc_length < 8 || memcmp(llc, (uint8_t[]){0xaa, 0xaa, 0x03, 0, 0, 0}, 6)) {
        WIFI_TRACE("%s data frame has no RFC1042 LLC/SNAP header", direction);
        return;
    }

    ethertype = ((uint16_t)llc[6] << 8) | llc[7];
    WIFI_TRACE("%s LLC ethertype=0x%04x", direction, ethertype);
    if (ethertype != 0x0800 || llc_length < 8 + 20) {
        return;
    }

    ip = llc + 8;
    ip_header_length = (ip[0] & 0x0f) * 4;
    ip_total_length = ((size_t)ip[2] << 8) | ip[3];
    ip_available = llc_length - 8;
    if ((ip[0] >> 4) != 4 || ip_header_length < 20 ||
        ip_header_length > ip_available || ip_total_length < ip_header_length ||
        ip_total_length > ip_available || ip[9] != 17 ||
        ip_total_length - ip_header_length < 8) {
        WIFI_TRACE("%s IPv4 header invalid/truncated available=%zu total=%zu ihl=%zu proto=%u",
                   direction, ip_available, ip_total_length,
                   ip_header_length, ip[9]);
        return;
    }

    udp = ip + ip_header_length;
    source_port = ((uint16_t)udp[0] << 8) | udp[1];
    dest_port = ((uint16_t)udp[2] << 8) | udp[3];
    udp_length = ((size_t)udp[4] << 8) | udp[5];
    WIFI_TRACE("%s IPv4/UDP src=%u.%u.%u.%u:%u dst=%u.%u.%u.%u:%u ip_len=%zu udp_len=%zu",
               direction, ip[12], ip[13], ip[14], ip[15], source_port,
               ip[16], ip[17], ip[18], ip[19], dest_port,
               ip_total_length, udp_length);

    if ((source_port != 67 && source_port != 68) ||
        (dest_port != 67 && dest_port != 68) || udp_length < 8 + 240 ||
        udp_length > ip_total_length - ip_header_length) {
        return;
    }

    bootp = udp + 8;
    xid = ((uint32_t)bootp[4] << 24) | ((uint32_t)bootp[5] << 16) |
          ((uint32_t)bootp[6] << 8) | bootp[7];
    for (size_t offset = 8 + 240; offset < udp_length;) {
        uint8_t option = udp[offset++];
        uint8_t option_length;

        if (option == 0) {
            continue;
        }
        if (option == 255 || offset >= udp_length) {
            break;
        }
        option_length = udp[offset++];
        if (option_length > udp_length - offset) {
            break;
        }
        if (option == 53 && option_length == 1) {
            dhcp_message_type = udp[offset];
            break;
        }
        offset += option_length;
    }

    WIFI_TRACE("%s DHCP type=%d xid=0x%08x yiaddr=%u.%u.%u.%u",
               direction, dhcp_message_type, xid,
               bootp[16], bootp[17], bootp[18], bootp[19]);
}

static uint64_t esp32_wifi_read(void *opaque, hwaddr addr, unsigned int size)
{
    
    Esp32WifiState *s = ESP32_WIFI(opaque);
    uint32_t r = s->mem[addr/4];
    
    switch(addr) {
        case A_WIFI_DMA_IN_STATUS:
            r=0;
            break;
        case A_WIFI_DMA_INT_STATUS:
        case A_WIFI_DMA_INT_CLR:
            r=s->raw_interrupt;
            break;
        case A_WIFI_STATUS:
        case A_WIFI_DMA_OUT_STATUS:
            r=1;
            break;           
    }

    if(DEBUG) printf("esp32_wifi_read  0x%04lx= 0x%08x\n",(unsigned long) addr,r);

    return r;
}
static void set_interrupt(Esp32WifiState *s,int e) {
    s->raw_interrupt |= e;
    qemu_set_irq(s->irq, 1);
    WIFI_TRACE("IRQ assert bits=0x%08x raw=0x%08x", e, s->raw_interrupt);
}

static void esp32_wifi_tx_complete(void *opaque){
    Esp32WifiState *s = opaque;
    s->raw_interrupt |= 0x80;
    qemu_set_irq(s->irq, 1);
    WIFI_TRACE("TX completion IRQ raw=0x%08x", s->raw_interrupt);
}

static void esp32_wifi_write(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned int size) {
    Esp32WifiState *s = ESP32_WIFI(opaque);
    if(DEBUG) printf("esp32_wifi_write 0x%04lx= 0x%08lx\n",(unsigned long) addr, (unsigned long) value);

    switch (addr) {
        case A_WIFI_DMA_INLINK:
            s->dma_inlink_address = value;
            WIFI_TRACE("RX DMA link set address=0x%08x", s->dma_inlink_address);
            break;
        case A_WIFI_DMA_INT_CLR:
            s->raw_interrupt &= ~value;
            if(s->raw_interrupt==0)
                qemu_set_irq(s->irq, 0);
            WIFI_TRACE("IRQ clear bits=0x%08x raw=0x%08x",
                       (uint32_t)value, s->raw_interrupt);
            break;
        case A_WIFI_DMA_OUTLINK:
            if (value & 0xc0000000) {                        
                // do a DMA transfer to the hardware from esp32 memory
                mac80211_frame frame;
                dma_list_item item;
                unsigned memaddr = (0x3ff00000 | (value & 0xfffff));
                address_space_read(&address_space_memory, memaddr,
                            MEMTXATTRS_UNSPECIFIED, &item, 12);
                address_space_read(&address_space_memory, item.address,
                            MEMTXATTRS_UNSPECIFIED, &frame, item.length);
                WIFI_TRACE("TX DMA start link=0x%08x desc=0x%08x data=0x%08x len=%u",
                           (uint32_t)value, memaddr, item.address, item.length);
                // frame from esp32 to ap
                frame.frame_length=item.length;
                frame.next_frame=0;
                esp32_wifi_trace_frame("guest TX", &frame, item.length,
                                       s->net.channel);
                WIFI_TRACE("TX frame type=%u subtype=%u channel=%d len=%u",
                           frame.frame_control.type,
                           frame.frame_control.sub_type,
                           s->net.channel, frame.frame_length);
                esp_wifi_net_handle_frame(&s->net, &frame);
            }
    }
    s->mem[addr/4]=value;
}

static int match_mac_address(uint8_t *a1,uint8_t *a2) {
    if(!memcmp(a1,a2,6)) return 1;
    if(!memcmp(a1,BROADCAST,6)) return 1;
    return 0;
}
// frame from ap to esp32
static bool esp32_wifi_receive_frame(void *opaque, mac80211_frame *frame,
                                    int length, int signal_strength) {
    Esp32WifiState *s = opaque;
    if(s->dma_inlink_address==0) {
        esp32_wifi_trace_frame("RX no descriptor", frame, length,
                               s->net.channel);
        WIFI_TRACE("RX drop: no guest RX descriptor frame type=%u subtype=%u len=%d",
                   frame->frame_control.type, frame->frame_control.sub_type,
                   length);
        return false;
    }
    esp32_wifi_trace_frame("RX", frame, length, s->net.channel);
    WIFI_TRACE("RX DMA frame type=%u subtype=%u len=%d channel=%d descriptor=0x%08x",
               frame->frame_control.type, frame->frame_control.sub_type,
               length, s->net.channel, s->dma_inlink_address);
    uint8_t header[sizeof(wifi_pkt_rx_ctrl_t)+length];
    memset(header,0,sizeof(header));
    wifi_pkt_rx_ctrl_t *pkt=(wifi_pkt_rx_ctrl_t *)header;
    *pkt=(wifi_pkt_rx_ctrl_t){
        .rssi=(signal_strength+(rand()%10)+96),
        .rate=11,
        .sig_len=length,
        .sig_len_copy=length,
        .legacy_length=length,
        .noise_floor=-97,
        .channel=s->net.channel,
        .timestamp=(getQemu_ns()/1000),
    };
    // These 4 bits are set if the mac addresses previously stored at 0x40 and 0x48
    // match the destination or bssid addresses in the frame
    if(match_mac_address(frame->destination_address,(uint8_t *)s->mem+0x40)) 
        pkt->damatch0=1;
    if(match_mac_address(frame->destination_address,(uint8_t *)s->mem+0x48)) 
        pkt->damatch1=1;
    if(match_mac_address(frame->bssid_address,(uint8_t *)s->mem+0x40)) 
        pkt->bssidmatch0=1;
    if(match_mac_address(frame->bssid_address,(uint8_t *)s->mem+0x48)) 
        pkt->bssidmatch1=1;
    WIFI_TRACE("RX filters da0=%u da1=%u bssid0=%u bssid1=%u",
               (unsigned)pkt->damatch0, (unsigned)pkt->damatch1,
               (unsigned)pkt->bssidmatch0, (unsigned)pkt->bssidmatch1);
    //printf("...%x %x\n",header[3],frame->destination_address[0]);

    memcpy(header+sizeof(wifi_pkt_rx_ctrl_t),frame,length);
    length+=sizeof(wifi_pkt_rx_ctrl_t);
    // do a DMA transfer from the hardware to esp32 memory
    dma_list_item item;
    address_space_read(&address_space_memory, s->dma_inlink_address, MEMTXATTRS_UNSPECIFIED, &item, 12);
    WIFI_TRACE("RX DMA descriptor buffer=0x%08x capacity=%u next=0x%08x",
               item.address, item.size, item.next);
    address_space_write(&address_space_memory, item.address, MEMTXATTRS_UNSPECIFIED, header, length);
    item.length=length;
    item.eof=1;
    address_space_write(&address_space_memory, s->dma_inlink_address, MEMTXATTRS_UNSPECIFIED,&item,4);
    s->dma_inlink_address=item.next;
    set_interrupt(s,0x1000024);
    WIFI_TRACE("RX DMA complete wire_bytes=%d dma_bytes=%d next=0x%08x",
               length - (int)sizeof(wifi_pkt_rx_ctrl_t), length, item.next);
    return true;
}

static void esp32_wifi_set_ack_status(void *opaque, bool ack)
{
    Esp32WifiState *s = opaque;

    if (s->phya) {
        esp32_phya_set_packet_status(s->phya,
                                    ack ? ESP32_PHYA_ACK : ESP32_PHYA_NACK);
    }
}

static const EspWifiNetOps esp32_wifi_net_ops = {
    .receive_frame = esp32_wifi_receive_frame,
    .tx_complete = esp32_wifi_tx_complete,
    .set_ack_status = esp32_wifi_set_ack_status,
};

static const MemoryRegionOps esp32_wifi_ops = {
    .read =  esp32_wifi_read,
    .write = esp32_wifi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32_wifi_reset(DeviceState *dev)
{
    Esp32WifiState *s = ESP32_WIFI(dev);

    s->dma_inlink_address=0;
    memset(s->mem,0,sizeof(s->mem));
    esp_wifi_net_reset(&s->net);
}

static void esp32_wifi_realize(DeviceState *dev, Error **errp)
{
    Esp32WifiState *s = ESP32_WIFI(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);
    s->dma_inlink_address=0;

    memory_region_init_io(&s->iomem, OBJECT(dev), &esp32_wifi_ops, s,
                          TYPE_ESP32_WIFI, 0x1000);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    memset(s->mem,0,sizeof(s->mem));
    esp_wifi_net_init(&s->net, dev, &s->conf, &esp32_wifi_net_ops, s);
    WIFI_TRACE("ESP32 Wi-Fi MMIO initialized; channel=%d", s->net.channel);
    
}

static void esp32_wifi_unrealize(DeviceState *dev)
{
    Esp32WifiState *s = ESP32_WIFI(dev);

    esp_wifi_net_cleanup(&s->net);
}

static Property esp32_wifi_properties[] = {
    DEFINE_NIC_PROPERTIES(Esp32WifiState, conf),
    DEFINE_PROP_LINK("phya", Esp32WifiState, phya, TYPE_ESP32_PHYA,
                     Esp32PhyaState *),
    DEFINE_PROP_END_OF_LIST(),
};

static void esp32_wifi_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = esp32_wifi_realize;
    dc->unrealize = esp32_wifi_unrealize;
    device_class_set_legacy_reset(dc, esp32_wifi_reset);
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
    dc->desc = "Esp32 WiFi";
    device_class_set_props(dc, esp32_wifi_properties);
}


static const TypeInfo esp32_wifi_info = {
    .name = TYPE_ESP32_WIFI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp32WifiState),
    .class_init    = esp32_wifi_class_init,
};

static void esp32_wifi_register_types(void)
{
    type_register_static(&esp32_wifi_info);
}

type_init(esp32_wifi_register_types)
