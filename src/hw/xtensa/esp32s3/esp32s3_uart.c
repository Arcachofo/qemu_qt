/*
 * ESP32S3 UART emulation
 *
 * Copyright (c) 2023 Espressif Systems (Shanghai) Co. Ltd.
 *
 * This implementation overrides the ESP32 UARt one, check it out first.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "sysemu/sysemu.h"
#include "hw/sysbus.h"
#include "hw/irq.h"
#include "hw/xtensa/esp32s3/esp32s3_uart.h"
#include "hw/xtensa/esp32s3/esp32s3_rtc_cntl.h"
#include "system/simuliface.h"

#define ESP32_UART_AUTOBAUD A_UART_AUTOBAUD
#define ESP32_UART_CONF1    A_UART_CONF1

/* Source clock frequencies, from the ESP-IDF S3 clk_tree_defs.h */
#define ESP32S3_UART_XTAL_HZ     40000000U
#define ESP32S3_UART_RC_FAST_HZ  17500000U

/* Reset value of UART_CLK_CONF: SCLK_SEL=XTAL(3), SCLK_DIV_NUM=1, enables set */
#define ESP32S3_UART_CLK_CONF_RESET \
    (FIELD_DP32(0, ESP32S3_UART_CLK_CONF, SCLK_SEL, 3) | \
     FIELD_DP32(0, ESP32S3_UART_CLK_CONF, SCLK_DIV_NUM, 1) | \
     FIELD_DP32(0, ESP32S3_UART_CLK_CONF, SCLK_EN, 1) | \
     FIELD_DP32(0, ESP32S3_UART_CLK_CONF, TX_SCLK_EN, 1) | \
     FIELD_DP32(0, ESP32S3_UART_CLK_CONF, RX_SCLK_EN, 1))

/* Reference clock from UART_CLK_CONF. Fractional divider is
 * (SCLK_DIV_NUM + 1) + SCLK_DIV_A / SCLK_DIV_B (B = 0: integer only). */
static void esp32s3_uart_get_ref_clk(ESP32UARTState *uart, ESP32UARTRefClk *ref)
{
    ESP32S3UARTState *s = ESP32S3_UART(uart);
    uint32_t sel = FIELD_EX32(s->clk_conf, ESP32S3_UART_CLK_CONF, SCLK_SEL);
    uint32_t div_num = FIELD_EX32(s->clk_conf, ESP32S3_UART_CLK_CONF, SCLK_DIV_NUM) + 1;
    uint32_t div_a = FIELD_EX32(s->clk_conf, ESP32S3_UART_CLK_CONF, SCLK_DIV_A);
    uint32_t div_b = FIELD_EX32(s->clk_conf, ESP32S3_UART_CLK_CONF, SCLK_DIV_B);

    switch (sel) {
    case 2:
        ref->src_hz = ESP32S3_UART_RC_FAST_HZ;
        break;
    case 3:
        ref->src_hz = ESP32S3_UART_XTAL_HZ;
        break;
    default:
        /* 0 and 1: APB, as the ESP-IDF uart_ll_get_sclk() default */
        ref->src_hz = simuGetApbFreq();
        break;
    }

    if (div_b) {
        ref->div_num = div_num * div_b + div_a;
        ref->div_den = div_b;
    } else {
        ref->div_num = div_num;
        ref->div_den = 1;
    }
}

static void esp32s3_uart_reset(DeviceState *dev)
{
    ESP32S3UARTClass *class = ESP32S3_UART_GET_CLASS(dev);
    ESP32S3UARTState *s = ESP32S3_UART(dev);

    class->parent_reset(dev);
    /* CONF0 bit 27 is AUTOBAUD_EN on the S3 (reset 0), not TICK_REF_ALWAYS_ON */
    s->parent.reg[R_UART_CONF0] &= ~(1U << 27);
    s->parent.use_apb = 0;
    s->clk_conf = ESP32S3_UART_CLK_CONF_RESET;
    /* Hardware reset rate is XTAL/2 with CLKDIV 694 (28818 baud); the parent
     * reset assumes 115200, so sync the cache without a SimulIDE write. */
    esp32_uart_sync_baud(&s->parent);
}

static uint64_t esp32s3_uart_read(void *opaque, hwaddr addr, unsigned int size)
{
    ESP32S3UARTClass *class = ESP32S3_UART_GET_CLASS(opaque);
    ESP32S3UARTState *s = ESP32S3_UART(opaque);
    uint32_t r = 0;

    switch (addr)
    {
    case A_ESP32S3_UART_CONF1:
        /* Return the mirrored conf1 */
        r = s->conf1;
        break;

    case A_ESP32S3_UART_CLK_CONF:
        r = s->clk_conf;
        break;

    default:
        r = class->parent_uart_read(opaque, addr, size);
        break;
    }

    return r;
}

