/*
 * ESP32-C3 SoC and machine
 *
 * Copyright (c) 2019-2022 Espressif Systems (Shanghai) Co. Ltd.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "hw/qdev-properties.h"
#include "qemu/units.h"
#include "qemu/datadir.h"
#include "qapi/error.h"
#include "hw/hw.h"
#include "hw/boards.h"
#include "hw/loader.h"
#include "hw/riscv/riscv_hart.h"
#include "target/riscv/esp_cpu.h"
#include "hw/riscv/boot.h"
#include "hw/riscv/numa.h"
#include "sysemu/device_tree.h"
#include "sysemu/sysemu.h"
#include "sysemu/kvm.h"
#include "sysemu/runstate.h"
#include "sysemu/reset.h"
#include "net/net.h"
#include "elf.h"
#include "hw/xtensa/esp32c3/esp32c3_reg.h"
#include "hw/xtensa/esp32c3/esp32c3_rtc_cntl.h"
#include "hw/xtensa/esp32c3/esp32c3_cache.h"
#include "hw/xtensa/esp32c3/esp32c3_uart.h"
#include "hw/xtensa/esp32c3/esp32c3_gpio.h"
#include "hw/xtensa/esp32c3/esp32c3_efuse.h"
#include "hw/xtensa/esp32c3/esp32c3_clk.h"
#include "hw/riscv/esp32c3_intmatrix.h"
#include "hw/riscv/riscv_simulide_irq.h"
#include "hw/xtensa/esp_common/esp_rgb.h"
#include "hw/irq.h"
#include "system/simuliface.h"
#include "hw/xtensa/esp32c3/esp32c3_sha.h"
#include "hw/xtensa/esp32c3/esp32c3_timg.h"
#include "hw/xtensa/esp32c3/esp32c3_systimer.h"
#include "hw/xtensa/esp32c3/esp32c3_spi.h"
#include "hw/xtensa/esp32c3/esp32c3_gp_spi.h"
#include "hw/xtensa/esp32c3/esp32c3_aes.h"
#include "hw/xtensa/esp32c3/esp32c3_rsa.h"
#include "hw/xtensa/esp32c3/esp32c3_hmac.h"
#include "hw/xtensa/esp32c3/esp32c3_ds.h"
#include "hw/xtensa/esp32c3/esp32c3_xts_aes.h"
#include "hw/xtensa/esp32c3/esp32c3_jtag.h"
#include "hw/xtensa/esp32c3/esp32c3_gdma.h"
#include "hw/xtensa/esp32c3/esp32c3_i2c.h"
#include "hw/xtensa/esp32c3/esp32c3_ana.h"
#include "hw/xtensa/esp32c3/esp32c3_wifi.h"

#define ESP32C3_IO_WARNING          0
#define ESP32C3_WIFI_DIAGNOSTICS    0

#define ESP32C3_RESET_ADDRESS       0x40000000
#define ESP32C3_RESET_GPIO_NAME     "esp32c3.machine.reset_gpio"
#define MB (1024*1024)


/* Define a new "class" which derivates from "MachineState" */
struct Esp32C3MachineState {
    MachineState parent;

    /* Attributes specific to our class */
    EspRISCVCPU soc;
    BusState periph_bus;
    MemoryRegion iomem;

    qemu_irq cpu_reset;

    DeviceState *eth; /* Ethernet controller */
    Esp32C3AnaState ana;
    Esp32C3WifiState wifi;
    DeviceState *wifi_dev;
    qemu_irq mac_irq[2];
    bool eth_mac_irq_level;
    bool wifi_mac_irq_level;
    uint32_t fe_registers[0x1000 / sizeof(uint32_t)];
    uint32_t fe2_registers[0x1000 / sizeof(uint32_t)];
    uint32_t bb_registers[0x1000 / sizeof(uint32_t)];
    ESP32C3IntMatrixState intmatrix;
    ESP32C3UARTState uart[ESP32C3_UART_COUNT];
    ESP32C3GPIOState gpio;
    ESP32C3CacheState cache;
    ESP32C3EfuseState efuse;
    ESP32C3ClockState clock;
    ESP32C3GdmaState gdma;
    ESP32C3AesState aes;
    ESP32C3ShaState sha;
    ESP32C3RsaState rsa;
    ESP32C3HmacState hmac;
    ESP32C3DsState ds;
    ESP32C3XtsAesState xts_aes;
    ESP32C3TimgState timg[2];
    ESP32C3SysTimerState systimer;
    ESP32C3SpiState spi1;
    ESP32C3GpSpiState spi2;
    ESP32C3I2CState i2c;
    ESP32C3RtcCntlState rtccntl;
    ESP32C3UsbJtagState jtag;
    ESPRgbState rgb;
};

/* Fake register used by ESP-IDF application to determine whether the code is running on real hardware or on QEMU */
#define A_SYSCON_ORIGIN_REG     0x3F8
/* Temporary macro for generating a random value from register SYSCON_RND_DATA_REG */
#define A_SYSCON_RND_DATA_REG   0x0B0
#define ESP32C3_FE_IQ_EST_CTRL   0x144
#define ESP32C3_FE_IQ_EST_STATUS 0x174
#define ESP32C3_FE_IQ_EST_START  BIT(0)
#define ESP32C3_FE_IQ_EST_DONE   BIT(16)

/* LEDC is bridged through the generic ESP32-C3 I/O window. */
#define ESP32C3_LEDC_OFFSET      (DR_REG_LEDC_BASE - ESP32C3_IO_START_ADDR)
#define ESP32C3_LEDC_SIZE        0x100

/* APB_SARADC (SAR ADC1 one-time sampling) is bridged to SimulIDE.
 * SimulIDE owns the register contents: it samples the pin on ONETIME_START
 * and returns DONE/DATA. The whole 4 KB block is forwarded. */
#define ESP32C3_SARADC_OFFSET    (DR_REG_APB_SARADC_BASE - ESP32C3_IO_START_ADDR)
#define ESP32C3_SARADC_SIZE      0x1000

/* Temporary macro to mark the CPU as in non-debugging mode */
#define A_ASSIST_DEBUG_CORE_0_DEBUG_MODE_REG    0x098

