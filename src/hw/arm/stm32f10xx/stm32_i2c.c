/*-
 * Copyright (c) 2013
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
/*
 * QEMU model of the stm32 I2C controller.
 */

#include "qemu/osdep.h"
#include "hw/sysbus.h"
#include "hw/arm/stm32f10xx/stm32f10xx.h"
#include "hw/irq.h"
#include "qemu/log.h"
#include "qemu/timer.h"

#include "system/simuliface.h"

#define I2C_CR1_OFFSET   0x00
#define I2C_CR2_OFFSET   0x04
#define I2C_OAR1_OFFSET  0x08
#define I2C_OAR2_OFFSET  0x0c
#define I2C_DR_OFFSET    0x10
#define I2C_SR1_OFFSET   0x14
#define I2C_SR2_OFFSET   0x18
#define I2C_CCR_OFFSET   0x1c
#define I2C_TRISE_OFFSET 0x20

#define I2C_CR1_WRITABLE_MASK 0xBFFB
#define I2C_CR2_WRITABLE_MASK 0x1F3F
#define I2C_CCR_WRITABLE_MASK 0xCFFF
#define I2C_RX_RETRIES 16

#define I2C_BRIDGE_ADDRESS (1 << 15)
#define I2C_BRIDGE_READ    (1 << 14)
#define I2C_BRIDGE_ACK     (1 << 13)
#define I2C_BRIDGE_STOP    (1 << 12)

// CR1 bits
#define PE_bit          (1<<0)
#define SMBUS_bit       (1<<1)
#define SMBTYPE_bit     (1<<3)
#define ENARB_bit       (1<<4)
#define ENPEC_bit       (1<<5)
#define ENGC_bit        (1<<6)
#define NOSTRETCH_bit   (1<<7)
#define START_bit       (1<<8)
#define STOP_bit        (1<<9)
#define ACK_bit         (1<<10)
#define POS_bit         (1<<11)
#define PEC_bit         (1<<12)
#define ALERT_bit       (1<<13)
#define SWRTS_bit       (1<<15)

// CR2 bits
#define ITERREN_bit     (1<<8)
#define ITEVTEN_bit     (1<<9)
#define ITBUFEN_bit     (1<<10)
#define DMAEN_bit       (1<<11)
#define LAST_bit        (1<<12)

// SR1 bits
#define SB_bit          (1<<0)
#define ADDR_bit        (1<<1)
#define BTF_bit         (1<<2)
#define ADD10_bit       (1<<3)
#define STOPF_bit       (1<<4)
#define RxNE_bit        (1<<6)
#define TxE_bit         (1<<7)
#define BERR_bit        (1<<8)
#define ARLO_bit        (1<<9)
#define AF_bit          (1<<10)
#define OVR_bit         (1<<11)
#define PECERR_bit      (1<<12)
#define TIMEOUT_bit     (1<<14)
#define SMBALERT_bit    (1<<15)

#define I2C_SR1_ERROR_MASK (BERR_bit | ARLO_bit | AF_bit | OVR_bit | \
                            PECERR_bit | TIMEOUT_bit | SMBALERT_bit)

// SR2 bits
#define MSL_bit         (1<<0)
#define BUSY_bit        (1<<1)
#define TRA_bit         (1<<2)


#define DPRINTF(fmt, ...)

typedef struct stm32I2c {
    SysBusDevice busdev;
    MemoryRegion iomem;

    qemu_irq evt_irq;
    qemu_irq err_irq;

    QEMUTimer event_timer;

    stm32_periph_t periph;

    uint16_t I2C_CR1  ;
    uint16_t I2C_CR2  ;
    uint16_t I2C_OAR1 ;
    uint16_t I2C_OAR2 ;
    uint16_t I2C_DR   ;
    uint16_t RX_BUFF  ;
    uint16_t I2C_SR1  ;
    uint16_t I2C_SR2  ;
    uint16_t I2C_CCR  ;
    uint16_t I2C_TRISE;

    int clrseq;
    int needstop;
    int rxWaitCount;
    int pending_op;
    int rx_buff_valid;

    uint8_t number;
} stm32I2c;

