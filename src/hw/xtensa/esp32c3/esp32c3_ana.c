#include "qemu/osdep.h"
#include "hw/hw.h"
#include "hw/sysbus.h"
#include "hw/xtensa/esp32c3/esp32c3_ana.h"
#include "hw/qdev-properties.h"

#define ESP32C3_ANA_DIAGNOSTICS 0

#if ESP32C3_ANA_DIAGNOSTICS
static uint32_t esp32c3_ana_mmio_reads[0x200 / sizeof(uint32_t)];
static uint32_t esp32c3_ana_mmio_writes[0x200 / sizeof(uint32_t)];
#endif

static void esp32c3_ana_trace_mmio(hwaddr addr, bool is_write,
                                    unsigned int size, uint64_t value)
{
#if ESP32C3_ANA_DIAGNOSTICS
    uint32_t *counts = is_write ? esp32c3_ana_mmio_writes :
                                  esp32c3_ana_mmio_reads;
    size_t slot = addr / sizeof(uint32_t);
    uint32_t count = __atomic_add_fetch(&counts[slot], 1, __ATOMIC_RELAXED);

    if (count <= 4 || (count & (count - 1)) == 0) {
        fprintf(stderr,
                "esp32c3-ana-mmio: %s addr=0x%03" PRIx64
                " size=%u value=0x%08" PRIx64 " count=%u\n",
                is_write ? "write" : "read", (uint64_t)addr, size,
                value, count);
        fflush(stderr);
    }
#else
    (void)addr;
    (void)is_write;
    (void)size;
    (void)value;
#endif
}

static uint64_t esp32c3_ana_read(void *opaque, hwaddr addr, unsigned int size)
{
    Esp32C3AnaState *s = ESP32C3_ANA(opaque);
    uint32_t r;

    if (addr >= 0x200 || (addr & 3) || size != 4) {
        return 0;
    }

    r = s->mem[addr / 4];
    switch(addr) {    
        case 0x00:
        case 0x48:
          r= 0x00FFFFFF;  
          break;  
        case 0x50:
          r=0x07000000 | s->mem[addr/4];
          break;   
        case 0x04: 
          r= 0xFDFFFFFF;
          break;
        case 0x44:
        case 0x4C:
        case 0xC4: 
          r=0xFFFFFFFF;  
          break;
    }
    esp32c3_ana_trace_mmio(addr, false, size, r);
    return r;
}

static void esp32c3_ana_write(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned int size) {
    Esp32C3AnaState *s = ESP32C3_ANA(opaque);

    if (addr >= 0x200 || (addr & 3) || size != 4) {
        return;
    }

    if (addr == 0x150 && s->wifi) {
        unsigned int encoded_channel = (value & 0x0ff00000) >> 20;

        if (encoded_channel >= 12 && encoded_channel <= 77 &&
            (encoded_channel - 7) % 5 == 0) {
            esp32c3_wifi_set_channel(s->wifi, (encoded_channel - 7) / 5);
        }
    }

    esp32c3_ana_trace_mmio(addr, true, size, value);
    s->mem[addr / 4] = value;
}

static void esp32c3_ana_reset(DeviceState *dev)
{
    Esp32C3AnaState *s = ESP32C3_ANA(dev);

    memset(s->mem, 0, sizeof(s->mem));
}

static const MemoryRegionOps esp32c3_ana_ops = {
    .read =  esp32c3_ana_read,
    .write = esp32c3_ana_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32c3_ana_init(Object *obj)
{
    Esp32C3AnaState *s = ESP32C3_ANA(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &esp32c3_ana_ops, s,
                          TYPE_ESP32C3_ANA, 0x200);
    sysbus_init_mmio(sbd, &s->iomem);
    memset(s->mem,0,sizeof(s->mem));
}


static Property esp32c3_ana_properties[] = {
    DEFINE_PROP_LINK("wifi", Esp32C3AnaState, wifi, TYPE_ESP32C3_WIFI,
                     Esp32C3WifiState *),
    DEFINE_PROP_END_OF_LIST(),
};

static void esp32c3_ana_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, esp32c3_ana_reset);
    device_class_set_props(dc, esp32c3_ana_properties);
}

static const TypeInfo esp32c3_ana_info = {
    .name = TYPE_ESP32C3_ANA,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp32C3AnaState),
    .instance_init = esp32c3_ana_init,
    .class_init = esp32c3_ana_class_init,
};

static void esp32c3_ana_register_types(void)
{
    type_register_static(&esp32c3_ana_info);
}

type_init(esp32c3_ana_register_types)
