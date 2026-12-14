/*
 * ESP32-C3 I2C controller emulation (master mode via SimulIDE TWI bridge).
 *
 * Transaction engine reused from the ESP32 I2C model
 * (qemu_qt/src/hw/xtensa/esp32/esp32_i2c.c) and adapted to the ESP32-C3:
 * 8 command registers (not 16), C3 command opcodes and interrupt bits
 * (BYTE_TRANS_DONE is bit 4, not bit 6), 9-bit SCL timing fields, and a
 * fixed 80 MHz APB clock instead of the ESP32 SoC clock getter (which would
 * pull in the Xtensa-only esp32.h and cannot be compiled into the RISC-V
 * target).
 *
 * Copyright (c) 2026 SimulIDE contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/error-report.h"
#include "hw/xtensa/esp32c3/esp32c3_i2c.h"
#include "hw/irq.h"
#include "hw/i2c/avrtwicodes.h"

#include "system/simuliface.h"

#define ESP32C3_I2C_STATE_RETRY_LIMIT 1000
#define ESP32C3_I2C_STATE_RETRY_NS    1000

/* C3 SCL timing fields are 9 bits wide; the high-period register also
 * carries a wait-high field in bits [15:9] which must not leak into the
 * SCL period calculation. */
#define ESP32C3_I2C_PERIOD_FIELD_MASK 0x1ff

static bool esp32c3_i2c_event_retry(ESP32C3I2CState *s)
{
    if (s->stateWaitRetries < ESP32C3_I2C_STATE_RETRY_LIMIT) {
        s->stateWaitRetries++;
        timer_mod_ns(&s->event_timer,
                     getQemu_ns() + ESP32C3_I2C_STATE_RETRY_NS);
        return true;
    }
    return false;
}

static uint64_t esp32c3_i2c_read_twi_state(ESP32C3I2CState *s)
{
    return readReg((s->iomem.addr & 0x000FFFFF) + A_ESP32C3_I2C_STATUS);
}

static bool esp32c3_i2c_write_state_ack(uint64_t state, bool *acknowledged)
{
    switch (state) {
    case TWI_MTX_ADR_ACK:
    case TWI_MRX_ADR_ACK:
    case TWI_MTX_DATA_ACK:
        *acknowledged = true;
        return true;
    case TWI_MTX_ADR_NACK:
    case TWI_MRX_ADR_NACK:
    case TWI_MTX_DATA_NACK:
        *acknowledged = false;
        return true;
    default:
        return false;
    }
}

static void esp32c3_i2c_update_irq(ESP32C3I2CState *s)
{
    int irq_state = !!(s->int_raw_reg & s->int_ena_reg);
    qemu_set_irq(s->irq, irq_state);
}

/* The shared SimulIDE Esp32Twi bridge uses ESP32 opcode values. Translate
 * the C3's different READ/STOP/RESTART encodings at this boundary. */
static uint32_t esp32c3_i2c_bridge_cmd(uint32_t cmd)
{
    uint32_t bridge_opcode;

    switch (FIELD_EX32(cmd, ESP32C3_I2C_CMD, OPCODE)) {
    case ESP32C3_I2C_OPCODE_RSTART: bridge_opcode = 0; break;
    case ESP32C3_I2C_OPCODE_WRITE:  bridge_opcode = 1; break;
    case ESP32C3_I2C_OPCODE_READ:   bridge_opcode = 2; break;
    case ESP32C3_I2C_OPCODE_STOP:   bridge_opcode = 3; break;
    case ESP32C3_I2C_OPCODE_END:    bridge_opcode = 4; break;
    default:                       return cmd;
    }

    return FIELD_DP32(cmd, ESP32C3_I2C_CMD, OPCODE, bridge_opcode);
}