enum stm32I2cOperation {
    I2C_OP_NONE,
    I2C_OP_START,
    I2C_OP_ADDRESS,
    I2C_OP_TRANSMIT,
    I2C_OP_RECEIVE,
    I2C_OP_STOP
};

// Routine which updates the I2C's IRQs.  This should be called whenever an interrupt-related flag is updated.
static void stm32_i2c_update_irq(stm32I2c *s)
{
    int new_err_irq_level = 0;
    if( s->I2C_CR2 & ITERREN_bit) {
        new_err_irq_level =  (s->I2C_SR1  & BERR_bit)
                           | (s->I2C_SR1  & ARLO_bit)
                           | (s->I2C_SR1  & AF_bit)
                           | (s->I2C_SR1  & OVR_bit)
                           | (s->I2C_SR1  & PECERR_bit)
                           | (s->I2C_SR1  & TIMEOUT_bit)
                           | (s->I2C_SR1  & SMBALERT_bit);
    }

    int new_evt_irq_level = 0;
    if( s->I2C_CR2 & ITEVTEN_bit) {
        new_evt_irq_level =  (s->I2C_SR1  & SB_bit)
                           | (s->I2C_SR1  & ADDR_bit)
                           | (s->I2C_SR1  & ADD10_bit)
                           | (s->I2C_SR1  & STOPF_bit)
                           | (s->I2C_SR1  & BTF_bit);

        if( s->I2C_CR2 & ITBUFEN_bit) {
            new_evt_irq_level |= (s->I2C_SR1  & TxE_bit)
                               | (s->I2C_SR1  & RxNE_bit);
        }
    }

    DPRINTF("%s %s: setting evt_irq to %d\n", __func__, s->busdev.parent_obj.id, !!new_evt_irq_level);
    qemu_set_irq(s->evt_irq, !!new_evt_irq_level);

    DPRINTF("%s %s: setting err_irq to %d\n", __func__, s->busdev.parent_obj.id, !!new_err_irq_level);
    qemu_set_irq(s->err_irq, !!new_err_irq_level);
}

static uint64_t stm32_i2c_bit_time_ns(stm32I2c *s)
{
    uint64_t pclk_hz = (uint64_t)(s->I2C_CR2 & 0x3f) * 1000000;
    uint64_t ccr = s->I2C_CCR & 0x0fff;
    uint64_t clocks;

    if (pclk_hz < 2000000) {
        pclk_hz = 2000000;
    }
    if (!ccr) {
        ccr = 1;
    }

    if (s->I2C_CCR & (1 << 15)) {
        clocks = ccr * ((s->I2C_CCR & (1 << 14)) ? 25 : 3);
    } else {
        clocks = ccr * 2;
    }

    return MAX(1ULL, (clocks * 1000000000ULL + pclk_hz - 1) / pclk_hz);
}

static void stm32_i2c_schedule(stm32I2c *s, int operation, uint64_t bit_count)
{
    uint64_t delay_ns = stm32_i2c_bit_time_ns(s) * bit_count;

    s->pending_op = operation;
    s->rxWaitCount = 0;
    timer_mod_ns(&s->event_timer, getQemu_ns() + MAX(1ULL, delay_ns));
}

static void stm32_i2c_stop(stm32I2c *s);

static bool stm32_i2c_waiting_for_receiver_address(stm32I2c *s)
{
    return (s->I2C_SR2 & MSL_bit) && !(s->I2C_SR2 & TRA_bit) &&
           (s->I2C_SR1 & ADDR_bit);
}

static void stm32_i2c_request_receive(stm32I2c *s)
{
    m_arena->stm32I2cRxReady[s->number] = 0;
    writeReg((s->iomem.addr & 0x000fffff) + I2C_DR_OFFSET,
             I2C_BRIDGE_READ | ((s->I2C_CR1 & ACK_bit) ? I2C_BRIDGE_ACK : 0));
    stm32_i2c_schedule(s, I2C_OP_RECEIVE, 9);
}

