/*
 * ESP8266 SPI flash controller: register interface plus an AHB cache
 * window that mirrors the flash image (the ROM enables it once it has
 * configured the SPI clock, CTRL.ENABLE_AHB).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/xtensa/esp8266/esp8266_spi.h"

static uint64_t esp8266_spi_read(void *opaque, hwaddr addr, unsigned size)
{
    Esp8266SpiState *s = opaque;

    if (addr / 4 >= ESP8266_SPI_MAX || addr % 4 || size != 4) {
        return 0;
    }
    return s->reg[addr / 4];
}

static uint32_t esp8266_spi_user_bitlen(uint32_t user1, unsigned shift,
                                        uint32_t mask)
{
    return ((user1 >> shift) & mask) + 1;
}

static bool esp8266_spi_write_enabled(Esp8266SpiState *s)
{
    return s->reg[ESP8266_SPI_FLASH_STATUS] & BIT(ESP8266_SPI_STATUS_WRENABLE_SHIFT);
}

static void esp8266_spi_clear_write_enable(Esp8266SpiState *s)
{
    s->reg[ESP8266_SPI_FLASH_STATUS] &= ~BIT(ESP8266_SPI_STATUS_WRENABLE_SHIFT);
}

static void esp8266_spi_read_status(Esp8266SpiState *s, unsigned status_reg)
{
    uint8_t *data = (uint8_t *)&s->reg[ESP8266_SPI_FLASH_C0];
    uint32_t rx_bits = esp8266_spi_user_bitlen( s->reg[ESP8266_SPI_FLASH_USER1], ESP8266_SPI_USER1_MISO_BITLEN_SHIFT, 0x1ff);
    uint32_t rx_bytes = MIN((rx_bits + 7) / 8, ESP8266_SPI_FLASH_DATA_SIZE);
    uint8_t status = status_reg == 0 ? (uint8_t)s->reg[ESP8266_SPI_FLASH_STATUS] : 0;

    memset(data, 0xff, rx_bytes);
    if (rx_bytes) {
        data[0] = status;
    }
    if (rx_bytes > 1) {
        data[1] = 0x40; /* GD25Q32C: 4MB flash size code */
    }
    if (rx_bytes > 2) {
        data[2] = 0x16; /* GD25Q32C JEDEC ID */
    }
}

static void esp8266_spi_erase_sector(Esp8266SpiState *s, uint32_t offset)
{
    if (!esp8266_spi_write_enabled(s) || !s->flash_image) {
        return;
    }

    uint32_t sector = offset & ~(ESP8266_SPI_FLASH_SECTOR_SIZE - 1);
    if (sector <= ESP8266_MAX_FLASH_SZ - ESP8266_SPI_FLASH_SECTOR_SIZE) {
        memset(s->flash_image + sector, 0xff, ESP8266_SPI_FLASH_SECTOR_SIZE);
        esp8266_spi_clear_write_enable(s);
    }
}

static void esp8266_spi_program_page(Esp8266SpiState *s, uint32_t offset, uint32_t length)
{
    if (!esp8266_spi_write_enabled(s) || !s->flash_image ||
        offset >= ESP8266_MAX_FLASH_SZ) {
        return;
    }

    uint8_t *data = (uint8_t *)&s->reg[ESP8266_SPI_FLASH_C0];
    uint32_t page_remaining = ESP8266_SPI_FLASH_PAGE_SIZE -
        (offset & (ESP8266_SPI_FLASH_PAGE_SIZE - 1));
    uint32_t flash_remaining = ESP8266_MAX_FLASH_SZ - offset;
    length = MIN(length, ESP8266_SPI_FLASH_DATA_SIZE);
    length = MIN(length, MIN(page_remaining, flash_remaining));

    for (uint32_t i = 0; i < length; i++) {
        s->flash_image[offset + i] &= data[i];
    }
    if (length) {
        esp8266_spi_clear_write_enable(s);
    }
}

