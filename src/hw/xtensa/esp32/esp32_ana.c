#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "qemu/guest-random.h"
#include "qapi/error.h"
#include "hw/hw.h"
#include "hw/sysbus.h"
#include "hw/xtensa/esp32/esp32_ana.h"
#include "hw/xtensa/esp32/esp32_wifi.h"
#include "hw/qdev-properties.h"

#define DEBUG 0

static bool esp32_ana_wifi_trace_enabled(void)
{
    const char *value = g_getenv("ESP_WIFI_TRACE");

    return value && value[0] && strcmp(value, "0");
}

static uint64_t esp32_ana_read(void *opaque, hwaddr addr, unsigned int size)
{
    Esp32AnaState *s = ESP32_ANA(opaque);
    uint32_t r = s->mem[addr/4];
    switch(addr) {    
        case 0x04: 
          r= 0xFDFFFFFF;
          break;
        case 0x44:
        case 0x4C:
        case 0xC4: 
          r=0xFFFFFFFF;
          break;
    }
    if(DEBUG) printf("esp32_ana_read  0x%04lx= 0x%08x\n",(unsigned long) addr,r);

    return r;
}

static void esp32_ana_write(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned int size) {
    Esp32AnaState *s = ESP32_ANA(opaque);

    if(DEBUG) printf("esp32_ana_write 0x%04lx= 0x%08lx\n",(unsigned long) addr, (unsigned long) value);

    if(addr == 0xC4) {
        //printf("wifi channel:%x %x\n",(int)value, (int)~value);
        int v=value & 0xFF;
        if((v % 10) ==4 && s->wifi){
            s->wifi->net.channel=(v/10)-1;
            if (esp32_ana_wifi_trace_enabled()) {
                fprintf(stderr, "[esp32-wifi-hw] channel write value=0x%08x decoded=%d\n",
                        (uint32_t)value, s->wifi->net.channel);
                fflush(stderr);
            }
        } else if (esp32_ana_wifi_trace_enabled()) {
            fprintf(stderr, "[esp32-wifi-hw] analog channel write value=0x%08x ignored wifi_link=%p\n",
                    (uint32_t)value, (void *)s->wifi);
            fflush(stderr);
        }
    }
    s->mem[addr/4]=value;

}

static const MemoryRegionOps esp32_ana_ops = {
    .read =  esp32_ana_read,
    .write = esp32_ana_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32_ana_init(Object *obj)
{
    Esp32AnaState *s = ESP32_ANA(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &esp32_ana_ops, s,
                          TYPE_ESP32_ANA, 0x1000);
    sysbus_init_mmio(sbd, &s->iomem);
    memset(s->mem,0,sizeof(s->mem));
}


static Property esp32_ana_properties[] = {
    DEFINE_PROP_LINK("wifi", Esp32AnaState, wifi, TYPE_ESP32_WIFI,
                     Esp32WifiState *),
    DEFINE_PROP_END_OF_LIST(),
};

static void esp32_ana_class_init(ObjectClass *klass, void *data)
{
    device_class_set_props(DEVICE_CLASS(klass), esp32_ana_properties);
}

static const TypeInfo esp32_ana_info = {
    .name = TYPE_ESP32_ANA,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp32AnaState),
    .instance_init = esp32_ana_init,
    .class_init = esp32_ana_class_init,
};

static void esp32_ana_register_types(void)
{
    type_register_static(&esp32_ana_info);
}

type_init(esp32_ana_register_types)
