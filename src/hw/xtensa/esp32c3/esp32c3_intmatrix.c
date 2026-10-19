/*
 * ESP32-C3 interrupt matrix.
 * Copyright (c) 2023 Espressif Systems (Shanghai) Co. Ltd.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "hw/riscv/esp32c3_intmatrix.h"
#include "target/riscv/esp_cpu.h"

#define INTMATRIX_DEBUG   0
#define INTMATRIX_WARNING 0

static bool esp32c3_source_level(ESP32C3IntMatrixState *s, int line)
{
    for (int source = 0; source < ESP32C3_INT_MATRIX_INPUTS; source++) {
        if (s->irq_map[source] == line && (s->irq_levels & BIT(source))) {
            return true;
        }
    }
    return false;
}

static bool esp32c3_line_enabled(ESP32C3IntMatrixState *s, int line)
{
    return line > 0 && (s->irq_enabled & BIT(line)) &&
           s->irq_prio[line] >= s->irq_thres &&
           esp32c3_source_level(s, line);
}

static void esp32c3_update_all_lines(ESP32C3IntMatrixState *s)
{
    int selected = 0;
    uint8_t selected_priority = 0;

    for (int line = 1; line <= ESP32C3_CPU_INT_COUNT; line++) {
        if (esp32c3_line_enabled(s, line) &&
            (!selected || s->irq_prio[line] > selected_priority)) {
            selected = line;
            selected_priority = s->irq_prio[line];
        }
    }

    for (int line = 1; line <= ESP32C3_CPU_INT_COUNT; line++) {
        if (line == selected) {
            qemu_irq_raise(s->out_irqs[line]);
        } else {
            qemu_irq_lower(s->out_irqs[line]);
        }
    }
}

static void esp32c3_update_line(ESP32C3IntMatrixState *s, int line)
{
    esp32c3_update_all_lines(s);
}

static void esp32c3_irq_handler(void *opaque, int source, int level)
{
    ESP32C3IntMatrixState *s = ESP32C3_INTMATRIX(opaque);
    bool old_level;

    assert(source < ESP32C3_INT_MATRIX_INPUTS);
    old_level = (s->irq_levels & BIT(source)) != 0;
    level = !!level;
    if (old_level == level) {
        return;
    }

    if (level) {
        s->irq_levels |= BIT(source);
    } else {
        s->irq_levels &= ~BIT(source);
    }
    esp32c3_update_line(s, s->irq_map[source]);
}

static uint64_t esp32c3_read(void *opaque, hwaddr addr, unsigned int size)
{
    ESP32C3IntMatrixState *s = ESP32C3_INTMATRIX(opaque);
    uint32_t index = addr / sizeof(uint32_t);

    if (index < ESP32C3_INT_MATRIX_INPUTS) {
        return s->irq_map[index];
    }
    if (index >= ESP32C3_INTMATRIX_IO_PRIO_START &&
        index < ESP32C3_INTMATRIX_IO_PRIO_END) {
        return s->irq_prio[index - ESP32C3_INTMATRIX_IO_PRIO_START + 1];
    }
    switch (index) {
    case ESP32C3_INTMATRIX_IO_THRESH_REG:
        return s->irq_thres;
    case ESP32C3_INTMATRIX_IO_ENABLE_REG:
        return s->irq_enabled;
    case ESP32C3_INTMATRIX_IO_TYPE_REG:
        return 0;
    default:
#if INTMATRIX_WARNING
        warn_report("[INTMATRIX] Unsupported read at 0x%08" HWADDR_PRIx, addr);
#endif
        return 0;
    }
}

static void esp32c3_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned int size)
{
    ESP32C3IntMatrixState *s = ESP32C3_INTMATRIX(opaque);
    uint32_t index = addr / sizeof(uint32_t);

    if (index < ESP32C3_INT_MATRIX_INPUTS) {
        int old_line = s->irq_map[index];
        int new_line = value & 0x1f;
        s->irq_map[index] = new_line;
#if INTMATRIX_DEBUG
        info_report("[INTMATRIX] source %u -> CPU line %u\n", index, new_line);
#endif
        if (old_line != new_line) {
            esp32c3_update_line(s, old_line);
            esp32c3_update_line(s, new_line);
        }
        return;
    }

    if (index >= ESP32C3_INTMATRIX_IO_PRIO_START &&
        index < ESP32C3_INTMATRIX_IO_PRIO_END) {
        int line = index - ESP32C3_INTMATRIX_IO_PRIO_START + 1;
        s->irq_prio[line] = value & 0xf;
        esp32c3_update_line(s, line);
        return;
    }

    switch (index) {
    case ESP32C3_INTMATRIX_IO_THRESH_REG:
        if (s->irq_thres != (value & 0xf)) {
            s->irq_thres = value & 0xf;
            esp32c3_update_all_lines(s);
        }
        break;
    case ESP32C3_INTMATRIX_IO_ENABLE_REG: {
        uint64_t changed = s->irq_enabled ^ value;
        s->irq_enabled = value;
        for (int line = 1; line <= ESP32C3_CPU_INT_COUNT; line++) {
            if (changed & BIT(line)) {
                esp32c3_update_line(s, line);
            }
        }
        break;
    }
    case ESP32C3_INTMATRIX_IO_TYPE_REG:
        if (value) {
#if INTMATRIX_WARNING
            warn_report("[INTMATRIX] Edge-triggered interrupts are not modeled");
#endif
        }
        break;
    default:
#if INTMATRIX_WARNING
        warn_report("[INTMATRIX] Unsupported write at 0x%08" HWADDR_PRIx, addr);
#endif
        break;
    }
}

static const MemoryRegionOps esp32c3_intmatrix_ops = {
    .read = esp32c3_read,
    .write = esp32c3_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32c3_reset_hold(Object *obj, ResetType type)
{
    ESP32C3IntMatrixState *s = ESP32C3_INTMATRIX(obj);

    memset(s->irq_map, 0, sizeof(s->irq_map));
    memset(s->irq_prio, 0, sizeof(s->irq_prio));
    s->irq_thres = 0;
    s->irq_enabled = 0;
    s->irq_trigger = 0;
    s->irq_pending = 0;
    s->irq_levels = 0;
    for (int line = 0; line <= ESP32C3_CPU_INT_COUNT; line++) {
        qemu_irq_lower(s->out_irqs[line]);
    }

    /* The C3 interrupt matrix controls delivery; allow machine external IRQs. */
    riscv_csr_write(&s->cpu->parent_obj.env, CSR_MIE, BIT(12) - 1);
}

