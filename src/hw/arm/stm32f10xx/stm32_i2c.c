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
#include "qemu/timer.h"

#include "hw/i2c/avrtwicodes.h"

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

#define I2C_BRIDGE_ADDRESS (1 << 15)
#define I2C_BRIDGE_READ    (1 << 14)
#define I2C_BRIDGE_ACK     (1 << 13)
#define I2C_BRIDGE_STOP    (1 << 12)

#define STM32_I2C_TWI_PENDING       0xfe
#define STM32_I2C_STATE_RETRY_LIMIT 1000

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
    uint64_t bit_time_ns;

    int clrseq;
    int needstop;
    int pending_op;
    uint32_t state_wait_retries;
    bool expected_read;
    bool expected_ack;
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

    qemu_set_irq(s->evt_irq, !!new_evt_irq_level);

    qemu_set_irq(s->err_irq, !!new_err_irq_level);
}

static void stm32_i2c_update_bit_time_ns(stm32I2c *s)
{
    uint64_t pclk_hz = (uint64_t)(s->I2C_CR2 & 0x3f) * 1000000;
    uint64_t ccr = s->I2C_CCR & 0x0fff;
    uint64_t clocks;

    if (pclk_hz < 2000000) pclk_hz = 2000000;

    if (!ccr) ccr = 1;

    if (s->I2C_CCR & (1 << 15)) clocks = ccr * ((s->I2C_CCR & (1 << 14)) ? 25 : 3);
    else                        clocks = ccr * 2;

    s->bit_time_ns = MAX(1ULL, (clocks * 1000000000ULL + pclk_hz - 1) / pclk_hz);
}

static void stm32_i2c_schedule(stm32I2c *s, int operation, uint64_t bit_count,
                               bool expected_ack)
{
    uint64_t delay_ns = s->bit_time_ns * bit_count + s->bit_time_ns/2;
    uint64_t now_ns = getQemu_ns();

    s->pending_op = operation;
    s->state_wait_retries = 0;
    s->expected_ack = expected_ack;
    if (operation == I2C_OP_ADDRESS)
        s->expected_read = !(s->I2C_SR2 & TRA_bit);

    timer_mod_ns(&s->event_timer, now_ns + delay_ns );
}

static void stm32_i2c_stop(stm32I2c *s);

static bool stm32_i2c_waiting_for_receiver_address(stm32I2c *s)
{
    return (s->I2C_SR2 & MSL_bit)
       && !(s->I2C_SR2 & TRA_bit)
       &&  (s->I2C_SR1 & ADDR_bit);
}

static void stm32_i2c_request_receive(stm32I2c *s)
{
    bool ack = s->I2C_CR1 & ACK_bit;
    m_arena->i2cRxReady[s->number] = 0;
    writeReg((s->iomem.addr & 0x000fffff) + I2C_DR_OFFSET,
             I2C_BRIDGE_READ | (ack ? I2C_BRIDGE_ACK : 0));
    stm32_i2c_schedule(s, I2C_OP_RECEIVE, 9, ack);
}

static void stm32_i2c_start_stop(stm32I2c *s)
{
    s->needstop = 0;
    writeReg((s->iomem.addr & 0x000fffff) + I2C_DR_OFFSET, I2C_BRIDGE_STOP);
    stm32_i2c_schedule(s, I2C_OP_STOP, 1, false);
}

/* Poll the SimulIDE side again later: the pin-level engine runs on us-scale
   clock events, so the expected TWI state may not be visible yet when the
   QEMU timer fires. Returns true if the operation is still pending (the
   caller must return immediately WITHOUT clearing pending_op), false when
   the retry budget is exhausted (caller must report a terminal failure). */
static bool stm32_i2c_event_retry(stm32I2c *s)
{
    uint64_t now_ns = getQemu_ns();

    if (s->state_wait_retries < STM32_I2C_STATE_RETRY_LIMIT) {
        s->state_wait_retries++;
        timer_mod_ns(&s->event_timer, now_ns + 1000);
        return true;
    }
    return false;
}

