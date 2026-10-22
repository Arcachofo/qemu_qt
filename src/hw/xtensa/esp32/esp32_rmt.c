/*
 * ESP32 RMT controller
 *
 * Copyright (c) 2019 Espressif Systems (Shanghai) Co. Ltd.
 */

#include "qemu/osdep.h"
#include "system/simuliface.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "sysemu/sysemu.h"
#include "hw/hw.h"
#include "hw/sysbus.h"
#include "hw/registerfields.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "hw/ssi/ssi.h"
#include "hw/xtensa/esp32/esp32_rmt.h"

#define DEBUG 0

static void restart_timer(Esp32RmtState *s, int channel)
{
    timer_mod_anticipate_ns(&s->rmt_timer,
                            getQemu_ns() +
                            1250 * s->txlim[channel]);
}

static void send_data(Esp32RmtState *s, int channel)
{
    BusState *bus = BUS(s->rmt);
    BusChild *child = QTAILQ_FIRST(&bus->children);
    SSIPeripheral *slave = NULL;
    SSIPeripheralClass *ssc = NULL;

    if (child) {
        slave = SSI_PERIPHERAL(child->child);
        ssc = SSI_PERIPHERAL_GET_CLASS(slave);
    }

    if (s->int_raw & ((1 << (channel + 24)) | (1 << (channel * 3)))) {
        s->unsent_data = true;
        return;
    }
    s->unsent_data = false;

    int memsize = ((s->conf0[channel] >> 24) & 0xf) * 64;
    if (memsize <= 0 || memsize > ESP32_RMT_BUF_WORDS) {
        s->int_raw |= 1 << (channel * 3);
        s->conf1[channel] &= ~R_RMT_CHnCONF1_TX_START_MASK;
        if (s->int_en & (1 << (channel * 3))) {
            qemu_irq_raise(s->irq);
        }
        return;
    }

    int size = (s->apb_conf & R_RMT_APB_CONF_MEM_TX_WRAP_EN_MASK) ?
               memsize : ESP32_RMT_BUF_WORDS;

    for (int i = 0; i < s->txlim[channel]; i++) {
        int index = ((i + s->sent) % memsize + channel * 64) % size;
        uint32_t value = s->data[index];

        if (value == 0) {
            s->int_raw |= 1 << (channel * 3);
            s->int_raw &= ~(1 << (channel + 24));
            s->sent = 0;
            s->conf1[channel] &= ~R_RMT_CHnCONF1_TX_START_MASK;
            if (s->int_en & (1 << (channel * 3))) {
                qemu_irq_raise(s->irq);
            }
            return;
        }

        if (ssc) {
            ssc->transfer(slave, value);
        }
    }

    s->sent += s->txlim[channel];
    s->int_raw |= 1 << (channel + 24);
    if (s->int_en & (1 << (channel + 24))) {
        qemu_irq_raise(s->irq);
    }
    restart_timer(s, channel);
}

static void esp32_rmt_timer_cb(void *opaque)
{
    Esp32RmtState *s = ESP32_RMT(opaque);

    for (int i = 0; i < 8; i++) {
        if (s->conf1[i] & R_RMT_CHnCONF1_TX_START_MASK) {
            send_data(s, i);
        }
    }
}

static uint64_t esp32_rmt_read(void *opaque, hwaddr addr, unsigned int size)
{
    Esp32RmtState *s = ESP32_RMT(opaque);
    uint32_t value = 0;
    int channel = (addr - 32) / 8;

    switch (addr) {
    case A_RMT_CH0CONF0 ... (A_RMT_CH0CONF0 + 8 * 8) - 4:
        value = (addr & 0x4) ? s->conf1[channel] : s->conf0[channel];
        break;
    case A_RMT_INT_RAW:
        value = s->int_raw;
        break;
    case A_RMT_INT_ST:
        value = s->int_raw & s->int_en;
        break;
    case A_RMT_INT_ENA:
        value = s->int_en;
        break;
    case A_RMT_TX_LIM ... A_RMT_TX_LIM + 7 * 4:
        channel = (addr - A_RMT_TX_LIM) / 4;
        value = s->txlim[channel];
        break;
    case A_RMT_DATA ... A_RMT_DATA + (ESP32_RMT_BUF_WORDS - 1) * 4:
        value = s->data[(addr - A_RMT_DATA) / 4];
        break;
    case A_RMT_APB_CONF:
        value = s->apb_conf;
        break;
    default:
        break;
    }

    if (DEBUG) {
        printf("esp32_rmt_read 0x%04lx = 0x%08x\n",
               (unsigned long)addr, value);
    }
    return value;
}