/* Create a macro which defines the name of our new machine class */
#define TYPE_ESP32C3_MACHINE MACHINE_TYPE_NAME("esp32c3")

/* This will create a macro ESP32_MACHINE, which can be used to check and cast a generic MachineClass
 * to the specific class we defined above: Esp32C3MachineState. */
OBJECT_DECLARE_SIMPLE_TYPE(Esp32C3MachineState, ESP32C3_MACHINE)

static Esp32C3MachineState *esp32c3_active_machine;

bool riscv_simulide_irq_dispatch(uint64_t irq_number, uint64_t irq_level)
{
    Esp32C3MachineState *ms = esp32c3_active_machine;

    if (!ms) {
        return false;
    }

    if ((irq_level & ESP32C3_UART_SIM_RX_EVENT) &&
        irq_number >= ETS_UART0_INTR_SOURCE &&
        irq_number <= ETS_UART1_INTR_SOURCE) {
        esp32c3_uart_receive(&ms->uart[irq_number - ETS_UART0_INTR_SOURCE],
                             (irq_level >> 8) & 0xff);
        return true;
    }

    if (irq_number < ESP32C3_INT_MATRIX_INPUTS) {
        qemu_set_irq(qdev_get_gpio_in(DEVICE(&ms->intmatrix), irq_number),
                     irq_level != 0);
        return true;
    }
    return false;
}

/* Memory entries for ESP32-C3 */
enum MemoryRegions {
    ESP32C3_MEMREGION_IROM,
    ESP32C3_MEMREGION_DROM,
    ESP32C3_MEMREGION_DRAM,
    ESP32C3_MEMREGION_IRAM,
    ESP32C3_MEMREGION_RTCFAST,
    ESP32C3_MEMREGION_DCACHE,
    ESP32C3_MEMREGION_ICACHE,
    ESP32C3_MEMREGION_FRAMEBUF,
};

#define ESP32C3_INTERNAL_SRAM0_SIZE (16*1024)

static const struct MemmapEntry {
    hwaddr base;
    hwaddr size;
} esp32c3_memmap[] = {
    [ESP32C3_MEMREGION_IROM]    = { 0x40000000,  0x60000 },
    [ESP32C3_MEMREGION_DROM]    = { 0x3ff00000,  0x20000 },
    [ESP32C3_MEMREGION_DRAM]    = { 0x3fc80000,  0x60000 },
    /* Merge SRAM0 and SRAM1 into a single entry */
    [ESP32C3_MEMREGION_IRAM]    = { 0x4037c000,  0x60000 + ESP32C3_INTERNAL_SRAM0_SIZE },
    [ESP32C3_MEMREGION_RTCFAST] = { 0x50000000,   0x2000 },
    [ESP32C3_MEMREGION_DCACHE]  = { 0x3c000000, 0x800000 },
    [ESP32C3_MEMREGION_ICACHE]  = { 0x42000000, 0x800000 },
    /* Virtual Framebuffer, used for the graphical interface */
    [ESP32C3_MEMREGION_FRAMEBUF] = { 0x20000000, ESP_RGB_MAX_VRAM_SIZE }
};


static bool addr_in_range(hwaddr addr, hwaddr start, hwaddr end)
{
    return addr >= start && addr < end;
}

#define ESP32C3_PHY_TRACE_START DR_REG_FE2_BASE
#define ESP32C3_PHY_TRACE_END   (DR_REG_BB_BASE + 0x1000)
#define ESP32C3_PHY_TRACE_SLOTS \
    ((ESP32C3_PHY_TRACE_END - ESP32C3_PHY_TRACE_START) / sizeof(uint32_t))

#if ESP32C3_WIFI_DIAGNOSTICS
static uint32_t esp32c3_phy_mmio_counts[ESP32C3_PHY_TRACE_SLOTS];
#endif

static void esp32c3_trace_phy_mmio(hwaddr phys_addr, bool is_write,
                                    unsigned int size, uint64_t value)
{
#if ESP32C3_WIFI_DIAGNOSTICS
    bool is_fe2 = addr_in_range(phys_addr, DR_REG_FE2_BASE,
                                DR_REG_FE2_BASE + 0x1000);
    bool is_fe = addr_in_range(phys_addr, DR_REG_FE_BASE,
                               DR_REG_FE_BASE + 0x1000);
    bool is_bb = addr_in_range(phys_addr, DR_REG_BB_BASE,
                               DR_REG_BB_BASE + 0x1000);
    size_t slot;
    uint32_t count;

    if (!is_fe2 && !is_fe && !is_bb) {
        return;
    }

    slot = (phys_addr - ESP32C3_PHY_TRACE_START) / sizeof(uint32_t);
    count = __atomic_add_fetch(&esp32c3_phy_mmio_counts[slot], 1,
                               __ATOMIC_RELAXED);
    if (count <= 4 || (count & (count - 1)) == 0) {
        fprintf(stderr,
                "esp32c3-phy-mmio: %s addr=0x%08" PRIx64
                " size=%u value=0x%08" PRIx64 " count=%u\n",
                is_write ? "write" : "read", (uint64_t)phys_addr,
                size, value, count);
        fflush(stderr);
    }
#else
    (void)phys_addr;
    (void)is_write;
    (void)size;
    (void)value;
#endif
}