static void stm32_i2c_event_timeout(stm32I2c *s, int operation)
{
    printf("Qemu: stm32_i2c_event timed out waiting for operation %d\n", operation);

    /* A bridge timeout is not evidence of an I2C NACK or successful transfer.
       Report it as a bus error and leave operation-specific success flags clear. */
    s->I2C_SR1 |= BERR_bit;

    if (operation == I2C_OP_START)
        s->I2C_CR1 &= ~START_bit;
    else if (operation == I2C_OP_RECEIVE)
        m_arena->i2cRxReady[s->number] = 0;
    else if (operation == I2C_OP_STOP) {
        /* Do not re-dispatch a STOP that the bridge failed to complete. Keep
           MSL/BUSY set until firmware retries STOP or resets the peripheral. */
        s->I2C_CR1 &= ~STOP_bit;
        s->needstop = 0;
    }
}

static void stm32_i2c_event(void *opaque)
{
    stm32I2c *s = opaque;

    int operation = s->pending_op;
    bool acknowledged = false;

    if (operation == I2C_OP_NONE) {
        return;
    }

    uint64_t state = readReg( (s->iomem.addr & 0x000FFFFF) ); // This synchronizes with SimulIDE

    switch (operation) {
    case I2C_OP_NONE: return; // Handled before synchronizing with SimulIDE.
    case I2C_OP_START:
        if (state == TWI_START || state == TWI_REP_START) //
        {
            s->I2C_CR1 &= ~START_bit;
            s->I2C_SR1 |= SB_bit;
            s->I2C_SR2 |= MSL_bit | BUSY_bit;
        }
        else if (stm32_i2c_event_retry(s)) return; // state not visible yet, poll again
        else stm32_i2c_event_timeout(s, operation);

        break;
    case I2C_OP_ADDRESS:
        bool ok = false;
        if (s->expected_read) {
            acknowledged = (state == TWI_MRX_ADR_ACK);
            ok = acknowledged || (state == TWI_MRX_ADR_NACK);
        }else{
            acknowledged = (state == TWI_MTX_ADR_ACK);
            ok = acknowledged || (state == TWI_MTX_ADR_NACK);
        }

        if( !ok ) {
            /* State not visible yet: poll again WITHOUT touching ADDR/AF,
               they are only valid once the address byte was actually ACKed
               or NACKed on the bus. */
            if (stm32_i2c_event_retry(s)) return;
            stm32_i2c_event_timeout(s, operation);
            break;
        }

        if (acknowledged) s->I2C_SR1 |= ADDR_bit;
        else              s->I2C_SR1 |= AF_bit;
        break;
    case I2C_OP_TRANSMIT:
        acknowledged = (state == TWI_MTX_DATA_ACK);

        if( acknowledged || (state == TWI_MTX_DATA_NACK) ){
            if (!acknowledged) s->I2C_SR1 |= AF_bit;
            s->I2C_SR1 |= TxE_bit | BTF_bit;
        }
        else if (stm32_i2c_event_retry(s)) return; // state not visible yet, poll again
        else stm32_i2c_event_timeout(s, operation);
        break;
    case I2C_OP_RECEIVE: 
        if( state == TWI_MRX_DATA_ACK || state == TWI_MRX_DATA_NACK )
        {
            bool ack = (state == TWI_MRX_DATA_ACK);
            if( ack != s->expected_ack ) {
                printf("Qemu: stm32_i2c_event RECEIVE ACK mismatch expected=%d state=0x%02llx\n", s->expected_ack, state);
            }

            uint16_t data = m_arena->i2cRxData[s->number] & 0xff;
            m_arena->i2cRxReady[s->number] = 0;

            if (s->I2C_SR1 & RxNE_bit)
            {
                if (s->rx_buff_valid) s->I2C_SR1 |= OVR_bit;
                else {
                    s->RX_BUFF = data;
                    s->rx_buff_valid = 1;
                    s->I2C_SR1 |= BTF_bit;
                }
            } else {
                s->I2C_DR = data;
                s->I2C_SR1 |= RxNE_bit;
            }
        }
        else if (stm32_i2c_event_retry(s)) return; // state not visible yet, poll again
        else stm32_i2c_event_timeout(s, operation);
        break;
    case I2C_OP_STOP:
        if( state == TWI_NO_STATE ) stm32_i2c_stop(s);
        else if (stm32_i2c_event_retry(s)) return; // state not visible yet, poll again
        else stm32_i2c_event_timeout(s, operation);

        break;
    default:
        printf("Qemu: stm32_i2c_event op=UNKNOWN(%d)\n", operation);
        break;
    }

    s->pending_op = I2C_OP_NONE;
    s->state_wait_retries = 0;
    bool waiting_for_address = stm32_i2c_waiting_for_receiver_address(s);
    bool dispatch_stop = s->needstop &&
                         s->pending_op == I2C_OP_NONE &&
                         !waiting_for_address;

    if (dispatch_stop) stm32_i2c_start_stop(s);


    stm32_i2c_update_irq(s);
}

