#pragma once

#include "hw/sysbus.h"
#include "hw/hw.h"

#define TYPE_ESP32C3_GPIO "esp32c3.gpio"
#define ESP32C3_GPIO(obj) \
    OBJECT_CHECK(ESP32C3GPIOState, (obj), TYPE_ESP32C3_GPIO)
#define ESP32C3_GPIO_GET_CLASS(obj) \
    OBJECT_GET_CLASS(ESP32C3GPIOClass, (obj), TYPE_ESP32C3_GPIO)
#define ESP32C3_GPIO_CLASS(klass) \
    OBJECT_CLASS_CHECK(ESP32C3GPIOClass, (klass), TYPE_ESP32C3_GPIO)

#define ESP32C3_GPIO_PIN_COUNT 22
#define ESP32C3_GPIO_MASK ((1U << ESP32C3_GPIO_PIN_COUNT) - 1)

/* Bootstrap options for ESP32-C3 (4-bit). */
#define ESP32C3_STRAP_MODE_FLASH_BOOT 0x8   /* SPI Boot */
#define ESP32C3_STRAP_MODE_UART_BOOT  0x2   /* UART download mode */
#define ESP32C3_STRAP_MODE_USB_BOOT   0x0   /* USB download mode */

typedef struct ESP32C3GPIOState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    qemu_irq nmi_irq;

    uint32_t gpio_out;
    uint32_t gpio_enable;
    uint32_t gpio_in;
    uint32_t gpio_status;
    uint32_t strap_mode;
    uint32_t strap_reg;
    uint32_t gpio_pin[ESP32C3_GPIO_PIN_COUNT];
    uint32_t gpio_in_sel[256];
    uint32_t gpio_out_sel[ESP32C3_GPIO_PIN_COUNT];
} ESP32C3GPIOState;

typedef struct ESP32C3GPIOClass {
    SysBusDeviceClass parent_class;
} ESP32C3GPIOClass;