static void esp32_rmt_write(void *opaque, hwaddr addr, uint64_t value,
                             unsigned int size)
{
    Esp32RmtState *s = ESP32_RMT(opaque);
    int channel;

    if (DEBUG) {
        printf("esp32_rmt_write 0x%04lx = 0x%08lx\n",
               (unsigned long)addr, (unsigned long)value);
    }

    switch (addr) {
    case A_RMT_CH0CONF0 ... (A_RMT_CH0CONF0 + 8 * 8) - 4:
        channel = (addr - 32) / 8;
        if ((addr & 0x4) == 0) {
            s->conf0[channel] = value;
        } else {
            s->conf1[channel] = value;
            if (value & R_RMT_CHnCONF1_MEM_RD_RST_MASK) {
                s->sent = 0;
            }
            if (value & R_RMT_CHnCONF1_TX_START_MASK) {
                restart_timer(s, channel);
            }
        }
        break;
    case A_RMT_TX_LIM ... A_RMT_TX_LIM + 7 * 4:
        channel = (addr - A_RMT_TX_LIM) / 4;
        s->txlim[channel] = value;
        break;
    case A_RMT_INT_ENA:
        s->int_en = value;
        break;
    case A_RMT_INT_CLR:
        s->int_raw &= ~value;
        if ((s->int_raw & s->int_en) == 0) {
            qemu_irq_lower(s->irq);
        }
        if (s->unsent_data) {
            esp32_rmt_timer_cb(s);
        }
        break;
    case A_RMT_DATA ... A_RMT_DATA + (ESP32_RMT_BUF_WORDS - 1) * 4:
        s->data[(addr - A_RMT_DATA) / 4] = value;
        break;
    case A_RMT_APB_CONF:
        s->apb_conf = value;
        break;
    default:
        break;
    }
}

static const MemoryRegionOps esp32_rmt_ops = {
    .read = esp32_rmt_read,
    .write = esp32_rmt_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32_rmt_reset(DeviceState *dev)
{
    Esp32RmtState *s = ESP32_RMT(dev);

    s->int_raw = 0;
    s->sent = 0;
    s->int_en = 0;
    s->unsent_data = false;
    qemu_irq_lower(s->irq);
    timer_del(&s->rmt_timer);
    for (int i = 0; i < 8; i++) {
        s->conf0[i] = 0;
        s->conf1[i] = 0;
        s->txlim[i] = 0;
    }
}

static void esp32_rmt_realize(DeviceState *dev, Error **errp)
{
}

static void esp32_rmt_init(Object *obj)
{
    Esp32RmtState *s = ESP32_RMT(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &esp32_rmt_ops, s,
                          TYPE_ESP32_RMT, 0x1000);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    timer_init_ns(&s->rmt_timer, QEMU_CLOCK_VIRTUAL,
                  esp32_rmt_timer_cb, s);
    s->rmt = ssi_create_bus(DEVICE(s), "rmt");
}

static Property esp32_rmt_properties[] = {
    DEFINE_PROP_END_OF_LIST(),
};

static void esp32_rmt_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, esp32_rmt_reset);
    dc->realize = esp32_rmt_realize;
    device_class_set_props(dc, esp32_rmt_properties);
}

static const TypeInfo esp32_rmt_info = {
    .name = TYPE_ESP32_RMT,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp32RmtState),
    .instance_init = esp32_rmt_init,
    .class_init = esp32_rmt_class_init,
};

static void esp32_rmt_register_types(void)
{
    type_register_static(&esp32_rmt_info);
}

type_init(esp32_rmt_register_types)
