/*
 * ESP8266 HSPI (SPI1) master, byte-level.
 *
 * The guest sees the SDK SPI register block at 0x60000100 (same layout as
 * SPI0). A transfer is started by setting CMD.USR. Each byte is then sent
 * to SimulIDE through the shared-arena bridge, which drives the HSPI pads
 * (GPIO12-15) and returns the received byte. The transfer completes
 * synchronously inside the register write, so the guest sees USR cleared
 * and SLAVE.TRANS_DONE set when the write returns.
 *
 * Limits of this version: master only, one byte per bridge transfer, no
 * address/command phases, no DMA, no quad/dual modes. Hardware CS is driven
 * only when the guest sets USER.CS_SETUP or CS_HOLD; otherwise CS is left to
 * firmware (digitalWrite).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/xtensa/esp8266/esp8266_hspi.h"
#include "system/simuliface.h"

/* Register offsets (SDK spi_register.h, REG_SPI_BASE(1)). */
#define HSPI_CMD            0x00
#define HSPI_CTRL           0x08
#define HSPI_CLOCK          0x18
#define HSPI_USER           0x1C
#define HSPI_USER1          0x20
#define HSPI_USER2          0x24
#define HSPI_PIN            0x2C
#define HSPI_SLAVE          0x30
#define HSPI_W0             0x40
#define HSPI_W_COUNT        16

#define HSPI_CMD_USR            BIT(18)
#define HSPI_CTRL_WR_BIT_ORDER  BIT(26)  /* 1 = LSB first */
#define HSPI_USER_CK_OUT_EDGE   BIT(7)   /* CPHA */
#define HSPI_USER_CS_HOLD       BIT(4)
#define HSPI_USER_CS_SETUP      BIT(5)
#define HSPI_USER_MISO          BIT(28)
#define HSPI_USER_MOSI          BIT(27)
#define HSPI_PIN_CS0_DIS        BIT(0)
#define HSPI_PIN_IDLE_EDGE      BIT(29)  /* CPOL */
#define HSPI_SLAVE_TRANS_DONE   BIT(4)
#define HSPI_CLOCK_EQU_SYSCLK   BIT(31)
#define HSPI_CLOCK_PRE_SHIFT    18
#define HSPI_CLOCK_PRE_MASK     0x1fff
#define HSPI_CLOCK_CNTN_SHIFT   12
#define HSPI_CLOCK_CNTN_MASK    0x3f
#define HSPI_USER1_MISO_SHIFT   8
#define HSPI_USER1_MOSI_SHIFT   17
#define HSPI_USER1_BITLEN_MASK  0x1ff

/* APB clock is 80 MHz: one period is 12.5 ns. */
#define HSPI_APB_PERIOD_PS      12500

/* SimulIDE bridge window (absolute arena addresses, see esp8266spi.h). */
#define HSPI_BRIDGE_BASE        0x100
#define HSPI_BRIDGE_CLOCK       (HSPI_BRIDGE_BASE + 0x18)
#define HSPI_BRIDGE_MODE        (HSPI_BRIDGE_BASE + 0x38)
#define HSPI_BRIDGE_CONFIG      (HSPI_BRIDGE_BASE + 0x40)
#define HSPI_BRIDGE_CS          (HSPI_BRIDGE_BASE + 0x44)
#define HSPI_BRIDGE_DATA        (HSPI_BRIDGE_BASE + 0x80)
#define HSPI_BRIDGE_BUSY        (HSPI_BRIDGE_BASE + 0x84)

/* Upper bound for waiting on SimulIDE to finish one byte. */
#define HSPI_BUSY_POLL_MAX      1000000

#define HSPI_REG(off) (s->reg[(off) / 4])

static void hspi_bridge_sync(Esp8266HspiState *s, uint32_t period_ps,
                             uint32_t config)
{
    if (!s->bridge_master) {
        writeReg(HSPI_BRIDGE_MODE, 1);
        s->bridge_master = true;
    }
    if (period_ps != s->bridge_clock) {
        writeReg(HSPI_BRIDGE_CLOCK, period_ps);
        s->bridge_clock = period_ps;
    }
    if (config != s->bridge_config) {
        writeReg(HSPI_BRIDGE_CONFIG, config);
        s->bridge_config = config;
    }
}

/* Full clock period in ps from CLOCK. The bridge takes the full period and
 * halves it itself. */
static uint32_t hspi_clock_period_ps(uint32_t clock)
{
    uint32_t divider;

    if (clock & HSPI_CLOCK_EQU_SYSCLK) {
        divider = 1;
    } else {
        uint32_t pre = (clock >> HSPI_CLOCK_PRE_SHIFT) & HSPI_CLOCK_PRE_MASK;
        uint32_t cntn = (clock >> HSPI_CLOCK_CNTN_SHIFT) & HSPI_CLOCK_CNTN_MASK;
        divider = (pre + 1) * (cntn + 1);
    }
    return divider * HSPI_APB_PERIOD_PS;
}

static uint32_t hspi_bridge_config(Esp8266HspiState *s)
{
    uint32_t config = 0;

    /* Bridge bit0 CPOL, bit1 LSB first, bit2 CPHA. */
    if (HSPI_REG(HSPI_PIN) & HSPI_PIN_IDLE_EDGE) {
        config |= BIT(0);
    }
    if (HSPI_REG(HSPI_CTRL) & HSPI_CTRL_WR_BIT_ORDER) {
        config |= BIT(1);
    }
    if (HSPI_REG(HSPI_USER) & HSPI_USER_CK_OUT_EDGE) {
        config |= BIT(2);
    }
    return config;
}