static void esp32c3_i2c_complete_error(ESP32C3I2CState *s)
{
    s->sr_reg &= ~(1 << 4);               // I2C_BUS_BUSY
    s->trans_ongoing = false;
    s->transaction_error = false;
    s->bytesTx = 0;
    s->bytesRx = 0;
    s->stateWaitRetries = 0;
    s->int_raw_reg &= ~(1 << 4);          // I2C_BYTE_TRANS_DONE
    s->int_raw_reg |= (1 << 10) | (1 << 7); // NACK and TRANS_COMPLETE
    esp32c3_i2c_update_irq(s);
}

static void esp32c3_i2c_fail_transaction(ESP32C3I2CState *s,
                                         const char *reason)
{
    uint32_t cmd = 0;
    uint32_t opcode = UINT32_MAX;
    if (s->lastCMD < ESP32C3_I2C_CMD_COUNT) {
        cmd = s->cmd_reg[s->lastCMD];
        opcode = FIELD_EX32(cmd, ESP32C3_I2C_CMD, OPCODE);
    }
    error_report("esp32c3_i2c: %s (cmd[%u]=0x%08x opcode=%u CTR=0x%08x STATUS=0x%08x)",
                 reason, (unsigned)s->lastCMD, (unsigned)cmd, (unsigned)opcode,
                 (unsigned)s->ctr_reg, (unsigned)s->sr_reg);
    timer_del(&s->event_timer);
    s->bytesTx = 0;
    s->bytesRx = 0;
    s->stateWaitRetries = 0;
    s->int_raw_reg &= ~(1 << 4);          // I2C_BYTE_TRANS_DONE
    s->int_raw_reg |= 1 << 10;            // NACK reports command failure

    if (s->lastCMD < ESP32C3_I2C_CMD_COUNT) {
        s->cmd_reg[s->lastCMD] = FIELD_DP32(s->cmd_reg[s->lastCMD],
                                            ESP32C3_I2C_CMD, DONE, 1);
    } else if (s->lastCMD > 0) {
        s->cmd_reg[s->lastCMD - 1] = FIELD_DP32(s->cmd_reg[s->lastCMD - 1],
                                                ESP32C3_I2C_CMD, DONE, 1);
    }

    if (s->sr_reg & (1 << 4)) {
        uint32_t stop_cmd = FIELD_DP32(0, ESP32C3_I2C_CMD, OPCODE,
                                       ESP32C3_I2C_OPCODE_STOP);
        writeReg((s->iomem.addr & 0x000FFFFF) + A_ESP32C3_I2C_CMD,
                 esp32c3_i2c_bridge_cmd(stop_cmd));
        s->lastOpcode = ESP32C3_I2C_OPCODE_STOP;
        s->transaction_error = true;
        timer_mod_ns(&s->event_timer,
                     getQemu_ns() + (6 * s->period_ns) / 2);
        esp32c3_i2c_update_irq(s);
        return;
    }

    esp32c3_i2c_complete_error(s);
}

static bool esp32c3_i2c_cmd_valid(ESP32C3I2CState *s)
{
    if (s->lastCMD >= ESP32C3_I2C_CMD_COUNT) {
        esp32c3_i2c_fail_transaction(s, "command index out of range");
        return false;
    }
    return true;
}

