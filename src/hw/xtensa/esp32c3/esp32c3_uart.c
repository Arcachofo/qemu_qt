/*
 * ESP32-C3 UART device model.
 *
 * This is a standalone C3 model: in particular, the C3 register map is not
 * compatible with the original ESP32 UART at offsets 0x18, 0x60, 0x64, 0x68,
 * or 0x78.
 *
 * Copyright (c) 2026 SimulIDE contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/fifo8.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/irq.h"
#include "hw/registerfields.h"
#include "hw/sysbus.h"
#include "hw/xtensa/esp32c3/esp32c3_uart.h"
#include "system/simuliface.h"

#define ESP32C3_UART_DATE_VALUE 0x02008270U
#define ESP32C3_UART_ID_VALUE 0x00000500U

static void esp32c3_uart_update_frame_time(ESP32C3UARTState *s)
{
    uint32_t bit_time_ns = MAX(1U, NANOSECONDS_PER_SECOND / s->baud_rate);
    uint32_t data_bits = 5 + FIELD_EX32(s->regs[R_ESP32C3_UART_CONF0],
                                        ESP32C3_UART_CONF0, BIT_NUM);
    uint32_t stop_half_bits;
    uint32_t frame_half_bits;

    switch (FIELD_EX32(s->regs[R_ESP32C3_UART_CONF0],
                       ESP32C3_UART_CONF0, STOP_BIT_NUM)) {
    case 0:
        stop_half_bits = 2;
        break;
    case 1:
        stop_half_bits = 3;
        break;
    default:
        stop_half_bits = 4;
        break;
    }
    frame_half_bits = 2 + data_bits * 2 + stop_half_bits +
                      (FIELD_EX32(s->regs[R_ESP32C3_UART_CONF0],
                                  ESP32C3_UART_CONF0, PARITY_EN) ? 2 : 0);
    s->frame_time_ns = MAX((uint64_t)1,
                           ((uint64_t)bit_time_ns * frame_half_bits) / 2);
}

/* Reference clock from UART_CLK_CONF: 1 = APB, 2 = RC_FAST, 3 = XTAL
 * (ESP-IDF uart_ll_set_sclk). Divider is (DIV_NUM+1) + DIV_A/DIV_B. */
#define ESP32C3_UART_XTAL_HZ     40000000U
#define ESP32C3_UART_RC_FAST_HZ  17500000U
#define ESP32C3_UART_CLK_CONF_RESET \
    (FIELD_DP32(0, ESP32C3_UART_CLK_CONF, SCLK_SEL, 3) | \
     FIELD_DP32(0, ESP32C3_UART_CLK_CONF, SCLK_DIV_NUM, 1) | \
     FIELD_DP32(0, ESP32C3_UART_CLK_CONF, SCLK_EN, 1))

static uint32_t esp32c3_uart_calc_baud(ESP32C3UARTState *s)
{
    uint32_t clkdiv = s->regs[R_ESP32C3_UART_CLKDIV];
    uint32_t divider = FIELD_EX32(clkdiv, ESP32C3_UART_CLKDIV, CLKDIV) * 16 +
                       FIELD_EX32(clkdiv, ESP32C3_UART_CLKDIV, CLKDIV_FRAG);
    uint32_t clk_conf = s->regs[R_ESP32C3_UART_CLK_CONF];
    uint64_t src_hz;
    uint64_t num;
    uint64_t den = 1;
    uint32_t div_a, div_b;

    if (!divider) {
        return 115200;
    }

    switch (FIELD_EX32(clk_conf, ESP32C3_UART_CLK_CONF, SCLK_SEL)) {
    case 2:
        src_hz = ESP32C3_UART_RC_FAST_HZ;
        break;
    case 3:
        src_hz = ESP32C3_UART_XTAL_HZ;
        break;
    default:
        src_hz = s->clock_hz;
        break;
    }

    num = FIELD_EX32(clk_conf, ESP32C3_UART_CLK_CONF, SCLK_DIV_NUM) + 1;
    div_a = FIELD_EX32(clk_conf, ESP32C3_UART_CLK_CONF, SCLK_DIV_A);
    div_b = FIELD_EX32(clk_conf, ESP32C3_UART_CLK_CONF, SCLK_DIV_B);
    if (div_b) {
        num = num * div_b + div_a;
        den = div_b;
    }

    return (uint32_t)((src_hz * 16 * den) / ((uint64_t)divider * num));
}