static void esp32c3_realize(DeviceState *dev, Error **errp)
{
    esp32c3_reset_hold(OBJECT(dev), RESET_TYPE_COLD);
}

static void esp32c3_init(Object *obj)
{
    ESP32C3IntMatrixState *s = ESP32C3_INTMATRIX(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &esp32c3_intmatrix_ops, s,
                          TYPE_ESP32C3_INTMATRIX,
                          ESP32C3_INTMATRIX_IO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    qdev_init_gpio_in(DEVICE(s), esp32c3_irq_handler,
                      ESP32C3_INT_MATRIX_INPUTS);
    qdev_init_gpio_out_named(DEVICE(s), s->out_irqs,
                             ESP32C3_INT_MATRIX_OUTPUT_NAME,
                             ESP32C3_CPU_INT_COUNT + 1);
}

static Property esp32c3_properties[] = {
    DEFINE_PROP_LINK("cpu", ESP32C3IntMatrixState, cpu,
                     TYPE_ESP_RISCV_CPU, EspRISCVCPU *),
    DEFINE_PROP_END_OF_LIST(),
};

static void esp32c3_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    rc->phases.hold = esp32c3_reset_hold;
    dc->realize = esp32c3_realize;
    device_class_set_props(dc, esp32c3_properties);
}

static const TypeInfo esp32c3_intmatrix_info = {
    .name = TYPE_ESP32C3_INTMATRIX,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ESP32C3IntMatrixState),
    .instance_init = esp32c3_init,
    .class_init = esp32c3_class_init,
};

static void esp32c3_register_types(void)
{
    type_register_static(&esp32c3_intmatrix_info);
}

type_init(esp32c3_register_types)