static void esp32c3_i2c_do_transaction(void *opaque)
{
    ESP32C3I2CState *s = ESP32C3_I2C(opaque);

    if (!esp32c3_i2c_cmd_valid(s)) {
        return;
    }

    uint32_t cmd = s->cmd_reg[s->lastCMD];
    s->lastOpcode = FIELD_EX32(cmd, ESP32C3_I2C_CMD, OPCODE);

    if (FIELD_EX32(cmd, ESP32C3_I2C_CMD, DONE)) {
        esp32c3_i2c_fail_transaction(s,
                                     "refusing to execute a completed command");
        return;
    }

    uint64_t time = 0;

    switch (s->lastOpcode) {
    case ESP32C3_I2C_OPCODE_RSTART:
    {
        s->bytesTx = 0;
        s->sr_reg |= 1 << 4;                // I2C_BUS_BUSY
        s->trans_ongoing = true;
        time = 2 * s->period_ns / 2;

        s->lastCMD++;
        if (!esp32c3_i2c_cmd_valid(s)) {
            return;
        }
        cmd = s->cmd_reg[s->lastCMD];
        s->lastOpcode = FIELD_EX32(cmd, ESP32C3_I2C_CMD, OPCODE);
        cmd |= 1 << 16; // Mark as start
    } // Fall through

    case ESP32C3_I2C_OPCODE_WRITE:
    {
        if (s->bytesTx == 0) {
            s->bytesTx = cmd & 0xFF;
        }
        if (fifo8_num_used(&s->tx_fifo) == 0) {
            esp32c3_i2c_fail_transaction(s, "WRITE command has an empty TX FIFO");
            return;
        }
        uint8_t data = fifo8_peek(&s->tx_fifo);
        s->stateWaitRetries = 0;
        writeReg((s->iomem.addr & 0x000FFFFF) + A_ESP32C3_I2C_CMD,
                 esp32c3_i2c_bridge_cmd((cmd & ~0xFF) | data));
        s->int_raw_reg |= 1 << 4;          // I2C_BYTE_TRANS_DONE
        esp32c3_i2c_update_irq(s);
        time += (19 * s->period_ns) / 2;
    } break;

    case ESP32C3_I2C_OPCODE_READ:
    {
        if (s->bytesRx == 0) {
            s->bytesRx = FIELD_EX32(cmd, ESP32C3_I2C_CMD, BYTE_NUM);
            if (s->bytesRx == 0) {
                s->cmd_reg[s->lastCMD] = FIELD_DP32(s->cmd_reg[s->lastCMD], ESP32C3_I2C_CMD, DONE, 1);
                s->lastCMD++;
                esp32c3_i2c_do_transaction(s);
                return;
            }
        }

        // The TWI state signals transfer completion; this flag protects the
        // received payload until the bridge has published the byte itself.
        m_arena->i2cRxReady[s->number] = 0;
        s->stateWaitRetries = 0;
        writeReg((s->iomem.addr & 0x000FFFFF) + A_ESP32C3_I2C_CMD,
                 esp32c3_i2c_bridge_cmd(cmd));
        s->int_raw_reg |= 1 << 4;          // I2C_BYTE_TRANS_DONE
        esp32c3_i2c_update_irq(s);
        time = (19 * s->period_ns) / 2;
    } break;

    case ESP32C3_I2C_OPCODE_STOP:
    {
        s->stateWaitRetries = 0;
        writeReg((s->iomem.addr & 0x000FFFFF) + A_ESP32C3_I2C_CMD,
                 esp32c3_i2c_bridge_cmd(cmd));
        time = (6 * s->period_ns) / 2;
    } break;

    case ESP32C3_I2C_OPCODE_END:
    {
        s->int_raw_reg |= 1 << 3;          // END_DETECT
        esp32c3_i2c_update_irq(s);
    } break;
    default:
        esp32c3_i2c_fail_transaction(s, "invalid command opcode");
        return;
    }

    if (time) {
        time += getQemu_ns();
        timer_mod_ns(&s->event_timer, time); // Time to end byte transaction
    }
}