static void stm32_i2c_start_stop(stm32I2c *s)
{
    s->needstop = 0;
    writeReg((s->iomem.addr & 0x000fffff) + I2C_DR_OFFSET, I2C_BRIDGE_STOP);
    stm32_i2c_schedule(s, I2C_OP_STOP, 1);
}

static void stm32_i2c_event(void *opaque)
{
    stm32I2c *s = opaque;
    int operation = s->pending_op;
    bool acknowledged = true;

    if (operation == I2C_OP_NONE) {
        return;
    }

    if (operation == I2C_OP_RECEIVE && !m_arena->stm32I2cRxReady[s->number]) {
        if (s->rxWaitCount++ < I2C_RX_RETRIES) {
            timer_mod_ns(&s->event_timer,
                         getQemu_ns() + stm32_i2c_bit_time_ns(s));
            return;
        }
        s->I2C_SR1 |= AF_bit;
        s->I2C_DR = 0xff;
        s->I2C_SR1 |= RxNE_bit;
    } else if (operation == I2C_OP_RECEIVE) {
        uint16_t data = m_arena->stm32I2cRxData[s->number] & 0xff;
        m_arena->stm32I2cRxReady[s->number] = 0;
        if (s->I2C_SR1 & RxNE_bit) {
            if (s->rx_buff_valid) {
                s->I2C_SR1 |= OVR_bit;
            } else {
                s->RX_BUFF = data;
                s->rx_buff_valid = 1;
                s->I2C_SR1 |= BTF_bit;
            }
        } else {
            s->I2C_DR = data;
            s->I2C_SR1 |= RxNE_bit;
        }
    } else if ((operation == I2C_OP_ADDRESS ||
                operation == I2C_OP_TRANSMIT) &&
               !m_arena->stm32I2cAckReady[s->number]) {
        if (s->rxWaitCount++ < I2C_RX_RETRIES) {
            timer_mod_ns(&s->event_timer,
                         getQemu_ns() + stm32_i2c_bit_time_ns(s));
            return;
        }
        acknowledged = false;
    } else if (operation == I2C_OP_ADDRESS ||
               operation == I2C_OP_TRANSMIT) {
        acknowledged = m_arena->stm32I2cAck[s->number];
        m_arena->stm32I2cAckReady[s->number] = 0;
    }

    s->pending_op = I2C_OP_NONE;
    switch (operation) {
    case I2C_OP_START:
        s->I2C_CR1 &= ~START_bit;
        s->I2C_SR1 |= SB_bit;
        s->I2C_SR2 |= MSL_bit | BUSY_bit;
        break;
    case I2C_OP_ADDRESS:
        if (acknowledged) {
            s->I2C_SR1 |= ADDR_bit;
        } else {
            s->I2C_SR1 |= AF_bit;
        }
        break;
    case I2C_OP_TRANSMIT:
        if (!acknowledged) {
            s->I2C_SR1 |= AF_bit;
        }
        s->I2C_SR1 |= TxE_bit | BTF_bit;
        break;
    case I2C_OP_RECEIVE:
        if ((s->I2C_CR1 & ACK_bit) && !s->needstop && !s->rx_buff_valid) {
            stm32_i2c_request_receive(s);
        }
        break;
    case I2C_OP_STOP:
        stm32_i2c_stop(s);
        break;
    default:
        break;
    }

    if (s->needstop && s->pending_op == I2C_OP_NONE &&
        !stm32_i2c_waiting_for_receiver_address(s)) {
        stm32_i2c_start_stop(s);
    }
    stm32_i2c_update_irq(s);
}