static void esp32s3_uart_write(void *opaque, hwaddr addr,
                       uint64_t value, unsigned int size)
{
    ESP32S3UARTClass *class = ESP32S3_UART_GET_CLASS(opaque);
    ESP32S3UARTState *s = ESP32S3_UART(opaque);
    uint32_t autobaud = 0;

    /* UART_RXD_CNT_REG register is not at the same address on the ESP32 and ESP32-S3, so make the
     * the translation here. */
    switch (addr) {

        case A_ESP32S3_UART_CONF0:
            /* On the S3, AUTOBAUD is part of CONF0 register, but on the ESP32, it has its own
             * register, poke that register instead */
            autobaud = FIELD_EX32(value, ESP32S3_UART_CONF0, AUTOBAUD_EN) ? 1 : 0;
            class->parent_uart_write(opaque, ESP32_UART_AUTOBAUD, autobaud, sizeof(uint32_t));
            class->parent_uart_write(opaque, addr, value, size);
            break;

        case A_ESP32S3_UART_MEM_CONF:
            s->parent.rx_tout_thres = FIELD_EX32(value, ESP32S3_UART_MEM_CONF, RX_TOUT_THRHD);
            break;

        case A_ESP32S3_UART_CLK_CONF:
            s->clk_conf = (uint32_t)value;
            esp32_uart_update_baud(&s->parent);
            break;

        case A_ESP32S3_UART_CONF1:
            /* Store the value in our own mirror as the application may read it back */
            s->conf1 = value;

            /* Write the protected members of the parent's structure */
            s->parent.rx_tout_ena = FIELD_EX32(value, ESP32S3_UART_CONF1, RX_TOUT_EN);
            s->parent.tx_empty_threshold = FIELD_EX32(value, ESP32S3_UART_CONF1, TXFIFO_EMPTY_THRHD);
            s->parent.rx_full_threshold = FIELD_EX32(value, ESP32S3_UART_CONF1, RXFIFO_FULL_THRHD);

            /// FIXME:
            /// esp32_uart_set_rx_timeout(&s->parent);
            esp32_uart_update_irq(&s->parent);
            break;

        default:
            class->parent_uart_write(opaque, addr, value, size);
            break;
    }
}

static void esp32s3_uart_realize(DeviceState *dev, Error **errp)
{
    ESP32S3UARTClass* esp32s3_class = ESP32S3_UART_GET_CLASS(dev);

    /* Call the realize function of the parent class: ESP32UARTClass */
    esp32s3_class->parent_realize(dev, errp);
}


static void esp32s3_uart_init(Object *obj)
{
    /* No need to call parent's class function, this is done automatically by the QOM, even before
     * calling the current function. */
}


static void esp32s3_uart_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ESP32S3UARTClass* esp32s3 = ESP32S3_UART_CLASS(klass);
    ESP32UARTClass* esp32 = ESP32_UART_CLASS(klass);

    /* Set our class' parent_realize field to the current realize function, set by the
     * parent class initializer.
     * After doing this, it will be necessary for our function, esp32s3_uart_realize,
     * to manually call the parent's one. */
    device_class_set_parent_realize(dc, esp32s3_uart_realize, &esp32s3->parent_realize);

    /* Override the UART operations functions */
    esp32s3->parent_uart_write = esp32->uart_write;
    esp32s3->parent_uart_read = esp32->uart_read;
    esp32->uart_write = esp32s3_uart_write;
    esp32->uart_read = esp32s3_uart_read;

    /* Reference clock comes from UART_CLK_CONF, not CONF0 bit 27 */
    esp32->get_ref_clk = esp32s3_uart_get_ref_clk;

    /* Chain the reset: the parent's legacy reset is inherited in dc */
    esp32s3->parent_reset = dc->legacy_reset;
    device_class_set_legacy_reset(dc, esp32s3_uart_reset);
}

static const TypeInfo esp32s3_uart_info = {
    .name = TYPE_ESP32S3_UART,
    .parent = TYPE_ESP32_UART,
    .instance_size = sizeof(ESP32S3UARTState),
    .instance_init = esp32s3_uart_init,
    .class_init = esp32s3_uart_class_init,
    .class_size = sizeof(ESP32S3UARTClass)
};

static void esp32s3_uart_register_types(void)
{
    type_register_static(&esp32s3_uart_info);
}

type_init(esp32s3_uart_register_types)