static void esp32c3_i2c_event(void *opaque) // Timer event
{
    ESP32C3I2CState *s = ESP32C3_I2C(opaque);
    uint64_t state = TWI_NO_STATE;
    if (s->lastOpcode == ESP32C3_I2C_OPCODE_WRITE ||
        s->lastOpcode == ESP32C3_I2C_OPCODE_READ ||
        s->lastOpcode == ESP32C3_I2C_OPCODE_STOP) {
        state = esp32c3_i2c_read_twi_state(s);
    }

    switch (s->lastOpcode) {
    case ESP32C3_I2C_OPCODE_RSTART:
    {
    } break;

    case ESP32C3_I2C_OPCODE_WRITE:
    {
        bool acknowledged = false;
        bool timed_out = false;
        if (!esp32c3_i2c_write_state_ack(state, &acknowledged)) {
            if (esp32c3_i2c_event_retry(s)) {
                return;
            }
            error_report("esp32c3_i2c: timed out waiting for SimulIDE WRITE state (0x%02" PRIx64 ")",
                         state);
            timed_out = true;
        }
        s->stateWaitRetries = 0;

        fifo8_pop(&s->tx_fifo);
        s->bytesTx--;

        s->int_raw_reg &= ~(1 << 4);       // Clear I2C_BYTE_TRANS_DONE

        s->sr_reg &= ~1;
        s->sr_reg |= !acknowledged;        // I2C_RESP_REC is the sampled ACK bit (ACK=0)

        bool nack = false;
        uint32_t cmd = s->cmd_reg[s->lastCMD];

        if (FIELD_EX32(cmd, ESP32C3_I2C_CMD, ACK_CHECK_EN)) {
            bool ackExpected = FIELD_EX32(cmd, ESP32C3_I2C_CMD, ACK_EXP) == 0;
            nack = acknowledged != ackExpected;
        }

        if (timed_out || nack) {
            s->int_raw_reg |= 1 << 10;     // Set NACK
        } else {
            s->int_raw_reg &= ~(1 << 10);  // Clear NACK
        }
        esp32c3_i2c_update_irq(s);
    } break;

    case ESP32C3_I2C_OPCODE_READ:
    {
        bool received = state == TWI_MRX_DATA_ACK || state == TWI_MRX_DATA_NACK;
        if (!received || !m_arena->i2cRxReady[s->number]) {
            if (esp32c3_i2c_event_retry(s)) {
                return;
            }

            error_report("esp32c3_i2c: timed out waiting for SimulIDE READ state/data (state=0x%02" PRIx64 ")",
                         state);
            // Keep the controller progressing after a bridge timeout, using
            // the bus-idle value so firmware sees a deterministic failed read.
            s->int_raw_reg |= 1 << 10;     // NACK also reports bridge timeout
            m_arena->i2cRxReady[s->number] = 0;
            if (fifo8_num_free(&s->rx_fifo)) {
                fifo8_push(&s->rx_fifo, 0xff);
            }
            esp32c3_i2c_update_irq(s);
        } else {
            uint8_t data = m_arena->i2cRxData[s->number];
            m_arena->i2cRxReady[s->number] = 0;
            if (fifo8_num_free(&s->rx_fifo)) {
                fifo8_push(&s->rx_fifo, data);
            } else {
                error_report("esp32c3_i2c: RX FIFO overflow");
            }
        }

        s->int_raw_reg &= ~(1 << 4);       // Clear I2C_BYTE_TRANS_DONE
        s->bytesRx--;
        s->stateWaitRetries = 0;
    } break;

    case ESP32C3_I2C_OPCODE_STOP:
    {
        if (state != TWI_NO_STATE) {
            if (esp32c3_i2c_event_retry(s)) {
                return;
            }

            error_report("esp32c3_i2c: timed out waiting for SimulIDE STOP state (0x%02" PRIx64 ")",
                         state);
            s->int_raw_reg |= 1 << 10;     // NACK reports bridge timeout
        }

        // The transaction has terminated even if the bridge did not confirm
        // STOP; do not leave BUS_BUSY latched after reporting completion.
        s->sr_reg &= ~(1 << 4);            // I2C_BUS_BUSY
        s->stateWaitRetries = 0;
        s->int_raw_reg |= 1 << 7;          // TRANS_COMPLETE
        s->trans_ongoing = false;
        if (s->transaction_error) {
            esp32c3_i2c_complete_error(s);
            return;
        }
        if (s->lastCMD < ESP32C3_I2C_CMD_COUNT) {
            s->cmd_reg[s->lastCMD] = FIELD_DP32(s->cmd_reg[s->lastCMD],
                                                ESP32C3_I2C_CMD, DONE, 1);
        }
        esp32c3_i2c_update_irq(s);
        return;
    } break;

    case ESP32C3_I2C_OPCODE_END:
    {
        return;
    }
    default: return;
    }


    if ((s->lastOpcode == ESP32C3_I2C_OPCODE_WRITE && s->bytesTx) ||
        (s->lastOpcode == ESP32C3_I2C_OPCODE_READ && s->bytesRx)) {
    } else {
        s->cmd_reg[s->lastCMD] = FIELD_DP32(s->cmd_reg[s->lastCMD], ESP32C3_I2C_CMD, DONE, 1);
        s->lastCMD++;
    }

    esp32c3_i2c_update_irq(s);
    esp32c3_i2c_do_transaction(s);
}

