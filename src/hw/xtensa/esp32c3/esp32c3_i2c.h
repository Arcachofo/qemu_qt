/*
 * ESP32-C3 I2C controller emulation.
 *
 * Reuses the master-transaction engine approach of the ESP32 I2C model
 * (qemu_qt/src/hw/xtensa/esp32/esp32_i2c.c), adapted to the ESP32-C3:
 * a single controller, 8 command registers, 32-byte FIFOs, C3 command
 * opcode and interrupt bit positions, and 9-bit SCL timing fields.
 *
 * Traffic goes through SimulIDE's TWI bridge (system/simuliface.h); the
 * native QEMU I2C bus is unused, exactly like on the ESP32 model.
 *
 * Copyright (c) 2026 SimulIDE contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef ESP32C3_I2C_H
#define ESP32C3_I2C_H

#include "hw/sysbus.h"
// #include "hw/i2c/i2c.h" // Native QEMU I2C bus is unused; traffic goes through SimulIDE's TWI bridge.
#include "hw/registerfields.h"
#include "qemu/fifo8.h"
#include "qemu/timer.h"

#define TYPE_ESP32C3_I2C "esp32c3.i2c"
#define ESP32C3_I2C(obj) OBJECT_CHECK(ESP32C3I2CState, (obj), TYPE_ESP32C3_I2C)


#define ESP32C3_I2C_MEM_SIZE 0x200
#define ESP32C3_I2C_FIFO_LENGTH 32
#define ESP32C3_I2C_CMD_COUNT 8

/* Fixed APB clock, matching the other C3 models (see esp32c3_uart.c). */
#define ESP32C3_I2C_APB_HZ 80000000U


typedef struct ESP32C3I2CState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    // I2CBus *bus; // Native QEMU I2C bus is unused.

    Fifo8 rx_fifo;
    Fifo8 tx_fifo;
    bool trans_ongoing;

    QEMUTimer event_timer;
    uint64_t period_ns;
    uint8_t lastCMD;
    uint8_t lastOpcode;
    uint8_t bytesTx;
    uint8_t bytesRx;
    uint32_t stateWaitRetries;
    bool transaction_error;

    uint8_t number;

    uint32_t sr_reg;

    uint32_t ctr_reg;
    uint32_t timeout_reg;
    uint32_t int_ena_reg;
    uint32_t int_raw_reg;
    uint32_t sda_hold_reg;
    uint32_t sda_sample_reg;
    uint32_t high_period_reg;
    uint32_t low_period_reg;
    uint32_t clk_conf_reg;
    uint32_t clock_hz;
    bool has_clk_conf;
    uint32_t start_hold_reg;
    uint32_t rstart_setup_reg;
    uint32_t stop_hold_reg;
    uint32_t stop_setup_reg;
    uint32_t cmd_reg[ESP32C3_I2C_CMD_COUNT];
} ESP32C3I2CState;


REG32(ESP32C3_I2C_CTR, 0x04);
    FIELD(ESP32C3_I2C_CTR, MS_MODE, 4, 1);
    FIELD(ESP32C3_I2C_CTR, TRANS_START, 5, 1);

REG32(ESP32C3_I2C_STATUS, 0x08);
    FIELD(ESP32C3_I2C_STATUS, BUS_BUSY, 4, 1);
    FIELD(ESP32C3_I2C_STATUS, RXFIFO_CNT, 8, 6);
    FIELD(ESP32C3_I2C_STATUS, TXFIFO_CNT, 18, 6);

REG32(ESP32C3_I2C_TIMEOUT, 0x0c);

REG32(ESP32C3_I2C_FIFO_CONF, 0x18);
    FIELD(ESP32C3_I2C_FIFO_CONF, NONFIFO_EN, 10, 1);
    FIELD(ESP32C3_I2C_FIFO_CONF, RX_FIFO_RST, 12, 1);
    FIELD(ESP32C3_I2C_FIFO_CONF, TX_FIFO_RST, 13, 1);

REG32(ESP32C3_I2C_FIFO_DATA, 0x1c);