static void stm32_i2c_stop(stm32I2c *s)
{
    if (s->I2C_SR2 & TRA_bit) {
        s->I2C_SR1 &= ~(TxE_bit | BTF_bit);
    }
    s->I2C_CR1 &= ~STOP_bit;
    s->I2C_SR2 &= ~(MSL_bit | BUSY_bit | TRA_bit);
    s->needstop = 0;
    stm32_i2c_update_irq(s);
}

static uint64_t stm32_i2c_read(void *arg, hwaddr offset, unsigned size)
{
    stm32I2c *s = arg;
    uint16_t r = 0;

    switch (offset) {
    case I2C_CR1_OFFSET:  r = s->I2C_CR1; break;
    case I2C_CR2_OFFSET:  r = s->I2C_CR2; break;
    case I2C_OAR1_OFFSET: r = s->I2C_OAR1; break;
    case I2C_OAR2_OFFSET: r = s->I2C_OAR2; break;
    case I2C_DR_OFFSET:
        r = s->I2C_DR;
        if (s->I2C_SR1 & BTF_bit) {
            if (s->rx_buff_valid) {
                s->I2C_DR = s->RX_BUFF;
                s->rx_buff_valid = 0;
            }
            s->I2C_SR1 &= ~BTF_bit;
        } else {
            s->I2C_SR1 &= ~RxNE_bit;
        }
        s->clrseq = 0;
        if ((s->I2C_SR2 & MSL_bit) && !(s->I2C_SR2 & TRA_bit) &&
            (s->I2C_CR1 & ACK_bit) && !s->needstop &&
            !s->rx_buff_valid && s->pending_op == I2C_OP_NONE) {
            stm32_i2c_request_receive(s);
        }
        break;
    case I2C_SR1_OFFSET:
        r = s->I2C_SR1;
        s->clrseq = 1;
        break;
    case I2C_SR2_OFFSET:
        r = s->I2C_SR2;
        if (s->clrseq) {
            bool addr_cleared = s->I2C_SR1 & ADDR_bit;
            s->I2C_SR1 &= ~ADDR_bit;
            s->clrseq = 0;
            if (addr_cleared && (s->I2C_SR2 & MSL_bit) &&
                (s->I2C_SR2 & TRA_bit)) {
                s->I2C_SR1 |= TxE_bit;
            } else if (addr_cleared && (s->I2C_SR2 & MSL_bit) &&
                       s->pending_op == I2C_OP_NONE) {
                stm32_i2c_request_receive(s);
            }
        }
        break;
    case I2C_CCR_OFFSET:   r = s->I2C_CCR; break;
    case I2C_TRISE_OFFSET: r = s->I2C_TRISE; break;
    default:
        s->clrseq = 0;
        break;
    }

    if (s->needstop && s->pending_op == I2C_OP_NONE &&
        !stm32_i2c_waiting_for_receiver_address(s)) {
        stm32_i2c_start_stop(s);
    }
    stm32_i2c_update_irq(s);
    DPRINTF("%s %s: offset 0x" HWADDR_FMT_plx ", result: 0x%x\n",
            __func__, s->busdev.parent_obj.id, offset, r);

    return r;
}

