/*
 * ESP32-C3 general-purpose SPI2 controller model (CPU-buffer master mode).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/sysbus.h"
#include "hw/irq.h"
#include "hw/registerfields.h"
#include "hw/xtensa/esp32c3/esp32c3_gp_spi.h"
#include "system/simuliface.h"

#define SPI2_BRIDGE_CLOCK 0x018
#define SPI2_BRIDGE_MODE  0x038
#define SPI2_BRIDGE_CPOL  0x040
#define SPI2_BRIDGE_CS    0x044
#define SPI2_BRIDGE_DATA  0x080
static void esp32c3_gp_spi_update_irq(ESP32C3GpSpiState *s)
{
    qemu_set_irq(s->irq, !!(s->dma_int_raw & s->dma_int_ena));
}

static void esp32c3_gp_spi_store_rx(ESP32C3GpSpiState *s, uint32_t index,
                                    uint8_t value)
{
    if (index >= s->data_rx_bytes) {
        return;
    }
    uint32_t byte_index = index + s->data_offset;
    uint8_t *buf = (uint8_t *)s->data_reg;
    buf[byte_index] = value;
}

static uint8_t esp32c3_gp_spi_reverse_bits(uint8_t value)
{
    value = (value >> 4) | (value << 4);
    value = ((value & 0xcc) >> 2) | ((value & 0x33) << 2);
    return ((value & 0xaa) >> 1) | ((value & 0x55) << 1);
}

static void esp32c3_gp_spi_finish(ESP32C3GpSpiState *s)
{
    s->transaction_active = false;
    s->bridge_initialized = false;
    s->bridge_hold_pending = false;
    s->stream_pos = 0;
    s->stream_len = 0;
    s->cmd &= ~R_ESP32C3_GP_SPI_CMD_USR_MASK;
    s->dma_int_raw |= R_ESP32C3_GP_SPI_DMA_INT_RAW_TRANS_DONE_INT_RAW_MASK;
    esp32c3_gp_spi_update_irq(s);
    if (!(s->misc & R_ESP32C3_GP_SPI_MISC_CS_KEEP_ACTIVE_MASK)) {
        uint32_t active_level = FIELD_EX32(s->misc, ESP32C3_GP_SPI_MISC,
                                           MASTER_CS_POL) & 1;
        writeReg((s->iomem.addr & 0x000fffff) + SPI2_BRIDGE_CS, !active_level);
    }
}

static void esp32c3_gp_spi_complete(ESP32C3GpSpiState *s)
{
    if (FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, CS_HOLD) &&
        !(s->misc & R_ESP32C3_GP_SPI_MISC_CS_KEEP_ACTIVE_MASK) &&
        !s->bridge_hold_pending) {
        uint32_t hold_cycles = FIELD_EX32(s->user1, ESP32C3_GP_SPI_USER1,
                                          CS_HOLD_TIME) + 1;
        s->bridge_hold_pending = true;
        timer_mod_ns(&s->event_timer,
                     getQemu_ns() + s->byte_period_ns * hold_cycles);
        return;
    }
    esp32c3_gp_spi_finish(s);
}

static void esp32c3_gp_spi_event(void *opaque)
{
    ESP32C3GpSpiState *s = ESP32C3_GP_SPI(opaque);
    if (!s->transaction_active) {
        return;
    }
    if (s->bridge_hold_pending) {
        esp32c3_gp_spi_finish(s);
        return;
    }
    if (s->stream_pos != 0) {
        uint8_t rx = readReg((s->iomem.addr & 0x000fffff) + SPI2_BRIDGE_DATA);
        if (s->stream_pos - 1 >= s->data_stream_offset &&
            s->stream_pos - 1 < s->data_stream_offset + s->data_rx_bytes) {
            esp32c3_gp_spi_store_rx(s, s->stream_pos - 1 - s->data_stream_offset,
                                    rx);
        }
    }
    if (s->stream_pos >= s->stream_len) {
        esp32c3_gp_spi_complete(s);
        return;
    }

    if (!s->bridge_initialized) {
        bool data_rx = FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, USR_MISO) ||
                       FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, DOUTDIN);
        bool bridge_lsb = data_rx ?
            FIELD_EX32(s->ctrl, ESP32C3_GP_SPI_CTRL, RD_BIT_ORDER) :
            FIELD_EX32(s->ctrl, ESP32C3_GP_SPI_CTRL, WR_BIT_ORDER);
        writeReg((s->iomem.addr & 0x000fffff) + SPI2_BRIDGE_CLOCK,
                 s->byte_period_ns * 1000);
        writeReg((s->iomem.addr & 0x000fffff) + SPI2_BRIDGE_MODE, 1);
        writeReg((s->iomem.addr & 0x000fffff) + SPI2_BRIDGE_CPOL,
                 (!!(s->misc & R_ESP32C3_GP_SPI_MISC_CK_IDLE_EDGE_MASK)) |
                 (bridge_lsb << 1) |
                 (!!(s->user & R_ESP32C3_GP_SPI_USER_CK_OUT_EDGE_MASK) << 2) |
                 (!!(s->user & R_ESP32C3_GP_SPI_USER_DOUTDIN_MASK) << 3));
        uint32_t active_level = FIELD_EX32(s->misc, ESP32C3_GP_SPI_MISC,
                                           MASTER_CS_POL) & 1;
        writeReg((s->iomem.addr & 0x000fffff) + SPI2_BRIDGE_CS, active_level);
        s->bridge_initialized = true;
        if (FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, CS_SETUP)) {
            uint32_t setup_cycles = FIELD_EX32(s->user1, ESP32C3_GP_SPI_USER1,
                                               CS_SETUP_TIME) + 1;
            timer_mod_ns(&s->event_timer,
                         getQemu_ns() + s->byte_period_ns * setup_cycles);
            return;
        }
    }

    writeReg((s->iomem.addr & 0x000fffff) + SPI2_BRIDGE_DATA,
             s->tx_stream[s->stream_pos]);
    s->stream_pos++;
    timer_mod_ns(&s->event_timer,
                 getQemu_ns() + MAX(s->byte_period_ns * 8, 1));
}

static bool esp32c3_gp_spi_start(ESP32C3GpSpiState *s)
{
    uint32_t command_bits = FIELD_EX32(s->user2, ESP32C3_GP_SPI_USER2,
                                       USR_COMMAND_BITLEN) + 1;
    uint32_t address_bits = FIELD_EX32(s->user1, ESP32C3_GP_SPI_USER1,
                                       USR_ADDR_BITLEN) + 1;
    uint32_t data_bits = FIELD_EX32(s->ms_dlen, ESP32C3_GP_SPI_MS_DLEN,
                                    MS_DATA_BITLEN) + 1;
    uint32_t data_bytes = (data_bits + 7) / 8;
    uint32_t command_bytes = (command_bits + 7) / 8;
    uint32_t address_bytes = (address_bits + 7) / 8;
    uint32_t dummy_cycles = FIELD_EX32(s->user1, ESP32C3_GP_SPI_USER1,
                                       USR_DUMMY_CYCLELEN) + 1;
    uint32_t dummy_bytes = (dummy_cycles + 7) / 8;
    uint32_t max_bytes = ESP32C3_GP_SPI_BUF_BYTES;
    uint32_t pos = 0;
    uint32_t write_prefix_len;
    uint8_t *data = (uint8_t *)s->data_reg;

    if (s->transaction_active) {
        return false;
    }
    if (FIELD_EX32(s->dma_conf, ESP32C3_GP_SPI_DMA_CONF, DMA_TX_ENA) ||
        FIELD_EX32(s->dma_conf, ESP32C3_GP_SPI_DMA_CONF, DMA_RX_ENA)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ESP32-C3 SPI2 DMA transfers are not emulated\n");
        return false;
    }
    bool data_tx = FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, USR_MOSI) ||
                   FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, DOUTDIN);
    bool data_rx = FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, USR_MISO) ||
                   FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, DOUTDIN);
    if (((data_tx || data_rx) && data_bytes > max_bytes) ||
        (FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, USR_MOSI_HIGHPART) &&
         data_tx && data_bytes > 32) ||
        (FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, USR_MISO_HIGHPART) &&
         data_rx && data_bytes > 32) ||
        command_bytes > 2 || address_bytes > 4 ||
        dummy_bytes > 32) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ESP32-C3 SPI2 transfer phase length exceeds CPU buffer limits\n");
        return false;
    }

    s->stream_len = 0;
    s->stream_pos = 0;
    s->data_offset = FIELD_EX32(s->user, ESP32C3_GP_SPI_USER,
                                USR_MOSI_HIGHPART) ? 32 : 0;
    uint32_t rx_offset = FIELD_EX32(s->user, ESP32C3_GP_SPI_USER,
                                    USR_MISO_HIGHPART) ? 32 : 0;
    s->data_rx_bytes = 0;

    if (FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, USR_COMMAND)) {
        uint32_t command = FIELD_EX32(s->user2, ESP32C3_GP_SPI_USER2,
                                      USR_COMMAND_VALUE);
        for (uint32_t i = 0; i < command_bytes; i++) {
            uint32_t shift = (command_bytes - i - 1) * 8;
            s->tx_stream[pos++] = (command >> shift) & 0xff;
        }
    }
    if (FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, USR_ADDR)) {
        for (uint32_t i = 0; i < address_bytes; i++) {
            uint32_t shift = (address_bytes - i - 1) * 8;
            s->tx_stream[pos++] = (s->addr >> shift) & 0xff;
        }
    }
    write_prefix_len = pos;
    if (FIELD_EX32(s->user, ESP32C3_GP_SPI_USER, USR_DUMMY)) {
        memset(&s->tx_stream[pos], 0, dummy_bytes);
        pos += dummy_bytes;
    }

    if (data_tx || data_rx) {
        s->data_stream_offset = pos;
        if (data_tx) {
            memcpy(&s->tx_stream[pos], data + s->data_offset, data_bytes);
        } else {
            memset(&s->tx_stream[pos], 0, data_bytes);
        }
        pos += data_bytes;
    }
    if (data_rx) {
        s->data_rx_bytes = data_bytes;
        s->data_offset = rx_offset;
    }

    bool write_lsb = FIELD_EX32(s->ctrl, ESP32C3_GP_SPI_CTRL, WR_BIT_ORDER);
    bool read_lsb = FIELD_EX32(s->ctrl, ESP32C3_GP_SPI_CTRL, RD_BIT_ORDER);
    bool bridge_lsb = data_rx ? read_lsb : write_lsb;
    if (write_lsb != bridge_lsb) {
        for (uint32_t i = 0; i < write_prefix_len; i++) {
            s->tx_stream[i] = esp32c3_gp_spi_reverse_bits(s->tx_stream[i]);
        }
        if (data_tx) {
            for (uint32_t i = 0; i < data_bytes; i++) {
                s->tx_stream[s->data_stream_offset + i] =
                    esp32c3_gp_spi_reverse_bits(s->tx_stream[s->data_stream_offset + i]);
            }
        }
    }

    s->stream_len = pos;
    s->transaction_active = true;
    s->bridge_initialized = false;
    s->bridge_hold_pending = false;
    s->cmd |= R_ESP32C3_GP_SPI_CMD_USR_MASK;
    s->dma_int_raw &= ~R_ESP32C3_GP_SPI_DMA_INT_RAW_TRANS_DONE_INT_RAW_MASK;
    esp32c3_gp_spi_update_irq(s);
    uint32_t pre = 1;
    uint32_t div = 1;
    if (!FIELD_EX32(s->clock, ESP32C3_GP_SPI_CLOCK, CLK_EQU_SYSCLK)) {
        pre = FIELD_EX32(s->clock, ESP32C3_GP_SPI_CLOCK, CLKDIV_PRE) + 1;
        div = FIELD_EX32(s->clock, ESP32C3_GP_SPI_CLOCK, CLKCNT_N) + 1;
    }
    s->byte_period_ns = DIV_ROUND_UP((uint64_t)pre * div * 1000000000ULL,
                                     simuGetApbFreq());
    if (s->stream_len == 0) {
        esp32c3_gp_spi_complete(s);
    } else {
        esp32c3_gp_spi_event(s);
    }
    return true;
}

static uint64_t esp32c3_gp_spi_read(void *opaque, hwaddr addr,
                                   unsigned int size)
{
    ESP32C3GpSpiState *s = ESP32C3_GP_SPI(opaque);
    switch (addr) {
    case A_ESP32C3_GP_SPI_CMD: return s->cmd;
    case A_ESP32C3_GP_SPI_ADDR: return s->addr;
    case A_ESP32C3_GP_SPI_CTRL: return s->ctrl;
    case A_ESP32C3_GP_SPI_CLOCK: return s->clock;
    case A_ESP32C3_GP_SPI_USER: return s->user;
    case A_ESP32C3_GP_SPI_USER1: return s->user1;
    case A_ESP32C3_GP_SPI_USER2: return s->user2;
    case A_ESP32C3_GP_SPI_MS_DLEN: return s->ms_dlen;
    case A_ESP32C3_GP_SPI_MISC: return s->misc;
    case A_ESP32C3_GP_SPI_DIN_MODE: return s->din_mode;
    case A_ESP32C3_GP_SPI_DIN_NUM: return s->din_num;
    case A_ESP32C3_GP_SPI_DOUT_MODE: return s->dout_mode;
    case A_ESP32C3_GP_SPI_DMA_CONF: return s->dma_conf;
    case A_ESP32C3_GP_SPI_DMA_INT_ENA: return s->dma_int_ena;
    case A_ESP32C3_GP_SPI_DMA_INT_RAW: return s->dma_int_raw;
    case A_ESP32C3_GP_SPI_DMA_INT_ST: return s->dma_int_raw & s->dma_int_ena;
    case A_ESP32C3_GP_SPI_W0 ... A_ESP32C3_GP_SPI_W15:
        return s->data_reg[(addr - A_ESP32C3_GP_SPI_W0) / sizeof(uint32_t)];
    case A_ESP32C3_GP_SPI_SLAVE: return s->slave;
    case A_ESP32C3_GP_SPI_SLAVE1: return s->slave1;
    case A_ESP32C3_GP_SPI_CLK_GATE: return s->clk_gate;
    case A_ESP32C3_GP_SPI_DATE: return 0x20261018;
    default: return 0;
    }
}

static void esp32c3_gp_spi_write(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned int size)
{
    ESP32C3GpSpiState *s = ESP32C3_GP_SPI(opaque);
    uint32_t val = value;
    switch (addr) {
    case A_ESP32C3_GP_SPI_CMD:
        s->cmd = val & ~R_ESP32C3_GP_SPI_CMD_USR_MASK;
        if (val & R_ESP32C3_GP_SPI_CMD_UPDATE_MASK) {
            s->cmd &= ~R_ESP32C3_GP_SPI_CMD_UPDATE_MASK;
        }
        if (val & R_ESP32C3_GP_SPI_CMD_USR_MASK) {
            if (!esp32c3_gp_spi_start(s)) {
                s->cmd &= ~R_ESP32C3_GP_SPI_CMD_USR_MASK;
            }
        }
        break;
    case A_ESP32C3_GP_SPI_ADDR: s->addr = val; break;
    case A_ESP32C3_GP_SPI_CTRL: s->ctrl = val; break;
    case A_ESP32C3_GP_SPI_CLOCK: s->clock = val; break;
    case A_ESP32C3_GP_SPI_USER: s->user = val; break;
    case A_ESP32C3_GP_SPI_USER1: s->user1 = val; break;
    case A_ESP32C3_GP_SPI_USER2: s->user2 = val; break;
    case A_ESP32C3_GP_SPI_MS_DLEN: s->ms_dlen = val; break;
    case A_ESP32C3_GP_SPI_MISC: s->misc = val; break;
    case A_ESP32C3_GP_SPI_DIN_MODE: s->din_mode = val; break;
    case A_ESP32C3_GP_SPI_DIN_NUM: s->din_num = val; break;
    case A_ESP32C3_GP_SPI_DOUT_MODE: s->dout_mode = val; break;
    case A_ESP32C3_GP_SPI_DMA_CONF: s->dma_conf = val; break;
    case A_ESP32C3_GP_SPI_DMA_INT_ENA:
        s->dma_int_ena = val;
        esp32c3_gp_spi_update_irq(s);
        break;
    case A_ESP32C3_GP_SPI_DMA_INT_CLR:
        s->dma_int_raw &= ~val;
        esp32c3_gp_spi_update_irq(s);
        break;
    case A_ESP32C3_GP_SPI_DMA_INT_RAW:
        s->dma_int_raw &= ~val;
        esp32c3_gp_spi_update_irq(s);
        break;
    case A_ESP32C3_GP_SPI_W0 ... A_ESP32C3_GP_SPI_W15:
        s->data_reg[(addr - A_ESP32C3_GP_SPI_W0) / sizeof(uint32_t)] = val;
        break;
    case A_ESP32C3_GP_SPI_SLAVE: s->slave = val; break;
    case A_ESP32C3_GP_SPI_SLAVE1: s->slave1 = val; break;
    case A_ESP32C3_GP_SPI_CLK_GATE: s->clk_gate = val; break;
    default: break;
    }
}

static const MemoryRegionOps esp32c3_gp_spi_ops = {
    .read = esp32c3_gp_spi_read,
    .write = esp32c3_gp_spi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32c3_gp_spi_reset(DeviceState *dev)
{
    ESP32C3GpSpiState *s = ESP32C3_GP_SPI(dev);
    timer_del(&s->event_timer);
    s->cmd = 0;
    s->addr = 0;
    s->ctrl = 0x003c0000;
    s->clock = 0x80003043;
    s->user = 0x800000c0;
    s->user1 = 0xb8410007;
    s->user2 = 0x78000000;
    s->ms_dlen = 0;
    s->misc = 0;
    s->din_mode = 0;
    s->din_num = 0;
    s->dout_mode = 0;
    s->dma_conf = 0;
    s->dma_int_ena = 0;
    s->dma_int_raw = 0;
    memset(s->data_reg, 0, sizeof(s->data_reg));
    s->slave = 0;
    s->slave1 = 0;
    s->clk_gate = 0;
    s->stream_len = 0;
    s->stream_pos = 0;
    s->data_offset = 0;
    s->data_rx_bytes = 0;
    s->data_stream_offset = 0;
    s->transaction_active = false;
    s->bridge_initialized = false;
    s->bridge_hold_pending = false;
    qemu_set_irq(s->irq, 0);
}

static void esp32c3_gp_spi_init(Object *obj)
{
    ESP32C3GpSpiState *s = ESP32C3_GP_SPI(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);
    memory_region_init_io(&s->iomem, obj, &esp32c3_gp_spi_ops, s,
                          TYPE_ESP32C3_GP_SPI, ESP32C3_GP_SPI_IO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    timer_init_ns(&s->event_timer, QEMU_CLOCK_VIRTUAL,
                  esp32c3_gp_spi_event, s);
    esp32c3_gp_spi_reset(DEVICE(s));
}

static void esp32c3_gp_spi_class_init(ObjectClass *klass, void *data)
{
    DEVICE_CLASS(klass)->legacy_reset = esp32c3_gp_spi_reset;
}

static const TypeInfo esp32c3_gp_spi_info = {
    .name = TYPE_ESP32C3_GP_SPI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ESP32C3GpSpiState),
    .instance_init = esp32c3_gp_spi_init,
    .class_init = esp32c3_gp_spi_class_init,
};

static void esp32c3_gp_spi_register_types(void)
{
    type_register_static(&esp32c3_gp_spi_info);
}

type_init(esp32c3_gp_spi_register_types)