static void esp32c3_uart_update_baud(ESP32C3UARTState *s)
{
    uint32_t baud = esp32c3_uart_calc_baud(s);
    bool baud_changed;

    if (!baud) {
        baud = 1;
    }
    baud_changed = baud != s->baud_rate;
    s->baud_rate = baud;
    esp32c3_uart_update_frame_time(s);

    /* SimulIDE takes the baud rate itself at CLKDIV's bridge address; the
     * guest still reads/writes the actual C3 divider register. */
    if ( baud_changed) {
        uint64_t base = s->iomem.addr & 0x000fffff;
        writeReg(base + A_ESP32C3_UART_CLKDIV, baud);
    }
}

static void esp32c3_uart_set_rx_timeout(ESP32C3UARTState *s)
{
    if (s->rx_timeout_enabled && s->rx_timeout_threshold &&
        fifo8_num_used(&s->rx_fifo) && s->baud_rate) {
        int64_t now = getQemu_ns();
        uint64_t timeout_ns = (uint64_t)s->rx_timeout_threshold *
                              NANOSECONDS_PER_SECOND / s->baud_rate;
        timer_mod_ns(&s->rx_timeout_timer, now + MAX(timeout_ns, 1));
    } else {
        timer_del(&s->rx_timeout_timer);
        if (!s->rx_timeout_enabled || !fifo8_num_used(&s->rx_fifo)) {
            s->rx_timeout = false;
        }
    }
}

static void esp32c3_uart_update_irq(ESP32C3UARTState *s)
{
    uint32_t raw = s->regs[R_ESP32C3_UART_INT_RAW];
    uint32_t rx_count = fifo8_num_used(&s->rx_fifo);
    uint32_t tx_count = fifo8_num_used(&s->tx_fifo);
    uint32_t int_status;

    raw &= ~(R_ESP32C3_UART_INT_RAW_RXFIFO_FULL_MASK |
             R_ESP32C3_UART_INT_RAW_TXFIFO_EMPTY_MASK |
             R_ESP32C3_UART_INT_RAW_RXFIFO_TOUT_MASK |
             R_ESP32C3_UART_INT_RAW_TX_DONE_MASK);
    raw = FIELD_DP32(raw, ESP32C3_UART_INT_RAW, RXFIFO_FULL,
                     rx_count > s->rx_full_threshold);
    raw = FIELD_DP32(raw, ESP32C3_UART_INT_RAW, TXFIFO_EMPTY,
                     tx_count <= s->tx_empty_threshold);
    raw = FIELD_DP32(raw, ESP32C3_UART_INT_RAW, RXFIFO_TOUT, s->rx_timeout);
    raw = FIELD_DP32(raw, ESP32C3_UART_INT_RAW, TX_DONE, s->tx_done);
    s->regs[R_ESP32C3_UART_INT_RAW] = raw;

    int_status = raw & s->regs[R_ESP32C3_UART_INT_ENA];
    s->regs[R_ESP32C3_UART_INT_ST] = int_status;
    qemu_set_irq(s->irq, int_status != 0);
}

void esp32c3_uart_receive(ESP32C3UARTState *s, uint8_t data)
{
    s->rx_timeout = false;
    if (fifo8_num_free(&s->rx_fifo)) {
        fifo8_push(&s->rx_fifo, data);
    } else if (!FIELD_EX32(s->regs[R_ESP32C3_UART_CONF1],
                           ESP32C3_UART_CONF1, DIS_RX_DAT_OVF)) {
        s->regs[R_ESP32C3_UART_INT_RAW] |=
            R_ESP32C3_UART_INT_RAW_RXFIFO_OVF_MASK;
    }

    esp32c3_uart_set_rx_timeout(s);
    esp32c3_uart_update_irq(s);
}

static void esp32c3_uart_tx_timer_cb(void *opaque);