static void esp8266_spi_user_cmd(Esp8266SpiState *s)
{
    uint32_t user = s->reg[ESP8266_SPI_FLASH_USER];
    uint32_t user1 = s->reg[ESP8266_SPI_FLASH_USER1];
    uint32_t user2 = s->reg[ESP8266_SPI_FLASH_USER2];
    uint32_t command_bits = ((user2 >> ESP8266_SPI_USER2_COMMAND_BITLEN_SHIFT) & 0xf) + 1;
    uint32_t opcode;
    uint32_t offset = s->reg[ESP8266_SPI_FLASH_ADDR] & 0xffffff;

    if (!(user & BIT(ESP8266_SPI_USER_COMMAND_SHIFT)) || command_bits != 8) {
        return;
    }
    opcode = user2 & 0xff;

    switch (opcode) {
    case 0x06: /* Write enable */
        s->reg[ESP8266_SPI_FLASH_STATUS] |= BIT(ESP8266_SPI_STATUS_WRENABLE_SHIFT);
        return;
    case 0x04: /* Write disable */
        s->reg[ESP8266_SPI_FLASH_STATUS] &= ~BIT(ESP8266_SPI_STATUS_WRENABLE_SHIFT);
        return;
    case 0x05: /* Read status */
    case 0x35: /* Read status register 2 */
    case 0x15: /* Read status register 3 */
        if (user & BIT(ESP8266_SPI_USER_MISO_SHIFT)) {
            esp8266_spi_read_status(s, opcode == 0x05 ? 0 : opcode);
        }
        return;
    case 0x01: /* Write status register 1 */
    case 0x31: /* Write status register 2 */
    case 0x11: /* Write status register 3 */
        if (esp8266_spi_write_enabled(s) &&
            (user & BIT(ESP8266_SPI_USER_MOSI_SHIFT))) {
            esp8266_spi_clear_write_enable(s);
        }
        return;
    case 0x20: /* 4 KiB sector erase */
        if (user & BIT(ESP8266_SPI_USER_ADDR_SHIFT)) {
            esp8266_spi_erase_sector(s, offset);
        }
        return;
    case 0x02: /* Page program */
        if ((user & BIT(ESP8266_SPI_USER_ADDR_SHIFT)) &&
            (user & BIT(ESP8266_SPI_USER_MOSI_SHIFT)) && s->flash_image) {
            uint32_t tx_bits = esp8266_spi_user_bitlen(
                user1, ESP8266_SPI_USER1_MOSI_BITLEN_SHIFT, 0x1ff);
            esp8266_spi_program_page(s, offset, (tx_bits + 7) / 8);
        }
        return;
    default:
        return;
    }
}

/* Set to 1 to trace SPI flash commands ("esp8266: SPI cmd=...") to the log. */
#define ESP8266_SPI_LOG_ENABLE 0

static void esp8266_spi_log_cmd(Esp8266SpiState *s, uint64_t val, uint32_t status_before)
{
#if ESP8266_SPI_LOG_ENABLE
    const uint32_t logged_cmds =
        BIT(ESP8266_SPI_CMD_SE_SHIFT) |
        BIT(ESP8266_SPI_CMD_PP_SHIFT) |
        BIT(ESP8266_SPI_CMD_WRSR_SHIFT) |
        BIT(ESP8266_SPI_CMD_RDSR_SHIFT) |
        BIT(ESP8266_SPI_CMD_RDID_SHIFT) |
        BIT(ESP8266_SPI_CMD_USR_SHIFT) |
        BIT(ESP8266_SPI_CMD_WRDI_SHIFT) |
        BIT(ESP8266_SPI_CMD_WREN_SHIFT) |
        BIT(ESP8266_SPI_CMD_READ_SHIFT);
    uint32_t addr = s->reg[ESP8266_SPI_FLASH_ADDR];

    if (!((uint32_t)val & logged_cmds)) {
        return;
    }

    qemu_log_mask(LOG_ESP_MMIO, "esp8266: SPI cmd=%08" PRIx64 " addr=%08x offset=%06x len=%u "
             "user=%08x user1=%08x user2=%08x status=%08x->%08x "
             "C0-CF=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,"
             "%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
             val, addr, addr & 0xffffff, (addr >> 24) & 0xff,
             s->reg[ESP8266_SPI_FLASH_USER],
             s->reg[ESP8266_SPI_FLASH_USER1],
             s->reg[ESP8266_SPI_FLASH_USER2], status_before,
             s->reg[ESP8266_SPI_FLASH_STATUS],
             s->reg[ESP8266_SPI_FLASH_C0], s->reg[ESP8266_SPI_FLASH_C1],
             s->reg[ESP8266_SPI_FLASH_C2], s->reg[ESP8266_SPI_FLASH_C3],
             s->reg[ESP8266_SPI_FLASH_C4], s->reg[ESP8266_SPI_FLASH_C5],
             s->reg[ESP8266_SPI_FLASH_C6], s->reg[ESP8266_SPI_FLASH_C7],
             s->reg[ESP8266_SPI_FLASH_C8], s->reg[ESP8266_SPI_FLASH_C9],
             s->reg[ESP8266_SPI_FLASH_CA], s->reg[ESP8266_SPI_FLASH_CB],
             s->reg[ESP8266_SPI_FLASH_CC], s->reg[ESP8266_SPI_FLASH_CD],
             s->reg[ESP8266_SPI_FLASH_CE], s->reg[ESP8266_SPI_FLASH_CF]);
#else
    (void)s;
    (void)val;
    (void)status_before;
#endif
}