static void esp32c3_i2c_write_CTR(ESP32C3I2CState *s, uint16_t newCTR)
{
    if (s->ctr_reg == newCTR) {
        return;
    }

    writeReg((s->iomem.addr & 0x000FFFFF) + A_ESP32C3_I2C_CTR, newCTR);

    if (newCTR & 1 << 5) {              // bit 5: I2C_TRANS_START
        s->lastCMD = 0;
        s->transaction_error = false;
        esp32c3_i2c_do_transaction(s);

        newCTR &= ~(1 << 5);            // Clear I2C_TRANS_START
    }
    s->ctr_reg = newCTR;
}

static uint32_t esp32c3_i2c_get_status_reg(ESP32C3I2CState *s)
{
    uint32_t res = s->sr_reg;
    res = FIELD_DP32(res, ESP32C3_I2C_STATUS, RXFIFO_CNT, fifo8_num_used(&s->rx_fifo));
    res = FIELD_DP32(res, ESP32C3_I2C_STATUS, TXFIFO_CNT, fifo8_num_used(&s->tx_fifo));
    return res;
}

static void esp32c3_i2c_updt_frequency(ESP32C3I2CState *s)
{
    uint64_t period_cycles = (s->low_period_reg & ESP32C3_I2C_PERIOD_FIELD_MASK) + 1 +
                             (s->high_period_reg & ESP32C3_I2C_PERIOD_FIELD_MASK) + 7;
    uint32_t clock_hz = s->clock_hz;

    if (s->has_clk_conf) {
        period_cycles += (s->high_period_reg >> 9) & 0x7f;
        uint32_t source_hz = FIELD_EX32(s->clk_conf_reg,
                                        ESP32C3_I2C_CLK_CONF, SCLK_SEL) ?
                             8000000U : 40000000U;
        uint32_t divider = FIELD_EX32(s->clk_conf_reg,
                                      ESP32C3_I2C_CLK_CONF, SCLK_DIV_NUM) + 1;
        bool active = FIELD_EX32(s->clk_conf_reg,
                                 ESP32C3_I2C_CLK_CONF, SCLK_ACTIVE);

        clock_hz = active ? source_hz / divider : 0;
    }
    uint64_t period_ns = clock_hz ? period_cycles * 1000000000 / clock_hz : 0;

    if (s->period_ns == period_ns) {
        return;
    }
    s->period_ns = period_ns;

    writeReg((s->iomem.addr & 0x000FFFFF) + A_ESP32C3_I2C_LOW_PERIOD, period_ns);
}

/* APB clock changed: recompute the SCL period when APB is the I2C source. */
static void esp32c3_i2c_apb_changed(void *opaque, uint32_t apb_hz)
{
    ESP32C3I2CState *s = ESP32C3_I2C(opaque);

    s->clock_hz = apb_hz;
    esp32c3_i2c_updt_frequency(s);
}

