#include "qemu/osdep.h"
#include "hw/sysbus.h"
#include "hw/xtensa/esp32/esp32_fe.h"

static uint64_t esp32_fe_read(void *opaque, hwaddr addr, unsigned int size)
{
    Esp32FeState *s = ESP32_FE(opaque);

    switch (addr) {
    case 0x174:
    case 0x7c:
        return UINT32_MAX;
    default:
        return s->mem[addr / 4];
    }
}

static void esp32_fe_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned int size)
{
    Esp32FeState *s = ESP32_FE(opaque);
    s->mem[addr / 4] = value;
}

static const MemoryRegionOps esp32_fe_ops = {
    .read = esp32_fe_read,
    .write = esp32_fe_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32_fe_init(Object *obj)
{
    Esp32FeState *s = ESP32_FE(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &esp32_fe_ops, s,
                          TYPE_ESP32_FE, 0x1000);
    sysbus_init_mmio(sbd, &s->iomem);
    memset(s->mem, 0, sizeof(s->mem));
}

static const TypeInfo esp32_fe_info = {
    .name = TYPE_ESP32_FE,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp32FeState),
    .instance_init = esp32_fe_init,
};

static void esp32_fe_register_types(void)
{
    type_register_static(&esp32_fe_info);
}

type_init(esp32_fe_register_types)
