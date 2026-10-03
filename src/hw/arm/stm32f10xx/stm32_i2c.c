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
#include "hw/i2c/i2c.h"
#include "hw/irq.h"
#include "qemu/log.h"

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
//#define I2C_MAX      (0x24 / 4)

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

    I2CBus *bus;

    stm32_periph_t periph;

    uint16_t I2C_CR1  ;
    uint16_t I2C_CR2  ;
    uint16_t I2C_OAR1 ;
    uint16_t I2C_OAR2 ;
    uint16_t I2C_DR   ;
    uint16_t I2C_SR1  ;
    uint16_t I2C_SR2  ;
    uint16_t I2C_CCR  ;
    uint16_t I2C_TRISE;

    uint16_t RX_BUFF;
    int clrseq;
    int needstop;

    uint8_t number;
} stm32I2c;

enum qemuTwiAction {
    SIM_I2C_START_READ=1,
    SIM_I2C_START_WRITE,
    SIM_I2C_START_WRITE_ASYNC,
    SIM_I2C_STOP,
    SIM_I2C_NOACK, /* Masker NACKed a receive byte.  */
    SIM_I2C_WRITE,
    SIM_I2C_READ,
    SIM_I2C_MATCH,
    SIM_I2C_FREQ
};

enum stm32TwiAction_t {
    STM32_TWI_CR1=100,
    STM32_TWI_CR2,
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

static void stm32_i2c_stop(stm32I2c *s)
{
    i2c_end_transfer(s->bus);
    s->I2C_CR1 &= ~STOP_bit;
    s->I2C_SR1 &= ~TxE_bit;
    s->I2C_SR1 &= ~BTF_bit;
    s->I2C_SR2 &= ~MSL_bit;
    s->I2C_SR2 &= ~BUSY_bit;
    s->I2C_SR2 &= ~TRA_bit;
    s->needstop = 0;
    stm32_i2c_update_irq(s);
}

static uint64_t stm32_i2c_read(void *arg, hwaddr offset, unsigned size)
{
    stm32I2c *s = arg;
    uint16_t r = UINT16_MAX;

    ///if( offset < I2C_MAX) r = s->regs[offset];

    DPRINTF("%s %s:  register %s, result: 0x%x\n", __func__, s->busdev.parent_obj.id, reg_name, r);

    switch (offset) {
       case I2C_SR1_OFFSET: s->clrseq = 1; break;
       case I2C_SR2_OFFSET:
            if( s->clrseq == 1 ){
                s->I2C_SR1 &= ~ADDR_bit;
                stm32_i2c_update_irq(s);
                s->clrseq = 0;
            }
       break;
       case I2C_DR_OFFSET:
            if(s->I2C_SR1 & BTF_bit){
                if( s->clrseq ){
                    s->I2C_SR1 &= ~BTF_bit;
                    s->clrseq = 0;
                }
                s->I2C_DR = s->RX_BUFF;
            }
            else{
                s->I2C_SR1 &= ~RxNE_bit;
                if( !s->needstop ){
                    s->I2C_DR = i2c_recv(s->bus);
                    s->I2C_SR1 |= RxNE_bit;
                }
            }
            if( !s->needstop ) stm32_i2c_update_irq(s);
       break;
       default: s->clrseq = 0; break;
    }
    if( s->needstop ) stm32_i2c_stop(s);

    return r;
}

static void stm32_i2c_write_CR1( stm32I2c *s, uint16_t newCR1 )
{
    if( s->I2C_CR1 == newCR1 ) return;
    s->I2C_CR1 = newCR1;

    if( newCR1 & ACK_bit )
    {
        if( (s->I2C_SR2 & MSL_bit)&&(!(s->I2C_SR2 & TRA_bit)) )
        {
            if( !(s->I2C_SR1 & RxNE_bit) ) {
                /// s->I2C_DR = i2c_recv(s->bus);
                s->I2C_SR1 |= RxNE_bit;
            }
            else if( !(s->I2C_SR1 & BTF_bit) ){
                s->RX_BUFF = i2c_recv(s->bus);
                s->I2C_SR1 |= BTF_bit;
            }
        }
    }
    if( newCR1 & START_bit) {
        // For now, abort all attempted master transfers with a bus error
        //s->I2C_SR1 |= BERR_bit;
        /// TODO: i2c_end_transfer( s->bus );
        s->I2C_CR1 &= ~START_bit;
        s->I2C_SR1 |= SB_bit;
        s->I2C_SR1 &= ~TxE_bit;
        s->I2C_SR1 &= ~BTF_bit;
        s->I2C_SR2 |= MSL_bit;
        s->I2C_SR2 |= BUSY_bit;
    }
    if( newCR1 & STOP_bit ) s->needstop = 1;

    if( (newCR1 & PE_bit) == 0) {//Peripheral enable
        s->I2C_SR1 = 0;
        s->I2C_SR2 = 0;
    }

    writeReg( (s->iomem.addr & 0x000FFFFF)+I2C_CR1_OFFSET, newCR1 );

    /// if( !m_arena->running ) return;

    /// m_arena->simuAction = SIM_I2C;
    /// m_arena->data8  = STM32_TWI_CR1;
    /// m_arena->data16 = s->number;
    /// m_arena->data32 = newCR1;
    /// doAction();
}

static void stm32_i2c_write_CR2( stm32I2c *s, uint16_t newCR2 )
{
    if( s->I2C_CR2 == newCR2 ) return;
    s->I2C_CR2 = newCR2;

    // Bits 5:0 FREQ[5:0]: Peripheral clock frequency
    uint16_t freqMHz = newCR2 & 0b111111;
    if( freqMHz < 2 ) freqMHz = 2;        // Minimum allowed frequency is 2 MHz

    writeReg( (s->iomem.addr & 0x000FFFFF)+I2C_CR2_OFFSET, newCR2 );

    /// if( !m_arena->running ) return;

    /// m_arena->simuAction = SIM_I2C;
    /// m_arena->data8  = SIM_I2C_FREQ;
    /// m_arena->data16 = s->number;
    /// m_arena->data32 = freqMHz;
    /// doAction();
}

static void stm32_i2c_write_DR( stm32I2c *s, uint16_t newDR )
{
    if( s->I2C_SR1 & TxE_bit ) // Data Reg empty: send data
    {
        /// TODO: i2c_send( s->bus, (uint8_t)newDR );
        s->I2C_SR1 &= ~RxNE_bit;
        //s->I2C_SR1 &= ~BTF_bit;
        s->I2C_SR1 |= BTF_bit;

        writeReg( (s->iomem.addr & 0x000FFFFF)+I2C_DR_OFFSET, newDR | 1<<15 );

        /// if( !m_arena->running ) return;
        /// m_arena->simuAction = SIM_I2C;
        /// m_arena->data8  = SIM_I2C_WRITE;
        /// m_arena->data16 = s->number;
        /// m_arena->data32 = newDR;
        /// doAction();
    }
    else                       // Send address
    {
        /// TODO: i2c_start_transfer( s->bus, ((uint8_t)newDR) >> 1, newDR & 0x01 );
        s->I2C_SR1 |= ADDR_bit;

        if( newDR & 0x01 ){
            s->I2C_SR2 &= ~TRA_bit;
            s->I2C_DR = i2c_recv(s->bus);
            s->I2C_SR1 |= RxNE_bit;
        }
        else{
            s->I2C_SR2 |= TRA_bit;
            s->I2C_SR1 |= TxE_bit;
            s->I2C_SR1 |= BTF_bit;
            s->I2C_SR1 &= ~RxNE_bit;
        }

        writeReg( (s->iomem.addr & 0x000FFFFF)+I2C_DR_OFFSET, newDR );

        /// if( !m_arena->running ) return;

        /// m_arena->simuAction = SIM_I2C;
        /// m_arena->data8  = SIM_I2C_START_WRITE;
        /// m_arena->data16 = s->number;
        /// m_arena->data32 = newDR;
        /// doAction();
    }
    s->I2C_SR1 &= ~SB_bit;
}

static void stm32_i2c_write(void *arg, hwaddr offset, uint64_t data, unsigned size)
{
    stm32I2c *s = (stm32I2c *)arg;

    DPRINTF("%s %s: register %s, data: 0x%lx, size:%d\n", __func__, s->busdev.parent_obj.id, reg_name, data, size);
    //printf("stm32_i2c_write 0x%lx 0x%lx\n", offset, data );
    switch (offset) {
    case I2C_CR1_OFFSET: stm32_i2c_write_CR1( s, data ); break;
    case I2C_CR2_OFFSET: stm32_i2c_write_CR2( s, data ); break;
    case I2C_DR_OFFSET:  stm32_i2c_write_DR(  s, data ); break;

    default:
        //if( offset < ARRAY_SIZE(s->regs)) s->regs[offset] = data;
        //else                              STM32_BAD_REG(offset, 4);
    }
    stm32_i2c_update_irq(s);
}

static const MemoryRegionOps stm32_i2c_ops = {
    .read = stm32_i2c_read,
    .write = stm32_i2c_write,
    .endianness = DEVICE_NATIVE_ENDIAN
};

static void stm32_i2c_reset(DeviceState *dev)
{
    stm32I2c *s = STM32_I2C(dev);
//  s->regs[R_SR] = R_SR_RESET;
    s->clrseq = 0;
    s->needstop = 0;
}

static void stm32_i2c_init(Object *obj)
{
    stm32I2c *s = STM32_I2C(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &stm32_i2c_ops, s, TYPE_STM32_I2C, 0x3ff);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->evt_irq);
    sysbus_init_irq(sbd, &s->err_irq);
    s->bus = i2c_init_bus(DEVICE(s), "i2c");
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