static uint64_t esp32c3_i2c_read(void *opaque, hwaddr addr, unsigned int size)
{
    ESP32C3I2CState *s = ESP32C3_I2C(opaque);

    switch (addr) {
    case A_ESP32C3_I2C_LOW_PERIOD:   return s->low_period_reg;
    case A_ESP32C3_I2C_CTR:          return s->ctr_reg;
    case A_ESP32C3_I2C_STATUS:       return esp32c3_i2c_get_status_reg(s);
    case A_ESP32C3_I2C_TIMEOUT:      return s->timeout_reg;
    case A_ESP32C3_I2C_FIFO_DATA: {
        if (fifo8_num_used(&s->rx_fifo) == 0) {
            error_report("esp32c3_i2c: read I2C FIFO while it is empty");
            return 0xee;
        }
        uint8_t res = fifo8_pop(&s->rx_fifo);
        return res;
    }
    case A_ESP32C3_I2C_INT_RAW:      return s->int_raw_reg;
    case A_ESP32C3_I2C_INT_ENA:      return s->int_ena_reg;
    case A_ESP32C3_I2C_INT_ST:       return s->int_raw_reg & s->int_ena_reg;
    case A_ESP32C3_I2C_CMD ... (A_ESP32C3_I2C_CMD + (ESP32C3_I2C_CMD_COUNT - 1) * 4):
        return s->cmd_reg[(addr - A_ESP32C3_I2C_CMD) / 4];
    case A_ESP32C3_I2C_SDA_HOLD:     return s->sda_hold_reg;
    case A_ESP32C3_I2C_SDA_SAMPLE:   return s->sda_sample_reg;
    case A_ESP32C3_I2C_HIGH_PERIOD:  return s->high_period_reg;
    case A_ESP32C3_I2C_START_HOLD:   return s->start_hold_reg;
    case A_ESP32C3_I2C_RSTART_SETUP: return s->rstart_setup_reg;
    case A_ESP32C3_I2C_STOP_HOLD:    return s->stop_hold_reg;
    case A_ESP32C3_I2C_STOP_SETUP:   return s->stop_setup_reg;
    case A_ESP32C3_I2C_CLK_CONF:
        return s->has_clk_conf ? s->clk_conf_reg : 0;
    default:                         return 0;
    }
}

static void esp32c3_i2c_write(void *opaque, hwaddr addr, uint64_t value, unsigned int size)
{
    ESP32C3I2CState *s = ESP32C3_I2C(opaque);
    switch (addr) {
    case A_ESP32C3_I2C_LOW_PERIOD:   s->low_period_reg   = value; esp32c3_i2c_updt_frequency(s); break;
    case A_ESP32C3_I2C_CTR:          esp32c3_i2c_write_CTR(s, value); break;
    case A_ESP32C3_I2C_TIMEOUT:      s->timeout_reg      = value; break;
    case A_ESP32C3_I2C_FIFO_CONF:
        if (FIELD_EX32(value, ESP32C3_I2C_FIFO_CONF, NONFIFO_EN)) {
            error_report("esp32c3_i2c: APB mode not implemented");
        }
        if (FIELD_EX32(value, ESP32C3_I2C_FIFO_CONF, RX_FIFO_RST)) {
            fifo8_reset(&s->rx_fifo);
        }
        if (FIELD_EX32(value, ESP32C3_I2C_FIFO_CONF, TX_FIFO_RST)) {
            fifo8_reset(&s->tx_fifo);
        }
        break;
    case A_ESP32C3_I2C_FIFO_DATA:
        if (fifo8_num_free(&s->tx_fifo) == 0) {
            error_report("esp32c3_i2c: write to I2C TX FIFO while it is full");
        } else {
            fifo8_push(&s->tx_fifo, value);
        }
        break;
    case A_ESP32C3_I2C_INT_CLR: s->int_raw_reg &= ~value; esp32c3_i2c_update_irq(s); break;
    case A_ESP32C3_I2C_INT_ENA: s->int_ena_reg  =  value; esp32c3_i2c_update_irq(s); break;
    case A_ESP32C3_I2C_CMD ... (A_ESP32C3_I2C_CMD + (ESP32C3_I2C_CMD_COUNT - 1) * 4):
        s->cmd_reg[(addr - A_ESP32C3_I2C_CMD) / 4] = value;
        break;
    case A_ESP32C3_I2C_SDA_HOLD:     s->sda_hold_reg     = value; break;
    case A_ESP32C3_I2C_SDA_SAMPLE:   s->sda_sample_reg   = value; break;
    case A_ESP32C3_I2C_HIGH_PERIOD:  s->high_period_reg  = value; esp32c3_i2c_updt_frequency(s); break;
    case A_ESP32C3_I2C_START_HOLD:   s->start_hold_reg   = value; break;
    case A_ESP32C3_I2C_RSTART_SETUP: s->rstart_setup_reg = value; break;
    case A_ESP32C3_I2C_STOP_HOLD:    s->stop_hold_reg    = value; break;
    case A_ESP32C3_I2C_STOP_SETUP:   s->stop_setup_reg   = value; break;
    case A_ESP32C3_I2C_CLK_CONF:
        if (s->has_clk_conf) {
            s->clk_conf_reg = value;
            esp32c3_i2c_updt_frequency(s);
        }
        break;
    default:  break;
    }
}