/* Exchange one byte with SimulIDE and return the received byte. */
static uint8_t hspi_xfer_byte(uint8_t tx)
{
    uint32_t polls = 0;

    writeReg(HSPI_BRIDGE_DATA, tx);
    /* The read is ordered after the write, so busy is set once the byte
     * transaction has started in SimulIDE. */
    while (readReg(HSPI_BRIDGE_BUSY) & 1) {
        if (++polls > HSPI_BUSY_POLL_MAX) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "esp8266 hspi: SimulIDE did not finish the byte\n");
            break;
        }
    }
    return (uint8_t)readReg(HSPI_BRIDGE_DATA);
}

static void hspi_transaction(Esp8266HspiState *s)
{
    uint32_t user = HSPI_REG(HSPI_USER);
    uint32_t user1 = HSPI_REG(HSPI_USER1);
    uint32_t pin = HSPI_REG(HSPI_PIN);
    bool mosi = user & HSPI_USER_MOSI;
    bool miso = user & HSPI_USER_MISO;
    uint32_t mosi_bits = mosi ? ((user1 >> HSPI_USER1_MOSI_SHIFT) &
                                 HSPI_USER1_BITLEN_MASK) + 1 : 0;
    uint32_t miso_bits = miso ? ((user1 >> HSPI_USER1_MISO_SHIFT) &
                                 HSPI_USER1_BITLEN_MASK) + 1 : 0;
    uint32_t bits = MAX(mosi_bits, miso_bits);
    uint32_t bytes = (bits + 7) / 8;
    bool hw_cs = (user & (HSPI_USER_CS_SETUP | HSPI_USER_CS_HOLD)) &&
                 !(pin & HSPI_PIN_CS0_DIS);
    /* W0..W15 as a byte buffer. TX bytes are read from it and RX bytes are
     * written back to it, as the SDK expects. */
    uint8_t *buf = (uint8_t *)&s->reg[HSPI_W0 / 4];

    if (bytes > HSPI_W_COUNT * 4) {
        bytes = HSPI_W_COUNT * 4;
    }

    hspi_bridge_sync(s, hspi_clock_period_ps(HSPI_REG(HSPI_CLOCK)),
                     hspi_bridge_config(s));

    if (hw_cs) {
        writeReg(HSPI_BRIDGE_CS, 0);
    }
    for (uint32_t i = 0; i < bytes; i++) {
        bool send = mosi && i * 8 < mosi_bits;
        bool recv = miso && i * 8 < miso_bits;
        uint8_t rx = hspi_xfer_byte(send ? buf[i] : 0xff);

        if (recv) {
            buf[i] = rx;
        }
    }
    if (hw_cs) {
        writeReg(HSPI_BRIDGE_CS, 1);
    }

    /* Hardware clears USR at the end of a transfer, and the SDK waits on
     * SLAVE.TRANS_DONE, then clears it by writing the register. */
    HSPI_REG(HSPI_CMD) &= ~HSPI_CMD_USR;
    HSPI_REG(HSPI_SLAVE) |= HSPI_SLAVE_TRANS_DONE;
}

static uint64_t esp8266_hspi_read(void *opaque, hwaddr addr, unsigned size)
{
    Esp8266HspiState *s = opaque;

    if (addr % 4 || size != 4 || addr >= ESP8266_HSPI_SIZE) {
        return 0;
    }
    return s->reg[addr / 4];
}

static void esp8266_hspi_write(void *opaque, hwaddr addr, uint64_t val,
                               unsigned size)
{
    Esp8266HspiState *s = opaque;

    if (addr % 4 || size != 4 || addr >= ESP8266_HSPI_SIZE) {
        return;
    }
    if (addr == HSPI_CMD && (val & HSPI_CMD_USR)) {
        /* Store the command without USR, then run the transfer. */
        HSPI_REG(HSPI_CMD) = val & ~HSPI_CMD_USR;
        hspi_transaction(s);
        return;
    }
    s->reg[addr / 4] = val;
}

void esp8266_hspi_reset(Esp8266HspiState *s)
{
    memset(s->reg, 0, sizeof(s->reg));
    /* Force the next transfer to resend mode, clock and config. */
    s->bridge_master = false;
    s->bridge_clock = 0;
    s->bridge_config = ~0u;
}

static const MemoryRegionOps esp8266_hspi_ops = {
    .read = esp8266_hspi_read,
    .write = esp8266_hspi_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void esp8266_hspi_init(Object *obj)
{
    Esp8266HspiState *s = ESP8266_HSPI(obj);

    memory_region_init_io(&s->iomem, obj, &esp8266_hspi_ops, s,
                          "esp8266.hspi", ESP8266_HSPI_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    esp8266_hspi_reset(s);
}

static const TypeInfo esp8266_hspi_info = {
    .name = TYPE_ESP8266_HSPI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp8266HspiState),
    .instance_init = esp8266_hspi_init,
};

static void esp8266_hspi_register_types(void)
{
    type_register_static(&esp8266_hspi_info);
}

type_init(esp8266_hspi_register_types)