static void esp32c3_uart_start_tx(ESP32C3UARTState *s)
{
    if (s->tx_busy || !fifo8_num_used(&s->tx_fifo)) {
        return;
    }

    s->tx_busy = true;

    uint64_t base = s->iomem.addr & 0x000fffff;
    writeReg(base + A_ESP32C3_UART_FIFO, fifo8_peek(&s->tx_fifo));

    timer_mod_ns(&s->tx_timer, getQemu_ns() + MAX(s->frame_time_ns, 1));
}

static uint32_t esp32c3_uart_fifo_status(Fifo8 *fifo)
{
    return fifo8_num_used(fifo) & 0x3ff;
}

static uint64_t esp32c3_uart_read(void *opaque, hwaddr addr,
                                 unsigned int size)
{
    ESP32C3UARTState *s = ESP32C3_UART(opaque);
    uint32_t value = 0;

    (void)size;

    if ((addr & 3) || addr >= ESP32C3_UART_REG_SIZE) {
        return 0;
    }

    switch (addr) {
    case A_ESP32C3_UART_FIFO:
        if (fifo8_num_used(&s->rx_fifo)) {
            value = fifo8_pop(&s->rx_fifo);
            if (!fifo8_num_used(&s->rx_fifo)) {
                timer_del(&s->rx_timeout_timer);
                s->rx_timeout = false;
            } else {
                esp32c3_uart_set_rx_timeout(s);
            }
            esp32c3_uart_update_irq(s);
        }
        break;
    case A_ESP32C3_UART_STATUS:
        value = FIELD_DP32(value, ESP32C3_UART_STATUS, RXFIFO_CNT,
                           esp32c3_uart_fifo_status(&s->rx_fifo));
        value = FIELD_DP32(value, ESP32C3_UART_STATUS, TXFIFO_CNT,
                           esp32c3_uart_fifo_status(&s->tx_fifo));
        break;
    case A_ESP32C3_UART_MEM_CONF:
        value = s->regs[R_ESP32C3_UART_MEM_CONF];
        break;
    case A_ESP32C3_UART_MEM_TX_STATUS:
        value = FIELD_DP32(value, ESP32C3_UART_MEM_TX_STATUS, WR_ADDR,
                           fifo8_num_used(&s->tx_fifo) == ESP32C3_UART_FIFO_LENGTH
                               ? 0 : fifo8_num_used(&s->tx_fifo));
        break;
    case A_ESP32C3_UART_MEM_RX_STATUS:
        value = FIELD_DP32(value, ESP32C3_UART_MEM_RX_STATUS, WR_ADDR,
                           fifo8_num_used(&s->rx_fifo) == ESP32C3_UART_FIFO_LENGTH
                               ? 0 : fifo8_num_used(&s->rx_fifo));
        break;
    case A_ESP32C3_UART_DATE:
        value = ESP32C3_UART_DATE_VALUE;
        break;
    case A_ESP32C3_UART_ID:
        value = ESP32C3_UART_ID_VALUE;
        break;
    default:
        value = s->regs[addr / sizeof(uint32_t)];
        break;
    }

    return value;
}