static void stm32_i2c_write_CR1(stm32I2c *s, uint16_t value)
{
    bool start = value & START_bit;
    bool stop = value & STOP_bit;
    bool enabled;
    uint16_t newCR1 = value & I2C_CR1_WRITABLE_MASK;

    if (s->clrseq && (s->I2C_SR1 & STOPF_bit)) {
        s->I2C_SR1 &= ~STOPF_bit;
    }
    s->clrseq = 0;

    if (newCR1 & SWRTS_bit) {
        timer_del(&s->event_timer);
        s->pending_op = I2C_OP_NONE;
        s->I2C_CR1 = 0;
        s->I2C_CR2 = 0;
        s->I2C_OAR1 = 0;
        s->I2C_OAR2 = 0;
        s->I2C_DR = 0;
        s->RX_BUFF = 0;
        s->I2C_SR1 = 0;
        s->I2C_SR2 = 0;
        s->I2C_CCR = 0;
        s->I2C_TRISE = 0;
        s->rx_buff_valid = 0;
        s->needstop = 0;
        m_arena->stm32I2cRxReady[s->number] = 0;
        m_arena->stm32I2cAckReady[s->number] = 0;
        writeReg((s->iomem.addr & 0x000fffff) + I2C_CR1_OFFSET, 0);
        stm32_i2c_update_irq(s);
        return;
    }

    enabled = newCR1 & PE_bit;
    s->I2C_CR1 = newCR1;

    if (!enabled) {
        timer_del(&s->event_timer);
        s->pending_op = I2C_OP_NONE;
        s->I2C_SR1 = 0;
        s->I2C_SR2 = 0;
        s->needstop = 0;
        s->rx_buff_valid = 0;
        m_arena->stm32I2cRxReady[s->number] = 0;
        m_arena->stm32I2cAckReady[s->number] = 0;
    }

    writeReg((s->iomem.addr & 0x000fffff) + I2C_CR1_OFFSET,
             newCR1 & ~STOP_bit);

    if (enabled && start) {
        s->I2C_SR1 &= ~(SB_bit | ADDR_bit | TxE_bit | BTF_bit);
        stm32_i2c_schedule(s, I2C_OP_START, 1);
    }
    if (enabled && stop) {
        s->needstop = 1;
        if (s->pending_op == I2C_OP_NONE &&
            !stm32_i2c_waiting_for_receiver_address(s)) {
            stm32_i2c_start_stop(s);
        }
    }
    if (enabled && (s->I2C_SR2 & MSL_bit) &&
        !(s->I2C_SR2 & TRA_bit) && (s->I2C_CR1 & ACK_bit) &&
        !(s->I2C_SR1 & ADDR_bit) && !s->needstop &&
        s->pending_op == I2C_OP_NONE && !(s->I2C_SR1 & RxNE_bit)) {
        stm32_i2c_request_receive(s);
    }

    stm32_i2c_update_irq(s);
}

static void stm32_i2c_write_CR2(stm32I2c *s, uint16_t value)
{
    s->I2C_CR2 = value & I2C_CR2_WRITABLE_MASK;
    writeReg((s->iomem.addr & 0x000fffff) + I2C_CR2_OFFSET, s->I2C_CR2);
    stm32_i2c_update_irq(s);
}

static void stm32_i2c_write_DR(stm32I2c *s, uint16_t value)
{
    s->I2C_DR = value & 0xff;

    if (!(s->I2C_CR1 & PE_bit) || s->pending_op != I2C_OP_NONE) {
        return;
    }

    if (s->I2C_SR1 & SB_bit) {
        s->I2C_SR1 &= ~SB_bit;
        s->I2C_SR1 &= ~(ADDR_bit | TxE_bit | BTF_bit);
        if (s->I2C_DR & 1) {
            s->I2C_SR2 &= ~TRA_bit;
        } else {
            s->I2C_SR2 |= TRA_bit;
        }
        m_arena->stm32I2cAckReady[s->number] = 0;
        writeReg((s->iomem.addr & 0x000fffff) + I2C_DR_OFFSET,
                 s->I2C_DR | I2C_BRIDGE_ADDRESS);
        stm32_i2c_schedule(s, I2C_OP_ADDRESS, 9);
    } else if ((s->I2C_SR2 & (MSL_bit | TRA_bit)) == (MSL_bit | TRA_bit)) {
        s->I2C_SR1 &= ~(TxE_bit | BTF_bit);
        m_arena->stm32I2cAckReady[s->number] = 0;
        writeReg((s->iomem.addr & 0x000fffff) + I2C_DR_OFFSET, s->I2C_DR);
        stm32_i2c_schedule(s, I2C_OP_TRANSMIT, 9);
    }

    stm32_i2c_update_irq(s);
}