static void stm32_i2c_stop(stm32I2c *s)
{
    if (s->I2C_SR2 & TRA_bit) s->I2C_SR1 &= ~(TxE_bit | BTF_bit);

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
        {
            if (s->I2C_SR1 & BTF_bit) {
                if (s->rx_buff_valid) {
                    s->I2C_DR = s->RX_BUFF;
                    s->rx_buff_valid = 0;
                }
                s->I2C_SR1 &= ~BTF_bit;
            } else {
                s->I2C_SR1 &= ~RxNE_bit;
            }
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

    bool waiting_for_address = stm32_i2c_waiting_for_receiver_address(s);
    bool dispatch_stop = s->needstop &&
                         s->pending_op == I2C_OP_NONE &&
                         !waiting_for_address;
    //if (s->needstop) {
    //    printf("%llu - Qemu: stm32_i2c_read stop-check needstop=%d pending_op=%d waiting_for_receiver_address=%d dispatch=%d offset=0x%llx SR1=0x%04x SR2=0x%04x\n",
    //           (unsigned long long)getQemu_ns(), s->needstop,
    //            s->pending_op, waiting_for_address, dispatch_stop,
    //            (unsigned long long)offset, (unsigned)s->I2C_SR1,
    //            (unsigned)s->I2C_SR2);
    //}
    if (dispatch_stop) {
        stm32_i2c_start_stop(s);
    }
    stm32_i2c_update_irq(s);

    return r;
}

static void stm32_i2c_write_CR1(stm32I2c *s, uint16_t value)
{
    bool start = value & START_bit;
    bool stop  = value & STOP_bit;
    bool enabled;
    uint16_t newCR1 = value & I2C_CR1_WRITABLE_MASK;

    //printf("%llu - Qemu: stm32_i2c_write_CR1 value=0x%04x newCR1=0x%04x start=%d stop=%d pending_op=%d needstop=%d\n",
    //       (unsigned long long)getQemu_ns(), (unsigned)value,
    //       (unsigned)newCR1, start, stop, s->pending_op, s->needstop);

    if (s->clrseq && (s->I2C_SR1 & STOPF_bit))
        s->I2C_SR1 &= ~STOPF_bit;

    s->clrseq = 0;

    if (newCR1 & SWRTS_bit)
    {
        timer_del(&s->event_timer);
        s->pending_op = I2C_OP_NONE;
        s->state_wait_retries = 0;
        s->expected_read = false;
        s->expected_ack = false;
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
        stm32_i2c_update_bit_time_ns(s);
        s->rx_buff_valid = 0;
        s->clrseq = 0;
        s->needstop = 0;
        m_arena->i2cRxReady[s->number] = 0;
        writeReg((s->iomem.addr & 0x000fffff) + I2C_CR1_OFFSET, 0);
        stm32_i2c_update_irq(s);
        return;
    }

    enabled = newCR1 & PE_bit;
    s->I2C_CR1 = newCR1;

    if (!enabled) {
        timer_del(&s->event_timer);
        s->pending_op = I2C_OP_NONE;
        s->state_wait_retries = 0;
        s->expected_read = false;
        s->expected_ack = false;
        s->I2C_SR1 = 0;
        s->I2C_SR2 = 0;
        s->clrseq = 0;
        s->needstop = 0;
        s->rx_buff_valid = 0;
        m_arena->i2cRxReady[s->number] = 0;
    }

    writeReg((s->iomem.addr & 0x000fffff) + I2C_CR1_OFFSET, newCR1 & ~STOP_bit);

    if (enabled && start) {
        s->I2C_SR1 &= ~(SB_bit | ADDR_bit | TxE_bit | BTF_bit);
        stm32_i2c_schedule(s, I2C_OP_START, 0, false);
    }
    if (enabled && stop) {
        s->needstop = 1;
        bool waiting_for_address = stm32_i2c_waiting_for_receiver_address(s);
        bool dispatch_stop = s->pending_op == I2C_OP_NONE && !waiting_for_address;
        //printf("%llu - Qemu: stm32_i2c_write_CR1 STOP request pending_op=%d needstop=%d waiting_for_receiver_address=%d dispatch=%d SR1=0x%04x SR2=0x%04x\n",
        //       (unsigned long long)getQemu_ns(), s->pending_op, s->needstop,
        //       waiting_for_address, dispatch_stop, (unsigned)s->I2C_SR1,
        //       (unsigned)s->I2C_SR2);
        if (dispatch_stop) stm32_i2c_start_stop(s);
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
    stm32_i2c_update_bit_time_ns(s);
    writeReg((s->iomem.addr & 0x000fffff) + I2C_CR2_OFFSET, s->I2C_CR2);
    stm32_i2c_update_irq(s);
}

static void stm32_i2c_write_DR(stm32I2c *s, uint16_t value)
{
    s->I2C_DR = value & 0xff;

    /* A DR write ends the SR flag-read episode (e.g. Master_SB handing over
       to the ADDR episode). Without this, a stale clrseq latched by an SR1
       read in a previous IRQ episode would let the next episode's entry SR2
       read (HAL EV handler reads SR2 first) clear ADDR prematurely. On real
       HW only an ordered SR1-then-SR2 sequence clears ADDR. */
    s->clrseq = 0;

    if (!(s->I2C_CR1 & PE_bit) || s->pending_op != I2C_OP_NONE) {
        return;
    }

    if (s->I2C_SR1 & SB_bit) {
        s->I2C_SR1 &= ~SB_bit;
        s->I2C_SR1 &= ~(ADDR_bit | TxE_bit | BTF_bit);
        if (s->I2C_DR & 1) s->I2C_SR2 &= ~TRA_bit;
        else               s->I2C_SR2 |= TRA_bit;

        writeReg((s->iomem.addr & 0x000fffff) + I2C_DR_OFFSET, s->I2C_DR | I2C_BRIDGE_ADDRESS);
        stm32_i2c_schedule(s, I2C_OP_ADDRESS, 9, false);
    }
    else if ((s->I2C_SR2 & (MSL_bit | TRA_bit)) == (MSL_bit | TRA_bit)) {
        s->I2C_SR1 &= ~(TxE_bit | BTF_bit);
        writeReg((s->iomem.addr & 0x000fffff) + I2C_DR_OFFSET, s->I2C_DR);
        stm32_i2c_schedule(s, I2C_OP_TRANSMIT, 9, false);
    }

    stm32_i2c_update_irq(s);
}

static void stm32_i2c_write(void *arg, hwaddr offset, uint64_t data, unsigned size)
{
    stm32I2c *s = arg;
    uint16_t value = data;

    switch (offset) {
    case I2C_CR1_OFFSET: stm32_i2c_write_CR1(s, value); break;
    case I2C_CR2_OFFSET: stm32_i2c_write_CR2(s, value); break;
    case I2C_OAR1_OFFSET: s->I2C_OAR1 = value & 0x83ff; break;
    case I2C_OAR2_OFFSET: s->I2C_OAR2 = value & 0x00ff; break;
    case I2C_DR_OFFSET: stm32_i2c_write_DR(s, value);   break;
    case I2C_SR1_OFFSET:
        s->I2C_SR1 &= value | ~I2C_SR1_ERROR_MASK; break;
    case I2C_CCR_OFFSET:
        s->I2C_CCR = value & I2C_CCR_WRITABLE_MASK;
        stm32_i2c_update_bit_time_ns(s);
        writeReg((s->iomem.addr & 0x000fffff) + I2C_CCR_OFFSET, s->I2C_CCR);
        break;
    case I2C_TRISE_OFFSET: s->I2C_TRISE = value & 0x3f; break;
    case I2C_SR2_OFFSET: /* Read-only register. */      break;
    default:                                            break;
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
    stm32_i2c_update_bit_time_ns(s);
    s->clrseq = 0;
    s->needstop = 0;
    s->pending_op = I2C_OP_NONE;
    s->state_wait_retries = 0;
    s->expected_read = false;
    s->expected_ack = false;
    s->rx_buff_valid = 0;
    m_arena->i2cRxReady[s->number] = 0;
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
    stm32_i2c_update_bit_time_ns(s);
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