static void esp32c3_i2c_reset(DeviceState *dev)
{
    ESP32C3I2CState *s = ESP32C3_I2C(dev);

    timer_del(&s->event_timer);
    fifo8_reset(&s->rx_fifo);
    fifo8_reset(&s->tx_fifo);
    s->period_ns = 0;
    s->trans_ongoing = false;
    s->transaction_error = false;
    s->bytesTx = 0;
    s->bytesRx = 0;
    s->stateWaitRetries = 0;
    s->lastCMD = 0;
    s->lastOpcode = 0;
    s->sr_reg = 0;
    s->ctr_reg = 0;
    s->timeout_reg = 0;
    s->int_ena_reg = 0;
    s->int_raw_reg = 0;
    s->sda_hold_reg = 0;
    s->sda_sample_reg = 0;
    s->high_period_reg = 0;
    s->low_period_reg = 0;
    s->clk_conf_reg = s->has_clk_conf ? (1 << 21) : 0;
    s->start_hold_reg = 0;
    s->rstart_setup_reg = 0;
    s->stop_hold_reg = 0;
    s->stop_setup_reg = 0;
    memset(s->cmd_reg, 0, sizeof(s->cmd_reg));
    qemu_set_irq(s->irq, 0);
}

static const MemoryRegionOps esp32c3_i2c_ops = {
    .read = esp32c3_i2c_read,
    .write = esp32c3_i2c_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32c3_i2c_init(Object *obj)
{
    ESP32C3I2CState *s = ESP32C3_I2C(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &esp32c3_i2c_ops, s, TYPE_ESP32C3_I2C, ESP32C3_I2C_MEM_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);

    // s->bus = i2c_init_bus(DEVICE(s), "i2c"); // Native QEMU I2C bus is unused.

    fifo8_create(&s->tx_fifo, ESP32C3_I2C_FIFO_LENGTH);
    fifo8_create(&s->rx_fifo, ESP32C3_I2C_FIFO_LENGTH);
    s->clock_hz = simuGetApbFreq();
    simuApbFreqRegister(esp32c3_i2c_apb_changed, s);

    timer_init_ns(&s->event_timer, QEMU_CLOCK_VIRTUAL, esp32c3_i2c_event, s);
}

static void esp32c3_i2c_finalize(Object *obj)
{
    ESP32C3I2CState *s = ESP32C3_I2C(obj);

    simuApbFreqUnregister(esp32c3_i2c_apb_changed, s);
}

static void esp32c3_i2c_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    device_class_set_legacy_reset(dc, esp32c3_i2c_reset);
}

static const TypeInfo esp32c3_i2c_type_info = {
    .name = TYPE_ESP32C3_I2C,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ESP32C3I2CState),
    .instance_init = esp32c3_i2c_init,
    .instance_finalize = esp32c3_i2c_finalize,
    .class_init = esp32c3_i2c_class_init,
};

static void esp32c3_i2c_register_types(void)
{
    type_register_static(&esp32c3_i2c_type_info);
}

type_init(esp32c3_i2c_register_types)