static uint64_t esp32c3_io_read(void *opaque, hwaddr addr, unsigned int size)
{
    Esp32C3MachineState *ms = opaque;
    hwaddr phys_addr = ESP32C3_IO_START_ADDR + addr;
    uint32_t *registers = NULL;

    if (addr >= ESP32C3_LEDC_OFFSET &&
        addr < ESP32C3_LEDC_OFFSET + ESP32C3_LEDC_SIZE) {
        return readReg(addr);
    }

    if (addr >= ESP32C3_SARADC_OFFSET &&
        addr < ESP32C3_SARADC_OFFSET + ESP32C3_SARADC_SIZE) {
        return readReg(addr & ~3u);
    }

    if (addr >= 0x9004 && addr <= 0x9058 && !(addr & 3)) {
        return readReg(addr);
    }

    if (size == 4 && !(phys_addr & 3)) {
        if (addr_in_range(phys_addr, DR_REG_FE2_BASE,
                          DR_REG_FE2_BASE + 0x1000)) {
            registers = ms->fe2_registers;
        } else if (addr_in_range(phys_addr, DR_REG_FE_BASE, DR_REG_FE_BASE + 0x1000)) {
            registers = ms->fe_registers;
        } else if (addr_in_range(phys_addr, DR_REG_BB_BASE, DR_REG_BB_BASE + 0x1000)) {
            registers = ms->bb_registers;
        }
    }

    if (registers) {
        hwaddr base = addr_in_range(phys_addr, DR_REG_FE2_BASE,
                                    DR_REG_FE2_BASE + 0x1000) ?
                      DR_REG_FE2_BASE :
                      addr_in_range(phys_addr, DR_REG_FE_BASE,
                                    DR_REG_FE_BASE + 0x1000) ?
                      DR_REG_FE_BASE : DR_REG_BB_BASE;
        hwaddr offset = phys_addr - base;
        uint32_t value = registers[offset / sizeof(uint32_t)];

        if (base == DR_REG_FE_BASE &&
            offset == ESP32C3_FE_IQ_EST_STATUS &&
            (ms->fe_registers[ESP32C3_FE_IQ_EST_CTRL / sizeof(uint32_t)] &
             ESP32C3_FE_IQ_EST_START)) {
            value |= ESP32C3_FE_IQ_EST_DONE;
        }
        esp32c3_trace_phy_mmio(phys_addr, false, size, value);
        return value;
    }

    if (addr_in_range(phys_addr, DR_REG_RTC_I2C_BASE, DR_REG_RTC_I2C_BASE + 0x100)) {
        return (uint32_t) 0xffffff;
    } else if (phys_addr == DR_REG_SYSCON_BASE + A_SYSCON_ORIGIN_REG) {
        /* Return "QEMU" as a 32-bit value */
        return 0x51454d55;
    } else if (phys_addr == DR_REG_SYSCON_BASE + A_SYSCON_RND_DATA_REG) {
        /* Return a random 32-bit value */
        static bool init = false;
        if (!init) {
            srand(time(NULL));
            init = true;
        }
        return rand();
    } else if (phys_addr == DR_REG_ASSIST_DEBUG_BASE + A_ASSIST_DEBUG_CORE_0_DEBUG_MODE_REG) {
        return 0;
    } else {
        esp32c3_trace_phy_mmio(addr + ESP32C3_IO_START_ADDR, false, size, 0);
#if ESP32C3_IO_WARNING
        warn_report("[ESP32-C3] Unsupported read to $%08lx\n", ESP32C3_IO_START_ADDR + addr);
#endif
    }
    return 0;
}

static void esp32c3_io_write(void *opaque, hwaddr addr, uint64_t value, unsigned int size)
{
    Esp32C3MachineState *ms = opaque;
    hwaddr phys_addr = ESP32C3_IO_START_ADDR + addr;
    uint32_t *registers = NULL;

    if (addr >= ESP32C3_LEDC_OFFSET &&
        addr < ESP32C3_LEDC_OFFSET + ESP32C3_LEDC_SIZE) {
        writeReg(addr, value);

        return;
    }

    if (addr >= ESP32C3_SARADC_OFFSET &&
        addr < ESP32C3_SARADC_OFFSET + ESP32C3_SARADC_SIZE) {
        writeReg(addr & ~3u, value);

        return;
    }

    if (addr >= 0x9004 && addr <= 0x9058 && !(addr & 3)) {
        writeReg(addr, value);

        return;
    }

    if (size == 4 && !(phys_addr & 3)) {
        if (addr_in_range(phys_addr, DR_REG_FE2_BASE, DR_REG_FE2_BASE + 0x1000)) {
            registers = ms->fe2_registers;
        } else if (addr_in_range(phys_addr, DR_REG_FE_BASE, DR_REG_FE_BASE + 0x1000)) {
            registers = ms->fe_registers;
        } else if (addr_in_range(phys_addr, DR_REG_BB_BASE, DR_REG_BB_BASE + 0x1000)) {
            registers = ms->bb_registers;
        }
    }

    if (registers) {
        hwaddr base = addr_in_range(phys_addr, DR_REG_FE2_BASE, DR_REG_FE2_BASE + 0x1000) ?
                      DR_REG_FE2_BASE :
                      addr_in_range(phys_addr, DR_REG_FE_BASE,
                                    DR_REG_FE_BASE + 0x1000) ?
                      DR_REG_FE_BASE : DR_REG_BB_BASE;
        hwaddr offset = phys_addr - base;

        registers[offset / sizeof(uint32_t)] = value;
        if (base == DR_REG_FE_BASE && offset == ESP32C3_FE_IQ_EST_CTRL) {
            if (value & ESP32C3_FE_IQ_EST_START) {
                ms->fe_registers[ESP32C3_FE_IQ_EST_STATUS / sizeof(uint32_t)] |= ESP32C3_FE_IQ_EST_DONE;
            } else {
                ms->fe_registers[ESP32C3_FE_IQ_EST_STATUS / sizeof(uint32_t)] &= ~ESP32C3_FE_IQ_EST_DONE;
            }
        }
        esp32c3_trace_phy_mmio(phys_addr, true, size, value);
        return;
    }

#if ESP32C3_IO_WARNING
        warn_report("[ESP32-C3] Unsupported write $%08lx = %08lx\n", ESP32C3_IO_START_ADDR + addr, value);
#endif
}


/* Define operations for I/OS */
static const MemoryRegionOps esp32c3_io_ops = {
    .read =  esp32c3_io_read,
    .write = esp32c3_io_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};


/**
 * @brief Callback invoked when SoC's ESP32C3_RESET_GPIO_NAME pin is toggled
 */
static void esp32c3_reset_request(void* opaque, int n, int level)
{
    if (level) {
        ShutdownCause cause = SHUTDOWN_CAUSE_GUEST_RESET;
        qemu_system_reset_request(cause);
    }
}