static void esp32c3_uart_write(void *opaque, hwaddr addr,
                               uint64_t value, unsigned int size)
{
    ESP32C3UARTState *s = ESP32C3_UART(opaque);
    uint32_t data = value;

    (void)size;

    if ((addr & 3) || addr >= ESP32C3_UART_REG_SIZE) {
        return;
    }

    switch (addr) {
    case A_ESP32C3_UART_FIFO:
        if (fifo8_num_free(&s->tx_fifo)) {
            fifo8_push(&s->tx_fifo, data & 0xff);
            s->tx_done = false;
            esp32c3_uart_start_tx(s);
        } else {
            /* Hardware TX FIFO overrun does not map to the RX overflow IRQ. */
        }
        break;
    case A_ESP32C3_UART_INT_CLR:
        s->regs[R_ESP32C3_UART_INT_RAW] &= ~data;
        if (data & R_ESP32C3_UART_INT_RAW_RXFIFO_TOUT_MASK) {
            s->rx_timeout = false;
            esp32c3_uart_set_rx_timeout(s);
        }
        if (data & R_ESP32C3_UART_INT_RAW_TX_DONE_MASK) {
            s->tx_done = false;
        }
        break;
    case A_ESP32C3_UART_INT_ENA:
        s->regs[R_ESP32C3_UART_INT_ENA] = data;
        break;
    case A_ESP32C3_UART_INT_RAW:
    case A_ESP32C3_UART_INT_ST:
    case A_ESP32C3_UART_STATUS:
    case A_ESP32C3_UART_MEM_TX_STATUS:
    case A_ESP32C3_UART_MEM_RX_STATUS:
    case A_ESP32C3_UART_FSM_STATUS:
    case A_ESP32C3_UART_LOWPULSE:
    case A_ESP32C3_UART_HIGHPULSE:
    case A_ESP32C3_UART_RXD_CNT:
    case A_ESP32C3_UART_DATE:
    case A_ESP32C3_UART_ID:
        /* Read-only or hardware-updated registers. */
        break;
    case A_ESP32C3_UART_CLKDIV:
        s->regs[R_ESP32C3_UART_CLKDIV] = data;
        esp32c3_uart_update_baud(s);
        esp32c3_uart_set_rx_timeout(s);
        break;
    case A_ESP32C3_UART_CLK_CONF:
        s->regs[R_ESP32C3_UART_CLK_CONF] = data;
        esp32c3_uart_update_baud(s);
        break;
    case A_ESP32C3_UART_CONF0:
        s->regs[R_ESP32C3_UART_CONF0] = data &
            ~(R_ESP32C3_UART_CONF0_RXFIFO_RST_MASK |
              R_ESP32C3_UART_CONF0_TXFIFO_RST_MASK);
        if (FIELD_EX32(data, ESP32C3_UART_CONF0, RXFIFO_RST)) {
            fifo8_reset(&s->rx_fifo);
            s->rx_timeout = false;
            timer_del(&s->rx_timeout_timer);
            s->regs[R_ESP32C3_UART_INT_RAW] &=
                ~R_ESP32C3_UART_INT_RAW_RXFIFO_OVF_MASK;
        }
        if (FIELD_EX32(data, ESP32C3_UART_CONF0, TXFIFO_RST)) {
            fifo8_reset(&s->tx_fifo);
            s->tx_busy = false;
            s->tx_done = false;
            timer_del(&s->tx_timer);
        }
        if (FIELD_EX32(data, ESP32C3_UART_CONF0, AUTOBAUD_EN)) {
            s->regs[R_ESP32C3_UART_RXD_CNT] =
                FIELD_DP32(0, ESP32C3_UART_RXD_CNT, EDGE_CNT, 0x3ff);
        } else {
            s->regs[R_ESP32C3_UART_RXD_CNT] = 0;
        }
        esp32c3_uart_update_frame_time(s);

        uint64_t base = s->iomem.addr & 0x000fffff;
        writeReg(base + addr, data);

        break;
    case A_ESP32C3_UART_CONF1:
        s->regs[R_ESP32C3_UART_CONF1] = data;
        s->rx_timeout_enabled = FIELD_EX32(data, ESP32C3_UART_CONF1,
                                           RX_TOUT_EN);
        s->tx_empty_threshold = FIELD_EX32(data, ESP32C3_UART_CONF1,
                                           TXFIFO_EMPTY_THRHD);
        s->rx_full_threshold = FIELD_EX32(data, ESP32C3_UART_CONF1,
                                          RXFIFO_FULL_THRHD);
        esp32c3_uart_set_rx_timeout(s);
        break;
    case A_ESP32C3_UART_MEM_CONF:
        s->regs[R_ESP32C3_UART_MEM_CONF] = data;
        s->rx_timeout_threshold = FIELD_EX32(data, ESP32C3_UART_MEM_CONF,
                                             RX_TOUT_THRHD);
        esp32c3_uart_set_rx_timeout(s);
        break;
    default:
        s->regs[addr / sizeof(uint32_t)] = data;
        break;
    }

    esp32c3_uart_update_irq(s);
}

