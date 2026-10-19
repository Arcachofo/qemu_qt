#pragma once

#include "hw/sysbus.h"
#include "hw/hw.h"

#define TYPE_ESP32S3_GPIO "esp32s3.gpio"
#define ESP32S3_GPIO(obj) \
    OBJECT_CHECK(ESP32S3GPIOState, (obj), TYPE_ESP32S3_GPIO)
#define ESP32S3_GPIO_GET_CLASS(obj) \
    OBJECT_GET_CLASS(ESP32S3GPIOClass, (obj), TYPE_ESP32S3_GPIO)
#define ESP32S3_GPIO_CLASS(klass) \
    OBJECT_CLASS_CHECK(ESP32S3GPIOClass, (klass), TYPE_ESP32S3_GPIO)

#define ESP32S3_GPIO_PIN_COUNT       49
#define ESP32S3_GPIO_REG_PIN_COUNT   54
#define ESP32S3_GPIO_BANK_COUNT       2
#define ESP32S3_GPIO_BANK1_MASK      ((1U << (ESP32S3_GPIO_PIN_COUNT - 32)) - 1)
#define ESP32S3_GPIO_BANK_MASK(bank) ((bank) ? ESP32S3_GPIO_BANK1_MASK : UINT32_MAX)

/* Bootstrap options for ESP32-S3 (4-bit). */
#define ESP32S3_STRAP_MODE_FLASH_BOOT 0x4

typedef struct ESP32S3GPIOState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq[ESP32S3_GPIO_BANK_COUNT];
    qemu_irq nmi_irq[ESP32S3_GPIO_BANK_COUNT];

    uint32_t gpio_out[ESP32S3_GPIO_BANK_COUNT];
    uint32_t gpio_enable[ESP32S3_GPIO_BANK_COUNT];
    uint32_t gpio_in[ESP32S3_GPIO_BANK_COUNT];
    uint32_t gpio_status[ESP32S3_GPIO_BANK_COUNT];
    uint32_t strap_mode;
    uint32_t gpio_pin[ESP32S3_GPIO_REG_PIN_COUNT];
    uint32_t gpio_in_sel[256];
    uint32_t gpio_out_sel[ESP32S3_GPIO_REG_PIN_COUNT];
} ESP32S3GPIOState;

typedef struct ESP32S3GPIOClass {
    SysBusDeviceClass parent_class;
} ESP32S3GPIOClass;