static void esp32c3_init_spi_flash(Esp32C3MachineState *ms, BlockBackend* blk)
{
    DeviceState *spi_master = DEVICE(&ms->spi1);
    BusState* spi_bus = qdev_get_child_bus(spi_master, "spi");
    const char* flash_model = NULL;
    int64_t image_size = blk_getlength(blk);

    switch (image_size) {
        case 2  * MB: flash_model = "w25x16";    break;
        case 4  * MB: flash_model = "w25q32";    break;
        case 8  * MB: flash_model = "w25q64";    break;
        case 16 * MB: flash_model = "is25lp128"; break;
        default:
            error_report("Drive size error: only 2, 4, 8, and 16MB images are supported (got %" PRId64 " bytes)", image_size);
            exit(1);
    }

    /* Create the SPI flash model */
    DeviceState *flash_dev = qdev_new(flash_model);
    qdev_prop_set_drive(flash_dev, "drive", blk);
    qdev_prop_set_uint8(flash_dev, "cs", 1);

    /* Realize the SPI flash, its "drive" (blk) property must already be set! */
    qdev_realize(flash_dev, spi_bus, &error_fatal);
    qdev_connect_gpio_out_named(spi_master, SSI_GPIO_CS, 0, qdev_get_gpio_in_named(flash_dev, SSI_GPIO_CS, 0));
}


static void esp32c3_update_mac_irq(Esp32C3MachineState *ms)
{
    qemu_set_irq(qdev_get_gpio_in(DEVICE(&ms->intmatrix),
                                  ETS_WIFI_MAC_INTR_SOURCE),
                 ms->eth_mac_irq_level || ms->wifi_mac_irq_level);
}

static void esp32c3_mac_irq_set(void *opaque, int source, int level)
{
    Esp32C3MachineState *ms = opaque;

    if (source == 0) {
        ms->eth_mac_irq_level = level != 0;
    } else {
        ms->wifi_mac_irq_level = level != 0;
    }
    esp32c3_update_mac_irq(ms);
}

static NICInfo *esp32c3_find_wifi_nic(void)
{
#if ESP32C3_WIFI_DIAGNOSTICS
    qemu_log_mask(LOG_ESP_INIT, "esp32c3: searching %d NIC configuration(s) for model %s\n",
             nb_nics, TYPE_ESP32C3_WIFI);
#endif

    for (int i = 0; i < nb_nics; i++) {
        NICInfo *nd = &nd_table[i];

#if ESP32C3_WIFI_DIAGNOSTICS
        if (nd->used) {
            qemu_log_mask(LOG_ESP_INIT, "esp32c3: NIC[%d] name=%s model=%s instantiated=%d\n",
                     i, nd->name ? nd->name : "(anonymous)",
                     nd->model ? nd->model : "(unspecified)",
                     nd->instantiated);
        }
#endif
        if (nd->used && nd->model &&
            strcmp(nd->model, TYPE_ESP32C3_WIFI) == 0) {
#if ESP32C3_WIFI_DIAGNOSTICS
            qemu_log_mask(LOG_ESP_INIT, "esp32c3: selected Wi-Fi NIC[%d]\n", i);
#endif
            return nd;
        }
    }
#if ESP32C3_WIFI_DIAGNOSTICS
    qemu_log_mask(LOG_GUEST_ERROR, "esp32c3: no Wi-Fi NIC matched model %s\n",
             TYPE_ESP32C3_WIFI);
#endif
    return NULL;
}