static void stm32_i2c_write(void *arg, hwaddr offset, uint64_t data, unsigned size)
{
    stm32I2c *s = arg;
    uint16_t value = data;

    DPRINTF("%s %s: offset 0x" HWADDR_FMT_plx ", data: 0x%" PRIx64 ", size:%u\n",
            __func__, s->busdev.parent_obj.id, offset, data, size);

    switch (offset) {
    case I2C_CR1_OFFSET:
        stm32_i2c_write_CR1(s, value);
        break;
    case I2C_CR2_OFFSET:
        stm32_i2c_write_CR2(s, value);
        break;
    case I2C_OAR1_OFFSET:
        s->I2C_OAR1 = value & 0x83ff;
        break;
    case I2C_OAR2_OFFSET:
        s->I2C_OAR2 = value & 0x00ff;
        break;
    case I2C_DR_OFFSET:
        stm32_i2c_write_DR(s, value);
        break;
    case I2C_SR1_OFFSET:
        s->I2C_SR1 &= value | (uint16_t)~I2C_SR1_ERROR_MASK;
        break;
    case I2C_CCR_OFFSET:
        s->I2C_CCR = value & I2C_CCR_WRITABLE_MASK;
        writeReg((s->iomem.addr & 0x000fffff) + I2C_CCR_OFFSET, s->I2C_CCR);
        break;
    case I2C_TRISE_OFFSET:
        s->I2C_TRISE = value & 0x3f;
        break;
    case I2C_SR2_OFFSET:
        /* Read-only register. */
        break;
    default:
        break;
    }
    stm32_i2c_update_irq(s);
}

static const MemoryRegionOps stm32_i2c_ops = {
    .read = stm32_i2c_read,
    .write = stm32_i2c_write,
    .endianness = DEVICE_LITTLE_ENDIAN
};

static void stm32_i2c_reset(DeviceState *dev)
{
    stm32I2c *s = STM32_I2C(dev);

    timer_del(&s->event_timer);
    s->I2C_CR1 = 0;
    s->I2C_CR2 = 0;
    s->I2C_OAR1 = 0;
    s->I2C_OAR2 = 0;
    s->I2C_DR = 0;
    s->RX_BUFF = 0;
    s->I2C_SR1 = 0;
    s->I2C_SR2 = 0;
    s->I2C_CCR = 0;
    s->I2C_TRISE = 0;
    s->clrseq = 0;
    s->needstop = 0;
    s->rxWaitCount = 0;
    s->pending_op = I2C_OP_NONE;
    s->rx_buff_valid = 0;
    m_arena->stm32I2cRxReady[s->number] = 0;
    m_arena->stm32I2cAckReady[s->number] = 0;
    stm32_i2c_update_irq(s);
}

static void stm32_i2c_init(Object *obj)
{
    stm32I2c *s = STM32_I2C(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &stm32_i2c_ops, s, TYPE_STM32_I2C, 0x3ff);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->evt_irq);
    sysbus_init_irq(sbd, &s->err_irq);
    timer_init_ns(&s->event_timer, QEMU_CLOCK_VIRTUAL, stm32_i2c_event, s);
}

void stm32_i2c_set_number( stm32I2c *i2c, int i2c_num ) {
    i2c->number = i2c_num;
}

static Property stm32_i2c_properties[] = {
    DEFINE_PROP_INT32("periph", stm32I2c, periph, -1),
    DEFINE_PROP_END_OF_LIST()
};

static void stm32_i2c_class_init(ObjectClass *c, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(c);

    //dc->reset = stm32_i2c_reset;
    device_class_set_legacy_reset( dc,stm32_i2c_reset);
    device_class_set_props(dc, stm32_i2c_properties);
}

static const TypeInfo stm32_i2c_info = {
    .name = TYPE_STM32_I2C,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(stm32I2c),
    .instance_init = stm32_i2c_init,
    .class_init = stm32_i2c_class_init,
};

static void
stm32_i2c_register_types(void)
{
    type_register_static(&stm32_i2c_info);
}

type_init(stm32_i2c_register_types)