static const MemoryRegionOps esp32c3_uart_ops = {
    .read = esp32c3_uart_read,
    .write = esp32c3_uart_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32c3_uart_tx_timer_cb(void *opaque)
{
    ESP32C3UARTState *s = ESP32C3_UART(opaque);
    uint8_t data = 0;

    if (fifo8_num_used(&s->tx_fifo)) {
        data = fifo8_pop(&s->tx_fifo);
        if (FIELD_EX32(s->regs[R_ESP32C3_UART_CONF0],
                       ESP32C3_UART_CONF0, LOOPBACK)) {
            esp32c3_uart_receive(s, data);
        }
    }
    s->tx_busy = false;

    if (fifo8_num_used(&s->tx_fifo)) {
        esp32c3_uart_start_tx(s);
    } else {
        s->tx_done = true;
    }
    esp32c3_uart_update_irq(s);
}

static void esp32c3_uart_rx_timeout_timer_cb(void *opaque)
{
    ESP32C3UARTState *s = ESP32C3_UART(opaque);

    if (s->rx_timeout_enabled && fifo8_num_used(&s->rx_fifo)) {
        s->rx_timeout = true;
        esp32c3_uart_update_irq(s);
    }
}

/* APB clock changed: follow it so the baud rate tracks the CPU/APB setting. */
static void esp32c3_uart_apb_changed(void *opaque, uint32_t apb_hz)
{
    ESP32C3UARTState *s = ESP32C3_UART(opaque);

    s->clock_hz = apb_hz;
    esp32c3_uart_update_baud(s);
}

static void esp32c3_uart_reset(DeviceState *dev)
{
    ESP32C3UARTState *s = ESP32C3_UART(dev);

    memset(s->regs, 0, sizeof(s->regs));
    fifo8_reset(&s->tx_fifo);
    fifo8_reset(&s->rx_fifo);
    timer_del(&s->tx_timer);
    timer_del(&s->rx_timeout_timer);

    s->regs[R_ESP32C3_UART_CLK_CONF] = ESP32C3_UART_CLK_CONF_RESET;
    s->regs[R_ESP32C3_UART_CLKDIV] = 0x2b6;
    s->regs[R_ESP32C3_UART_CONF0] = (1 << 4) | (3 << 2);
    s->regs[R_ESP32C3_UART_CONF1] = (0x60 << 9) | 0x60;
    s->regs[R_ESP32C3_UART_MEM_CONF] = (10 << 16) | (1 << 4) | (1 << 1);
    s->tx_empty_threshold = 0x60;
    s->rx_full_threshold = 0x60;
    s->rx_timeout_threshold = 10;
    s->rx_timeout_enabled = false;
    s->rx_timeout = false;
    s->tx_busy = false;
    s->tx_done = false;
    s->clock_hz = simuGetApbFreq();
    /* Cache the reset rate without a SimulIDE write (same as the S3 reset) */
    s->baud_rate = esp32c3_uart_calc_baud(s);
    esp32c3_uart_update_frame_time(s);
    esp32c3_uart_update_irq(s);
}

static void esp32c3_uart_init(Object *obj)
{
    ESP32C3UARTState *s = ESP32C3_UART(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &esp32c3_uart_ops, s,
                          TYPE_ESP32C3_UART, ESP32C3_UART_REG_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    fifo8_create(&s->tx_fifo, ESP32C3_UART_FIFO_LENGTH);
    fifo8_create(&s->rx_fifo, ESP32C3_UART_FIFO_LENGTH);
    simuApbFreqRegister(esp32c3_uart_apb_changed, s);
    timer_init_ns(&s->tx_timer, QEMU_CLOCK_VIRTUAL,
                  esp32c3_uart_tx_timer_cb, s);
    timer_init_ns(&s->rx_timeout_timer, QEMU_CLOCK_VIRTUAL,
                  esp32c3_uart_rx_timeout_timer_cb, s);
    esp32c3_uart_reset(DEVICE(obj));
}

static void esp32c3_uart_finalize(Object *obj)
{
    ESP32C3UARTState *s = ESP32C3_UART(obj);

    simuApbFreqUnregister(esp32c3_uart_apb_changed, s);
}

static void esp32c3_uart_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, esp32c3_uart_reset);
}

static const TypeInfo esp32c3_uart_info = {
    .name = TYPE_ESP32C3_UART,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ESP32C3UARTState),
    .instance_init = esp32c3_uart_init,
    .instance_finalize = esp32c3_uart_finalize,
    .class_init = esp32c3_uart_class_init,
};

static void esp32c3_uart_register_types(void)
{
    type_register_static(&esp32c3_uart_info);
}

type_init(esp32c3_uart_register_types)