static void esp32c3_init_wifi(Esp32C3MachineState *ms)
{
    NICInfo *nd = esp32c3_find_wifi_nic();
    SysBusDevice *sbd;
    SysBusDevice *ana_sbd;

    if (!nd) {
        return;
    }

    object_initialize_child(OBJECT(ms), "wifi", &ms->wifi,
                            TYPE_ESP32C3_WIFI);
    ms->wifi_dev = DEVICE(&ms->wifi);
    qdev_set_nic_properties(ms->wifi_dev, nd);
#if ESP32C3_WIFI_DIAGNOSTICS
    qemu_log_mask(LOG_ESP_INIT, "esp32c3: Wi-Fi NIC properties applied; instantiated=%d\n",
             nd->instantiated);
#endif

    /* The guest derives its station MAC from the C3 factory-MAC eFuse. When
     * no eFuse image was supplied, seed it with the selected QEMU NIC MAC so
     * the 802.11 station identity and network backend identity agree. */
    if (!ms->efuse.parent.blk) {
        const uint8_t *mac = nd->macaddr.a;

        ms->efuse.parent.efuses.blocks.rd_mac_spi_sys_0 =
            (uint32_t)mac[5] | ((uint32_t)mac[4] << 8) |
            ((uint32_t)mac[3] << 16) | ((uint32_t)mac[2] << 24);
        ms->efuse.parent.efuses.blocks.rd_mac_spi_sys_1 =
            (uint32_t)mac[1] | ((uint32_t)mac[0] << 8);
#if ESP32C3_WIFI_DIAGNOSTICS
        qemu_log_mask(LOG_ESP_INIT, "esp32c3: seeded factory MAC eFuse from Wi-Fi NIC "
                 "%02x:%02x:%02x:%02x:%02x:%02x\n",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
#endif
    }

    /* Set the sibling link while both devices are attached and unrealized. */
    object_initialize_child(OBJECT(ms), "ana", &ms->ana, TYPE_ESP32C3_ANA);
    object_property_set_link(OBJECT(&ms->ana), "wifi",
                             OBJECT(ms->wifi_dev), &error_fatal);

    sbd = SYS_BUS_DEVICE(ms->wifi_dev);
    sysbus_realize(sbd, &error_fatal);
    memory_region_add_subregion_overlap(get_system_memory(),
                                        ESP32C3_WIFI_BASE,
                                        sysbus_mmio_get_region(sbd, 0), 1);
    memory_region_add_subregion_overlap(get_system_memory(),
                                        ESP32C3_WIFI_MAC_BASE,
                                        sysbus_mmio_get_region(sbd, 1), 1);

    ms->mac_irq[1] = qemu_allocate_irq(esp32c3_mac_irq_set, ms, 1);
    sysbus_connect_irq(sbd, 0, ms->mac_irq[1]);

    ana_sbd = SYS_BUS_DEVICE(&ms->ana);
    sysbus_realize(ana_sbd, &error_fatal);
    memory_region_add_subregion_overlap(get_system_memory(),
                                        DR_REG_RTC_I2C_BASE,
                                        sysbus_mmio_get_region(ana_sbd, 0), 1);
}

static void esp32c3_init_openeth(Esp32C3MachineState *ms)
{
    MemoryRegion* mr = NULL;
    SysBusDevice* sbd = NULL;

    MemoryRegion* sys_mem = get_system_memory();

    /* Create a new OpenCores Ethernet component */
    DeviceState* open_eth_dev = qemu_create_nic_device("open_eth", true, NULL);
    if (!open_eth_dev) {
        return;
    }

    ms->eth = open_eth_dev;

    sbd = SYS_BUS_DEVICE(open_eth_dev);
    sysbus_realize(sbd, &error_fatal);

    /* OpenCores Ethernet has two memory regions: one for registers and one for descriptors,
        * we need to provide one I/O range for each of them */
    mr = sysbus_mmio_get_region(sbd, 0);
    memory_region_add_subregion_overlap(sys_mem, DR_REG_EMAC_BASE, mr, 0);
    mr = sysbus_mmio_get_region(sbd, 1);
    memory_region_add_subregion_overlap(sys_mem, DR_REG_EMAC_BASE + 0x400, mr, 0);

    ms->mac_irq[0] = qemu_allocate_irq(esp32c3_mac_irq_set, ms, 0);
    sysbus_connect_irq(sbd, 0, ms->mac_irq[0]);

}


static void esp32c3_load_firmware(MachineState *machine)
{
    Esp32C3MachineState *ms = ESP32C3_MACHINE(machine);
    esp32c3_active_machine = ms;
    const char *bios_filename = NULL;

    if (machine->firmware) bios_filename = machine->firmware;

    if (machine->kernel_filename) {
        if (bios_filename) {
            qemu_log_mask(LOG_ESP_INIT, "Warning: both -bios and -kernel arguments specified. Only loading the the -kernel file.\n");
        }
        bios_filename = machine->kernel_filename;
    }

    if (bios_filename) {
        /* Since EspRISCVCPU doens't have a RISCVHartArrayState field, let's bake one on the stack. It will only be
         * used to get the type of the RISC-V CPU (32 or 64 bits) in `riscv_load_kernel` */
        RISCVHartArrayState hart = {
            .harts = &ms->soc.parent_obj,
            .num_harts = 1,
        };

        /* The function `riscv_load_kernel` won't load the ELF file at its entry point, so we have to look
         * for the ELF entry point manually here */
        uint64_t elf_entry = ESP32C3_RESET_ADDRESS;

        /* The entry point address should be populated regardless of the return value */
        load_elf_ram_sym(bios_filename, NULL, NULL, NULL,
                        &elf_entry, NULL, NULL, NULL, 0,
                        EM_RISCV, 1, 0, NULL, false, NULL);

        /* On failure, riscv_load_kernel exits the program */
        qemu_log_mask(LOG_ESP_INIT, "Loading kernel at address 0x%08" PRIx64 "\n", elf_entry);
        riscv_load_kernel(machine, &hart, elf_entry, false, NULL);
        if (elf_entry != ESP32C3_RESET_ADDRESS) {
            qdev_prop_set_uint64(DEVICE(&ms->soc), "resetvec", elf_entry);
        }
    } else {
        /* Open and load the "bios", which is the ROM binary, also named "first stage bootloader" */
        char *rom_binary = qemu_find_file(QEMU_FILE_TYPE_BIOS, "esp32c3-rom.bin");
        if (rom_binary == NULL) {
            error_report("Error: -bios argument not set, and ROM code binary not found (1)");
            exit(1);
        }

        /* Load ROM file at the reset address */
        int size = load_image_targphys_as(rom_binary, ESP32C3_RESET_ADDRESS, 0x60000, CPU(&ms->soc)->as);
        if (size < 0) {
            error_report("Error: could not load ROM binary '%s'", rom_binary);
            exit(1);
        }

        g_free(rom_binary);
    }
}


static void esp32c3_machine_init(MachineState *machine)
{
    /* First thing to do is to check if a drive format and a file ahve been passed through the command line.
     * In fact, we will emulate the SPI flash if `if=mtd` was given. To know this, we will need to use the
     * Global API's function `driver_get`. */
    BlockBackend* blk = NULL;
    DriveInfo *dinfo = drive_get(IF_MTD, 0, 0);
    if (dinfo) {
        /* MTD was given! We need to initialize and emulate SPI flash */
        qemu_log_mask(LOG_ESP_INIT, "Adding SPI flash device\n");
        blk = blk_by_legacy_dinfo(dinfo);
    } else {
        qemu_log_mask(LOG_ESP_INIT, "Not initializing SPI Flash\n");
    }

    /* Re-use the macro that checks and casts any generic/parent class to the real child instance */
    Esp32C3MachineState *ms = ESP32C3_MACHINE(machine);

    /* Initialize SoC */
    object_initialize_child(OBJECT(ms), "soc", &ms->soc, TYPE_ESP_RISCV_CPU);
    qdev_prop_set_uint64(DEVICE(&ms->soc), "resetvec", ESP32C3_RESET_ADDRESS);

    /* Initialize the memory mapping */
    const struct MemmapEntry *memmap = esp32c3_memmap;
    MemoryRegion *sys_mem = get_system_memory();

    /* Initialize the IROM */
    MemoryRegion *irom = g_new(MemoryRegion, 1);
    memory_region_init_rom(irom, NULL, "esp32c3.irom", memmap[ESP32C3_MEMREGION_IROM].size, &error_fatal);
    memory_region_add_subregion(sys_mem, memmap[ESP32C3_MEMREGION_IROM].base, irom);

    /* Initialize the DROM as an alias to IROM. */
    MemoryRegion *drom = g_new(MemoryRegion, 1);
    const hwaddr offset_in_orig = 0x40000;
    memory_region_init_alias(drom, NULL, "esp32c3.drom", irom, offset_in_orig, memmap[ESP32C3_MEMREGION_DROM].size);
    memory_region_add_subregion(sys_mem, memmap[ESP32C3_MEMREGION_DROM].base, drom);

    /* Initialize the IRAM */
    MemoryRegion *iram = g_new(MemoryRegion, 1);
    memory_region_init_ram(iram, NULL, "esp32c3.iram", memmap[ESP32C3_MEMREGION_IRAM].size, &error_fatal);
    memory_region_add_subregion(sys_mem, memmap[ESP32C3_MEMREGION_IRAM].base, iram);

    /* Initialize DRAM as an alias to IRAM (not including Internal SRAM 0) */
    MemoryRegion *dram = g_new(MemoryRegion, 1);
    /* DRAM mirrors IRAM for SRAM 1, skip the SRAM 0 area */
    memory_region_init_alias(dram, NULL, "esp32c3.dram", iram,
                             ESP32C3_INTERNAL_SRAM0_SIZE, memmap[ESP32C3_MEMREGION_DRAM].size);
    memory_region_add_subregion(sys_mem, memmap[ESP32C3_MEMREGION_DRAM].base, dram);

    /* Initialize RTC Fast Memory as regular RAM */
    MemoryRegion *rtcram = g_new(MemoryRegion, 1);
    memory_region_init_ram(rtcram, NULL, "esp32c3.rtcram", memmap[ESP32C3_MEMREGION_RTCFAST].size, &error_fatal);
    memory_region_add_subregion(sys_mem, memmap[ESP32C3_MEMREGION_RTCFAST].base, rtcram);

    esp32c3_load_firmware(machine);

    qdev_realize(DEVICE(&ms->soc), NULL, &error_fatal);

    memory_region_init_io(&ms->iomem, OBJECT(&ms->soc), &esp32c3_io_ops,
                          ms, "esp32c3.iomem", 0xd1000);
    memory_region_add_subregion(sys_mem, ESP32C3_IO_START_ADDR, &ms->iomem);


    /* Initialize the peripheral bus */
    qbus_init(&ms->periph_bus, sizeof(ms->periph_bus),
              TYPE_SYSTEM_BUS, DEVICE(&ms->soc), "esp32c3-periph-bus");

    /* Initialize the main I/O of the CPU that waits for "reset" requests */
    qdev_init_gpio_in_named(DEVICE(&ms->soc), esp32c3_reset_request, ESP32C3_RESET_GPIO_NAME, 1);

    /* Initialize the I/O peripherals */
    for (int i = 0; i < ESP32C3_UART_COUNT; ++i) {
        char name[16];
        snprintf(name, sizeof(name), "uart%d", i);
        object_initialize_child(OBJECT(machine), name, &ms->uart[i], TYPE_ESP32C3_UART);
    }

    object_initialize_child(OBJECT(machine), "intmatrix", &ms->intmatrix, TYPE_ESP32C3_INTMATRIX);
    object_initialize_child(OBJECT(machine), "gpio", &ms->gpio, TYPE_ESP32C3_GPIO);
    object_initialize_child(OBJECT(machine), "extmem", &ms->cache, TYPE_ESP32C3_CACHE);
    object_initialize_child(OBJECT(machine), "efuse", &ms->efuse, TYPE_ESP32C3_EFUSE);
    object_initialize_child(OBJECT(machine), "clock", &ms->clock, TYPE_ESP32C3_CLOCK);
    object_initialize_child(OBJECT(machine), "sha", &ms->sha, TYPE_ESP32C3_SHA);
    object_initialize_child(OBJECT(machine), "aes", &ms->aes, TYPE_ESP32C3_AES);
    object_initialize_child(OBJECT(machine), "gdma", &ms->gdma, TYPE_ESP32C3_GDMA);
    object_initialize_child(OBJECT(machine), "rsa", &ms->rsa, TYPE_ESP32C3_RSA);
    object_initialize_child(OBJECT(machine), "hmac", &ms->hmac, TYPE_ESP32C3_HMAC);
    object_initialize_child(OBJECT(machine), "ds", &ms->ds, TYPE_ESP32C3_DS);
    object_initialize_child(OBJECT(machine), "xts_aes", &ms->xts_aes, TYPE_ESP32C3_XTS_AES);
    object_initialize_child(OBJECT(machine), "timg0", &ms->timg[0], TYPE_ESP32C3_TIMG);
    object_initialize_child(OBJECT(machine), "timg1", &ms->timg[1], TYPE_ESP32C3_TIMG);
    object_initialize_child(OBJECT(machine), "systimer", &ms->systimer, TYPE_ESP32C3_SYSTIMER);
    object_initialize_child(OBJECT(machine), "spi1", &ms->spi1, TYPE_ESP32C3_SPI);
    object_initialize_child(OBJECT(machine), "spi2", &ms->spi2, TYPE_ESP32C3_GP_SPI);
    object_initialize_child(OBJECT(machine), "i2c", &ms->i2c, TYPE_ESP32C3_I2C);
    object_initialize_child(OBJECT(machine), "rtccntl", &ms->rtccntl, TYPE_ESP32C3_RTC_CNTL);
    object_initialize_child(OBJECT(machine), "jtag", &ms->jtag, TYPE_ESP32C3_JTAG);
    object_initialize_child(OBJECT(machine), "rgb", &ms->rgb, TYPE_ESP_RGB);

    /* Realize all the I/O peripherals we depend on */

    /* Interrupt matrix realization */
    DeviceState* intmatrix_dev = DEVICE(&ms->intmatrix);
    {
        /* Store the current Machine CPU in the interrupt matrix */
        object_property_set_link(OBJECT(&ms->intmatrix), "cpu", OBJECT(&ms->soc), &error_abort);
        sysbus_realize(SYS_BUS_DEVICE(&ms->intmatrix), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->intmatrix), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_INTERRUPT_BASE, mr, 0);

        /* Connect all the interrupt matrix 31 output lines to the CPU 31 input IRQ lines.
         * The lines are indexed starting at 1.
         */
        for (int i = 0; i <= ESP32C3_CPU_INT_COUNT; i++) {
            qemu_irq cpu_input = qdev_get_gpio_in_named(DEVICE(&ms->soc), ESP_CPU_IRQ_LINES_NAME, i);
            qdev_connect_gpio_out_named(intmatrix_dev, ESP32C3_INT_MATRIX_OUTPUT_NAME, i, cpu_input);
        }
    }

    /* Initialize OpenCores Ethernet controller now sicne it requires the interrupt matrix */
    esp32c3_init_openeth(ms);
    /* Wi-Fi is optional and is enabled by -nic user,model=esp32c3_wifi. */
    esp32c3_init_wifi(ms);

    /* USB Serial JTAG realization */
    {
        sysbus_realize(SYS_BUS_DEVICE(&ms->jtag), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->jtag), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_USB_SERIAL_JTAG_BASE, mr, 0);
    }

    /* RTC CNTL realization */
    {
        sysbus_realize(SYS_BUS_DEVICE(&ms->rtccntl), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->rtccntl), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_RTCCNTL_BASE, mr, 0);
        /* Connect CNTL's reset-request GPIO to the SoC's reset GPIO */
        qdev_connect_gpio_out_named(DEVICE(&ms->rtccntl), ESP32C3_RTC_CPU_RESET_GPIO, 0,
                                    qdev_get_gpio_in_named(DEVICE(&ms->soc), ESP32C3_RESET_GPIO_NAME, 0));
    }

    /* SPI1 controller (SPI Flash) */
    {
        ms->spi1.xts_aes = &ms->xts_aes;
        sysbus_realize(SYS_BUS_DEVICE(&ms->spi1), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->spi1), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_SPI1_BASE, mr, 0);
        if (blk) {
            esp32c3_init_spi_flash(ms, blk);
        }
    }

    /* GP-SPI2 controller used by firmware and routed to SimulIDE pins. */
    {
        sysbus_realize(SYS_BUS_DEVICE(&ms->spi2), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->spi2), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_SPI2_BASE, mr, 0);
        sysbus_connect_irq(SYS_BUS_DEVICE(&ms->spi2), 0,
                           qdev_get_gpio_in(intmatrix_dev, ETS_SPI2_INTR_SOURCE));
    }

    /* I2C controller (single instance on ESP32-C3) */
    {
        ms->i2c.number = 0;
        sysbus_realize(SYS_BUS_DEVICE(&ms->i2c), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->i2c), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_I2C_EXT_BASE, mr, 0);
        sysbus_connect_irq(SYS_BUS_DEVICE(&ms->i2c), 0,
                           qdev_get_gpio_in(intmatrix_dev, ETS_I2C_EXT0_INTR_SOURCE));
    }

    for (int i = 0; i < ESP32C3_UART_COUNT; ++i) {
        const hwaddr uart_base[] = { DR_REG_UART_BASE, DR_REG_UART1_BASE };
        sysbus_realize(SYS_BUS_DEVICE(&ms->uart[i]), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->uart[i]), 0);
        memory_region_add_subregion_overlap(sys_mem, uart_base[i], mr, 0);
        sysbus_connect_irq(SYS_BUS_DEVICE(&ms->uart[i]), 0,
                           qdev_get_gpio_in(intmatrix_dev, ETS_UART0_INTR_SOURCE + i));
    }

    /* GPIO realization */
    {
        sysbus_realize(SYS_BUS_DEVICE(&ms->gpio), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->gpio), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_GPIO_BASE, mr, 0);
        sysbus_connect_irq(SYS_BUS_DEVICE(&ms->gpio), 0,
                           qdev_get_gpio_in(intmatrix_dev, ETS_GPIO_INTR_SOURCE));
        sysbus_connect_irq(SYS_BUS_DEVICE(&ms->gpio), 1,
                           qdev_get_gpio_in(intmatrix_dev, ETS_GPIO_NMI_SOURCE));
    }

    /* (Extmem) Cache realization */
    {
        if (blk) ms->cache.flash_blk = blk;

        ms->cache.xts_aes = &ms->xts_aes;
        sysbus_realize(SYS_BUS_DEVICE(&ms->cache), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->cache), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_EXTMEM_BASE, mr, 0);

        memory_region_add_subregion_overlap(sys_mem, ms->cache.dcache_base, &ms->cache.dcache, 0);
        memory_region_add_subregion_overlap(sys_mem, ms->cache.icache_base, &ms->cache.icache, 0);
    }

    /* eFuses realization */
    {
        sysbus_realize(SYS_BUS_DEVICE(&ms->efuse), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->efuse), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_EFUSE_BASE, mr, 0);
        sysbus_connect_irq(SYS_BUS_DEVICE(&ms->efuse), 0,
                       qdev_get_gpio_in(intmatrix_dev, ETS_EFUSE_INTR_SOURCE));
    }

    /* System clock realization */
    {
        sysbus_realize(SYS_BUS_DEVICE(&ms->clock), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->clock), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_SYSTEM_BASE, mr, 0);
        mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->clock), 1);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_SYSCON_BASE, mr, 1);
        /* Connect the IRQ lines to the interrupt matrix */
        for (int i = 0; i < ESP32C3_SYSTEM_CPU_INTR_COUNT; i++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(&ms->clock), i,
                           qdev_get_gpio_in(intmatrix_dev, ETS_FROM_CPU_INTR0_SOURCE + i));
        }
    }

    /* Timer Groups realization */
    {
        sysbus_realize(SYS_BUS_DEVICE(&ms->timg[0]), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->timg[0]), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_TIMERGROUP0_BASE, mr, 0);
        /* Connect the T0 interrupt line to the interrupt matrix */
        qdev_connect_gpio_out_named(DEVICE(&ms->timg[0]), ESP32C3_T0_IRQ_INTERRUPT, 0,
                                    qdev_get_gpio_in(intmatrix_dev, ETS_TG0_T0_LEVEL_INTR_SOURCE));
        /* Connect the Watchdog interrupt line to the interrupt matrix */
        qdev_connect_gpio_out_named(DEVICE(&ms->timg[0]), ESP32C3_WDT_IRQ_INTERRUPT, 0,
                                    qdev_get_gpio_in(intmatrix_dev, ETS_TG0_WDT_LEVEL_INTR_SOURCE));
        /* Connect the Watchdog reset request to the CNTL's WDT0 line */
        qdev_connect_gpio_out_named(DEVICE(&ms->timg[0]), ESP32C3_WDT_IRQ_RESET, 0,
                                    qdev_get_gpio_in(DEVICE(&ms->rtccntl), ESP32C3_TG0WDT_SYS_RESET));

    }
    {
        sysbus_realize(SYS_BUS_DEVICE(&ms->timg[1]), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->timg[1]), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_TIMERGROUP1_BASE, mr, 0);
        /* Connect the T0 interrupt line to the interrupt matrix */
        qdev_connect_gpio_out_named(DEVICE(&ms->timg[1]), ESP32C3_T0_IRQ_INTERRUPT, 0,
                                    qdev_get_gpio_in(intmatrix_dev, ETS_TG1_T0_LEVEL_INTR_SOURCE));
        qdev_connect_gpio_out_named(DEVICE(&ms->timg[1]), ESP32C3_WDT_IRQ_INTERRUPT, 0,
                                    qdev_get_gpio_in(intmatrix_dev, ETS_TG1_WDT_LEVEL_INTR_SOURCE));
        qdev_connect_gpio_out_named(DEVICE(&ms->timg[1]), ESP32C3_WDT_IRQ_RESET, 0,
                                    qdev_get_gpio_in(DEVICE(&ms->rtccntl), ESP32C3_TG1WDT_SYS_RESET));
    }

    /* System timer */
    {
        sysbus_realize(SYS_BUS_DEVICE(&ms->systimer), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->systimer), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_SYSTIMER_BASE, mr, 0);
        for (int i = 0; i < ESP_SYSTIMER_IRQ_COUNT; i++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(&ms->systimer), i,
                           qdev_get_gpio_in(intmatrix_dev, ETS_SYSTIMER_TARGET0_EDGE_INTR_SOURCE + i));
        }
    }

    /* GDMA Realization */
    {
        object_property_set_link(OBJECT(&ms->gdma), "soc_mr", OBJECT(dram), &error_abort);
        sysbus_realize(SYS_BUS_DEVICE(&ms->gdma), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->gdma), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_GDMA_BASE, mr, 0);
        /* On the ESP32-C3, both IN and OUT channels are connected to the same Connect the IRQs to the Interrupt Matrix */
        for (int i = 0; i < ESP32C3_GDMA_CHANNEL_COUNT; i++) {
            qdev_connect_gpio_out_named(DEVICE(&ms->gdma), ESP_GDMA_IRQ_IN_NAME, i,
                                        qdev_get_gpio_in(intmatrix_dev, ETS_DMA_CH0_INTR_SOURCE + i));
            qdev_connect_gpio_out_named(DEVICE(&ms->gdma), ESP_GDMA_IRQ_OUT_NAME, i,
                                        qdev_get_gpio_in(intmatrix_dev, ETS_DMA_CH0_INTR_SOURCE + i));
        }

    }

    /* SHA realization */
    {
        ms->sha.parent.gdma = ESP_GDMA(&ms->gdma);
        sysbus_realize(SYS_BUS_DEVICE(&ms->sha), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->sha), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_SHA_BASE, mr, 0);
        sysbus_connect_irq(SYS_BUS_DEVICE(&ms->sha), 0,
                           qdev_get_gpio_in(intmatrix_dev, ETS_SHA_INTR_SOURCE));
    }

    /* AES realization */
    {
        ms->aes.parent.gdma = ESP_GDMA(&ms->gdma);
        sysbus_realize(SYS_BUS_DEVICE(&ms->aes), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->aes), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_AES_BASE, mr, 0);
        sysbus_connect_irq(SYS_BUS_DEVICE(&ms->aes), 0,
                           qdev_get_gpio_in(intmatrix_dev, ETS_AES_INTR_SOURCE));
    }

    /* RSA realization */
    {
        sysbus_realize(SYS_BUS_DEVICE(&ms->rsa), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->rsa), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_RSA_BASE, mr, 0);
        sysbus_connect_irq(SYS_BUS_DEVICE(&ms->rsa), 0,
                           qdev_get_gpio_in(intmatrix_dev, ETS_RSA_INTR_SOURCE));
    }

    /* HMAC realization */
    {
        ms->hmac.parent.efuse = ESP_EFUSE(&ms->efuse);
        qdev_realize(DEVICE(&ms->hmac), &ms->periph_bus, &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->hmac), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_HMAC_BASE, mr, 0);
    }

    /* Digital Signature realization */
    {
        ms->ds.parent.hmac = ESP_HMAC(&ms->hmac);
        ms->ds.parent.aes = ESP_AES(&ms->aes);
        ms->ds.parent.rsa = ESP_RSA(&ms->rsa);
        ms->ds.parent.sha = ESP_SHA(&ms->sha);
        qdev_realize(DEVICE(&ms->ds), &ms->periph_bus, &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->ds), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_DIGITAL_SIGNATURE_BASE, mr, 0);
    }

    /* XTS-AES realization */
    {
        ms->xts_aes.efuse = ESP_EFUSE(&ms->efuse);
        ms->xts_aes.clock = &ms->clock;
        qdev_realize(DEVICE(&ms->xts_aes), &ms->periph_bus, &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->xts_aes), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_AES_XTS_BASE, mr, 0);
    }

    /* RGB display realization */
    {
        /* Give the internal RAM memory region to the display */
        ms->rgb.intram = dram;
        sysbus_realize(SYS_BUS_DEVICE(&ms->rgb), &error_fatal);
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->rgb), 0);
        memory_region_add_subregion_overlap(sys_mem, DR_REG_FRAMEBUF_BASE, mr, 0);
        memory_region_add_subregion_overlap(sys_mem, esp32c3_memmap[ESP32C3_MEMREGION_FRAMEBUF].base, &ms->rgb.vram, 0);
    }

    ///esp32c3_simulide_bridge_create(sys_mem, DEVICE(&ms->intmatrix));
}


/* Initialize machine type */
static void esp32c3_machine_class_init(ObjectClass *oc, void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);
    mc->desc = "Espressif ESP32-C3 machine";
    mc->default_cpu_type = TYPE_ESP_RISCV_CPU;
    mc->init = esp32c3_machine_init;
    mc->max_cpus = 1;
    mc->default_cpus = 1;
    // 0x4f600
    mc->default_ram_size = 400 * 1024;
}

/* Create a new type of machine ("child class") */
static const TypeInfo esp32c3_info = {
    .name = TYPE_ESP32C3_MACHINE,
    /* Specify the parent class, i.e. the class we derivate from */
    .parent = TYPE_MACHINE,
    /* Real size in bytes of our machine instance */
    .instance_size = sizeof(Esp32C3MachineState),
    /* Override the init function to one we defined above */
    .class_init = esp32c3_machine_class_init,
};

static void esp32c3_machine_type_init(void)
{
    type_register_static(&esp32c3_info);
}

type_init(esp32c3_machine_type_init);