REG32(ESP32C3_I2C_INT_RAW, 0x20);
    FIELD(ESP32C3_I2C_INT_RAW, NACK, 10, 1);
    FIELD(ESP32C3_I2C_INT_RAW, TRANS_COMPLETE, 7, 1);
    FIELD(ESP32C3_I2C_INT_RAW, BYTE_TRANS_DONE, 4, 1);
    FIELD(ESP32C3_I2C_INT_RAW, END_DETECT, 3, 1);

REG32(ESP32C3_I2C_INT_CLR, 0x24);
    FIELD(ESP32C3_I2C_INT_CLR, NACK, 10, 1);
    FIELD(ESP32C3_I2C_INT_CLR, TRANS_COMPLETE, 7, 1);
    FIELD(ESP32C3_I2C_INT_CLR, BYTE_TRANS_DONE, 4, 1);
    FIELD(ESP32C3_I2C_INT_CLR, END_DETECT, 3, 1);

REG32(ESP32C3_I2C_INT_ENA, 0x28);
    FIELD(ESP32C3_I2C_INT_ENA, NACK, 10, 1);
    FIELD(ESP32C3_I2C_INT_ENA, TRANS_COMPLETE, 7, 1);
    FIELD(ESP32C3_I2C_INT_ENA, BYTE_TRANS_DONE, 4, 1);
    FIELD(ESP32C3_I2C_INT_ENA, END_DETECT, 3, 1);

REG32(ESP32C3_I2C_INT_ST, 0x2c);
    FIELD(ESP32C3_I2C_INT_ST, NACK, 10, 1);
    FIELD(ESP32C3_I2C_INT_ST, TRANS_COMPLETE, 7, 1);
    FIELD(ESP32C3_I2C_INT_ST, BYTE_TRANS_DONE, 4, 1);
    FIELD(ESP32C3_I2C_INT_ST, END_DETECT, 3, 1);

REG32(ESP32C3_I2C_SDA_HOLD, 0x30);
REG32(ESP32C3_I2C_SDA_SAMPLE, 0x34);
REG32(ESP32C3_I2C_HIGH_PERIOD, 0x38);
REG32(ESP32C3_I2C_LOW_PERIOD, 0x00);  // 0x00 is not a typo
REG32(ESP32C3_I2C_START_HOLD, 0x40);
REG32(ESP32C3_I2C_RSTART_SETUP, 0x44);
REG32(ESP32C3_I2C_STOP_HOLD, 0x48);
REG32(ESP32C3_I2C_STOP_SETUP, 0x4c);

REG32(ESP32C3_I2C_CLK_CONF, 0x54);
    FIELD(ESP32C3_I2C_CLK_CONF, SCLK_DIV_NUM, 0, 8);
    FIELD(ESP32C3_I2C_CLK_CONF, SCLK_DIV_A, 8, 6);
    FIELD(ESP32C3_I2C_CLK_CONF, SCLK_DIV_B, 14, 6);
    FIELD(ESP32C3_I2C_CLK_CONF, SCLK_SEL, 20, 1);
    FIELD(ESP32C3_I2C_CLK_CONF, SCLK_ACTIVE, 21, 1);

REG32(ESP32C3_I2C_CMD, 0x58);
    FIELD(ESP32C3_I2C_CMD, BYTE_NUM, 0, 8);
    FIELD(ESP32C3_I2C_CMD, ACK_CHECK_EN, 8, 1);
    FIELD(ESP32C3_I2C_CMD, ACK_EXP, 9, 1);
    FIELD(ESP32C3_I2C_CMD, ACK_VAL, 10, 1);
    FIELD(ESP32C3_I2C_CMD, OPCODE, 11, 3);
    FIELD(ESP32C3_I2C_CMD, DONE, 31, 1);
/* 7 more command registers omitted */

/* ESP32C3_I2C_CMD.OPCODE values */
typedef enum {
    ESP32C3_I2C_OPCODE_RSTART = 6,
    ESP32C3_I2C_OPCODE_WRITE  = 1,
    ESP32C3_I2C_OPCODE_READ   = 3,
    ESP32C3_I2C_OPCODE_STOP   = 2,
    ESP32C3_I2C_OPCODE_END    = 4,
} esp32c3_i2c_opcode_t;

#endif /* ESP32C3_I2C_H */