static void esp8266_spi_cmd(Esp8266SpiState *s, uint64_t val)
{
    uint32_t offset = s->reg[ESP8266_SPI_FLASH_ADDR] & 0xffffff;
    uint32_t status_before = s->reg[ESP8266_SPI_FLASH_STATUS];

    if (val & BIT(ESP8266_SPI_CMD_READ_SHIFT)) {
        /* The ROM issues READ without setting USER.FLASH_MODE during flash
         * boot (USER=0x4), so the copy is not gated on that bit. It is only
         * active when a flash image is loaded. */
        if (s->flash_image) {
            uint32_t offset = s->reg[ESP8266_SPI_FLASH_ADDR] & 0xffffff;
            uint32_t length = (s->reg[ESP8266_SPI_FLASH_ADDR] >> 24) & 0xff;
            uint32_t copy_length = MIN((length + 3) & ~3u, ESP8266_SPI_FLASH_DATA_SIZE);

            if (offset < ESP8266_MAX_FLASH_SZ) {
                copy_length = MIN(copy_length, ESP8266_MAX_FLASH_SZ - offset);
                memcpy(s->reg + ESP8266_SPI_FLASH_C0, s->flash_image + offset, copy_length);
            }
        }
    }
    if (val & BIT(ESP8266_SPI_CMD_WRDI_SHIFT)) {
        s->reg[ESP8266_SPI_FLASH_STATUS] &= ~BIT(ESP8266_SPI_STATUS_WRENABLE_SHIFT);
    }
    if (val & BIT(ESP8266_SPI_CMD_WREN_SHIFT)) {
        s->reg[ESP8266_SPI_FLASH_STATUS] |= BIT(ESP8266_SPI_STATUS_WRENABLE_SHIFT);
    }
    if (val & BIT(ESP8266_SPI_CMD_RDID_SHIFT)) {
        /* JEDEC ID for the GD25Q32C flash used by the Arduino SDK image. */
        uint8_t *data = (uint8_t *)&s->reg[ESP8266_SPI_FLASH_C0];
        data[0] = 0xc8;
        data[1] = 0x40;
        data[2] = 0x16;
    }
    /* Built-in RDSR reads STATUS through its MMIO register. Do not overwrite
     * C0-CF, which ROM SPIWrite may have already populated with page data. */
    if (val & BIT(ESP8266_SPI_CMD_WRSR_SHIFT)) {
        if (esp8266_spi_write_enabled(s)) {
            esp8266_spi_clear_write_enable(s);
        }
    }
    if (val & BIT(ESP8266_SPI_CMD_SE_SHIFT)) {
        esp8266_spi_erase_sector(s, offset);
    }
    if (val & BIT(ESP8266_SPI_CMD_PP_SHIFT)) {
        uint32_t length = (s->reg[ESP8266_SPI_FLASH_ADDR] >> 24) & 0xff;
        esp8266_spi_program_page(s, offset, length);
    }
    if (val & BIT(ESP8266_SPI_CMD_USR_SHIFT)) {
        esp8266_spi_user_cmd(s);
    }
    esp8266_spi_log_cmd(s, val, status_before);
}

static void esp8266_spi_write_ctrl(Esp8266SpiState *s, uint64_t val)
{
    s->reg[ESP8266_SPI_FLASH_CTRL] = val;
    memory_region_set_enabled(&s->cache, val & ESP8266_SPI_FLASH_CTRL_ENABLE_AHB);
}

static void esp8266_spi_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    Esp8266SpiState *s = opaque;

    if (addr / 4 >= ESP8266_SPI_MAX || addr % 4 || size != 4) {
        return;
    }
    unsigned reg = addr / 4;
    switch (reg) {
    case ESP8266_SPI_FLASH_CMD:
        esp8266_spi_cmd(s, val);
        break;
    case ESP8266_SPI_FLASH_CTRL:
        esp8266_spi_write_ctrl(s, val);
        break;
    case ESP8266_SPI_FLASH_STATUS:
        /* Read-only register. */
        break;
    default:
        s->reg[reg] = val;
        break;
    }
}

void esp8266_spi_reset(Esp8266SpiState *s)
{

    memset(s->reg, 0, sizeof(s->reg));
    memory_region_set_enabled(&s->cache, false);
}

static const MemoryRegionOps esp8266_spi_ops = {
    .read = esp8266_spi_read,
    .write = esp8266_spi_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void esp8266_spi_init(Object *obj)
{
    Esp8266SpiState *s = ESP8266_SPI(obj);

    s->flash_image = g_malloc(ESP8266_MAX_FLASH_SZ);
    memset(s->flash_image, 0xff, ESP8266_MAX_FLASH_SZ);
    memory_region_init_io(&s->iomem, obj, &esp8266_spi_ops, s,
                          "esp8266.spi0", ESP8266_SPI0_SIZE);
    /* IROM is backed with direct, read-only RAM so instruction fetches
     * do not invoke an MMIO callback. Disabled until CTRL.ENABLE_AHB. */
    memory_region_init_ram_ptr(&s->cache, obj, "esp8266.flash",
                               ESP8266_MAX_FLASH_SZ, s->flash_image);
    memory_region_set_readonly(&s->cache, true);
    memory_region_set_enabled(&s->cache, false);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->cache);
}

static const TypeInfo esp8266_spi_info = {
    .name = TYPE_ESP8266_SPI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp8266SpiState),
    .instance_init = esp8266_spi_init,
};

static void esp8266_spi_register_types(void)
{
    type_register_static(&esp8266_spi_info);
}

type_init(esp8266_spi_register_types)
