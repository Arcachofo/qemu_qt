/*
 * ESP8266 (Xtensa LX106) machine for SimulIDE
 *
 * SimulIDE uses a shared-memory bridge to access the UART and GPIO
 * peripherals. There is no boot ROM (the ESP8266 ROM is proprietary),
 * so the user firmware is loaded directly into IRAM.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "qemu/datadir.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "sysemu/blockdev.h"
#include "sysemu/block-backend.h"
#include "hw/hw.h"
#include "hw/boards.h"
#include "hw/loader.h"
#include "hw/sysbus.h"
#include "hw/xtensa/xtensa_memory.h"
#include "hw/qdev-properties.h"
#include "hw/xtensa/esp32/esp32_uart.h"
#include "hw/xtensa/esp8266/esp8266_gpio.h"
#include "hw/xtensa/esp8266/esp8266_frc1.h"
#include "hw/xtensa/esp8266/esp8266.h"
#include "target/xtensa/cpu.h"
#include "hw/misc/unimp.h"
#include "core-lx106/core-isa.h"
#include "sysemu/sysemu.h"
#include "sysemu/reset.h"
#include "sysemu/cpus.h"
#include "exec/exec-all.h"
#include "elf.h"
#include "system/simuliface.h"
#include "exec/address-spaces.h"
#include "net/net.h"
#include "qemu/bswap.h"

#define TYPE_ESP8266_CPU    XTENSA_CPU_TYPE_NAME("lx106")

/* The user application is loaded at the start of the IRAM, there is
 * no boot ROM in the machine. */
#define ESP8266_IRAM_BASE   0x40000000
#define ESP8266_IROM_BASE   0x40200000
#define ESP8266_IROM_SIZE   0x100000
#define ESP8266_ROM_BASE    0x40000000
#define ESP8266_ROM_SIZE    0x10000
#define ESP8266_ROM_NAME    "esp8266.rom"

#define ESP8266_UART0_BASE  0x60000000
#define ESP8266_UART1_BASE  0x60000f00

#define ESP8266_GPIO_BASE   0x60000300
#define ESP8266_FRC_BASE    0x60000600

static Esp8266MachineState *esp8266_active_machine;

static void esp8266_simulide_gpio_input(uint32_t state)
{
    if( !esp8266_active_machine || !esp8266_active_machine->gpio ) return;

    esp8266_gpio_set_input( ESP8266_GPIO(esp8266_active_machine->gpio), state );
}

static void esp8266_interrupt( uint64_t irqNumber, uint64_t irqLevel )
{
    if( !esp8266_active_machine ) return;

    if( irqNumber == 34 || irqNumber == 35 ) {
        ESP32UARTState *uart = ESP32_UART( esp8266_active_machine->uart[irqNumber-34] );
        uart_set_interrupt( uart, irqLevel );
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "esp8266: unsupported SimulIDE interrupt %" PRIu64 "\n", irqNumber);
    }
}

static uint64_t translate_phys_addr(void *opaque, uint64_t addr)
{
    XtensaCPU *cpu = opaque;

    return cpu_get_phys_page_debug(CPU(cpu), addr);
}

static void esp8266_reset(void *opaque)
{
    Esp8266MachineState *ms = opaque;

    cpu_reset(CPU(ms->cpu));
    esp8266_dport_reset(&ms->dport);
    esp8266_iomux_reset(&ms->iomux);
    esp8266_rtc_reset(&ms->rtc);
    esp8266_i2c_reset(&ms->i2c);
    esp8266_wdev_reset(&ms->wdev);
    esp8266_spi_reset(&ms->spi);
    esp8266_hspi_reset(&ms->hspi);
    /* UARTs are created after the first call from machine init, so skip
     * them until they exist. */
    for (int i = 0; i < 2; ++i) {
        if (ms->uart[i]) device_cold_reset(ms->uart[i]);
    }

    /* cpu_reset() set PC to the mask ROM reset vector (VECBASE + 0x80). The
     * ROM initialises DRAM and peripherals, then boots the flash image. The
     * SPI AHB cache is enabled here so IROM code (flash offset N at
     * 0x40200000 + N) can be fetched. */
    ms->spi.reg[ESP8266_SPI_FLASH_CTRL] |= ESP8266_SPI_FLASH_CTRL_ENABLE_AHB;
    memory_region_set_enabled(&ms->spi.cache, true);
}

/* Fill the SPI flash buffer from a "-drive if=mtd,format=raw" image, like the
 * ESP32 family does. The image is read once at startup; flash writes stay in
 * the emulated buffer and are not written back to the file. */
static void esp8266_load_flash_drive(Esp8266MachineState *ms, BlockBackend *blk)
{
    int64_t len = blk_getlength(blk);
    uint8_t first = 0;
    int ret;

    /* Claim the drive for the SPI flash device, otherwise QEMU reports it
     * as an orphaned "-drive if=mtd" on this machine. */
    if (blk_attach_dev(blk, DEVICE(&ms->spi)) < 0) {
        error_report("ESP8266 flash drive is already in use");
        exit(1);
    }

    /* Same accepted sizes as the ESP32, ESP32-C3 and ESP32-S3 machines. */
    switch (len) {
    case 2 * 1024 * 1024:
    case 4 * 1024 * 1024:
    case 8 * 1024 * 1024:
    case 16 * 1024 * 1024:
        break;
    default:
        error_report("ESP8266 flash image size %" PRId64 " is not supported "
                     "(only 2, 4, 8, 16 MB)", len);
        exit(1);
    }

    ret = blk_pread(blk, 0, 1, &first, 0);
    if (ret < 0 || first != 0xe9) {
        error_report("ESP8266 flash image has no bootloader header (0xE9) at 0x0");
        exit(1);
    }

    ret = blk_pread(blk, 0, len, ms->spi.flash_image, 0);
    if (ret < 0) {
        error_report("Could not read ESP8266 flash image: %s", strerror(-ret));
        exit(1);
    }
    ms->flash_drive = true;
}

static void esp8266_machine_init(MachineState *machine)
{
    Esp8266MachineState *ms = ESP8266_MACHINE(machine);

    ms->cpu = XTENSA_CPU(cpu_create(machine->cpu_type));
    ms->cpu->env.sregs[PRID] = 0;
    ms->fw_entry = ESP8266_IRAM_BASE;
    esp8266_active_machine = ms;
    setSimulideInterruptHandler( esp8266_interrupt );
    //updtCpuFreqHz(80000000);
    updtSimuFreq(80000000, 80000000);

    /* Peripheral devices are created and realized before the first
     * esp8266_reset() below: their instance_init builds the MMIO regions,
     * timers and backing stores that the reset helpers touch. Address
     * mapping happens later, next to the other window mappings. */
    object_initialize_child( OBJECT(machine), "dport", &ms->dport, TYPE_ESP8266_DPORT);
    object_initialize_child( OBJECT(machine), "iomux", &ms->iomux, TYPE_ESP8266_IOMUX);
    object_initialize_child( OBJECT(machine), "rtc"  , &ms->rtc  , TYPE_ESP8266_RTC);
    object_initialize_child( OBJECT(machine), "i2c"  , &ms->i2c  , TYPE_ESP8266_I2C);
    object_initialize_child( OBJECT(machine), "spi"  , &ms->spi  , TYPE_ESP8266_SPI);
    object_initialize_child( OBJECT(machine), "hspi" , &ms->hspi , TYPE_ESP8266_HSPI);
    object_initialize_child( OBJECT(machine), "wdev" , &ms->wdev , TYPE_ESP8266_WDEV);
    ms->wdev.ms = ms;
    sysbus_realize( SYS_BUS_DEVICE(&ms->dport), &error_fatal);
    sysbus_realize( SYS_BUS_DEVICE(&ms->iomux), &error_fatal);
    sysbus_realize( SYS_BUS_DEVICE(&ms->rtc)  , &error_fatal);
    sysbus_realize( SYS_BUS_DEVICE(&ms->i2c)  , &error_fatal);
    sysbus_realize( SYS_BUS_DEVICE(&ms->spi)  , &error_fatal);
    sysbus_realize( SYS_BUS_DEVICE(&ms->hspi) , &error_fatal);
    sysbus_realize( SYS_BUS_DEVICE(&ms->wdev) , &error_fatal);

    /* -drive if=mtd: full SPI flash image, booted by the mask ROM. */
    DriveInfo *dinfo = drive_get(IF_MTD, 0, 0);
    if (dinfo) {
        esp8266_load_flash_drive(ms, blk_by_legacy_dinfo(dinfo));
    }

    /* The lx106 config defines two reset vectors: RESET0 at 0x50000000
     * (unmapped) and RESET1 at 0x40000080 (ROM).  cpu_reset() selects
     * between them via env->static_vectors, so we must call this before
     * the first reset. */
    xtensa_select_static_vectors(&ms->cpu->env, 1);

    qemu_register_reset(esp8266_reset, ms);
    /* Need MMU initialized prior to ELF loading,
     * so that ELF gets loaded into virtual addresses */
    esp8266_reset(ms);

    /* Create the local memories described by the LX106 core config. */
    xtensa_create_memory_regions(&ms->cpu->env.config->instrom, "esp8266.instrom", get_system_memory());
    xtensa_create_memory_regions(&ms->cpu->env.config->instram, "esp8266.instram", get_system_memory());
    xtensa_create_memory_regions(&ms->cpu->env.config->datarom, "esp8266.datarom", get_system_memory());
    xtensa_create_memory_regions(&ms->cpu->env.config->dataram, "esp8266.dataram", get_system_memory());
    xtensa_create_memory_regions(&ms->cpu->env.config->sysrom , "esp8266.sysrom" , get_system_memory());
    xtensa_create_memory_regions(&ms->cpu->env.config->sysram , "esp8266.sysram" , get_system_memory());

    memory_region_add_subregion(get_system_memory(), ESP8266_DPORT_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->dport), 0));

    /* The LX106 core reports an XLMI data RAM at 0x3ff00000 (256 KiB).  The
     * lower 64 KiB of that range collides with the DPORT peripheral, so the
     * remaining gap (0x3ff10000..0x3ff3ffff) is mapped here as RAM.  The SDK
     * firmware accesses it early during startup (e.g. 0x3ff20c00) and stalls
     * with an unaligned/PIF error if it is left unmapped. */
    {
        static MemoryRegion xlmigap;
        memory_region_init_ram(&xlmigap, NULL, "esp8266.xlmi-gap", 0x30000, &error_abort);
        memory_region_add_subregion(get_system_memory(), 0x3ff10000, &xlmigap);
    }

    if (machine->firmware || machine->kernel_filename) {
        error_report("ESP8266: -kernel/-bios is not supported; use "
                     "-drive file=<full flash image>,if=mtd,format=raw");
        exit(1);
    }
    if (!ms->flash_drive) {
        error_report("ESP8266: no flash image; use "
                     "-drive file=<full flash image>,if=mtd,format=raw");
        exit(1);
    }

    /* The mask ROM is proprietary and is not bundled. */
    {
        g_autofree char *rom_filename = qemu_find_file(QEMU_FILE_TYPE_BIOS, ESP8266_ROM_NAME);
        gsize fsize = 0;
        g_autoptr(GError) gerr = NULL;
        g_autofree char *rom_data = NULL;

        if (!rom_filename) {
            error_report("ESP8266 flash image needs the mask ROM '%s'", ESP8266_ROM_NAME);
            exit(1);
        }
        if (!g_file_get_contents(rom_filename, &rom_data, &fsize, &gerr)) {
            error_report("Could not read ESP8266 ROM '%s': %s", rom_filename, gerr->message);
            exit(1);
        }
        if (fsize < ESP8266_ROM_SIZE) {
            error_report("ESP8266 ROM '%s' is too small", rom_filename);
            exit(1);
        }
        rom_add_blob_fixed(ESP8266_ROM_NAME, rom_data, ESP8266_ROM_SIZE, ESP8266_ROM_BASE);
        ms->rom_loaded = true;
        printf("Qemu: ROM loaded: %s\n", ESP8266_ROM_NAME);
    }

    /* UARTs: reuse the ESP32 UART model, register layout matches */
    for (int i = 0; i < 2; ++i) {
        char name[8];
        snprintf(name, sizeof(name), "uart%d", i);
        ms->uart[i] = qdev_new(TYPE_ESP32_UART);
        qdev_prop_set_chr(ms->uart[i], "chardev", serial_hd(i));
        qdev_prop_set_bit(ms->uart[i], "apb-clock", true);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(ms->uart[i]), &error_fatal);
        hwaddr base = (i == 0) ? ESP8266_UART0_BASE : ESP8266_UART1_BASE;
        memory_region_add_subregion(get_system_memory(), base, sysbus_mmio_get_region(SYS_BUS_DEVICE(ms->uart[i]), 0));
        /* ext_irq_inputs[] is indexed by the LX106 extint order (IRQ 0-5,
         * 8, 9, ...). ETS_UART_INUM and ETS_UART1_INUM are both IRQ 5 in the
         * NONOS SDK (ets_sys.h), i.e. extint index 5. */
        sysbus_connect_irq(SYS_BUS_DEVICE(ms->uart[i]), 0, xtensa_get_extints(&ms->cpu->env)[5]);
    }

    /* GPIO */
    DeviceState *gpio = qdev_new(TYPE_ESP8266_GPIO);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(gpio), &error_fatal);
    memory_region_add_subregion(get_system_memory(), ESP8266_GPIO_BASE, sysbus_mmio_get_region(SYS_BUS_DEVICE(gpio), 0));
    /* GPIO interrupt output is extint 4 (ETS_GPIO_INUM). The GPIO model
     * latches edge/level events from the SimulIDE input notification. */
    sysbus_connect_irq(SYS_BUS_DEVICE(gpio), 0,
                       xtensa_get_extints(&ms->cpu->env)[4]);
    ms->gpio = gpio;
    setSimulideGpioHandler(esp8266_simulide_gpio_input);

    /* SPI flash controller: register interface plus an AHB cache window at
     * 0x40200000 that mirrors the flash image. */
    memory_region_add_subregion(get_system_memory(), ESP8266_SPI0_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->spi), 0));
    memory_region_add_subregion(get_system_memory(), ESP8266_IROM_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->spi), 1));

    /* FRC1 is a 23-bit countdown timer; external input 7 maps to IRQ 9.
     * FRC2 is the up-counter with the alarm that drives the SDK's os_timer
     * queue (ETS_FRC2_INUM = IRQ 10, external input 8). */
    DeviceState *frc = qdev_new(TYPE_ESP8266_FRC1);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(frc), &error_fatal);
    sysbus_connect_irq(SYS_BUS_DEVICE(frc), 0, xtensa_get_extints(&ms->cpu->env)[7]);
    sysbus_connect_irq(SYS_BUS_DEVICE(frc), 1, xtensa_get_extints(&ms->cpu->env)[8]);
    /* UART0 occupies 0x60000000..0x600001e3 and does not overlap the FRC
     * block at 0x60000600; the explicit priority is defensive only. */
    memory_region_add_subregion_overlap(get_system_memory(), ESP8266_FRC_BASE, sysbus_mmio_get_region(SYS_BUS_DEVICE(frc), 0), 2);

    /* Peripheral windows touched by the ROM during initialization. */
    /* HSPI (SPI1) master, bridged to the SimulIDE HSPI component. */
    memory_region_add_subregion(get_system_memory(), ESP8266_HSPI_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->hspi), 0));

    memory_region_add_subregion(get_system_memory(), ESP8266_IOMUX_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->iomux), 0));

    memory_region_add_subregion(get_system_memory(), ESP8266_RTC_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->rtc), 0));

    memory_region_add_subregion(get_system_memory(), ESP8266_I2C_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->i2c), 0));

    memory_region_add_subregion(get_system_memory(), ESP8266_WDEV_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->wdev), 0));

    memory_region_add_subregion_overlap(get_system_memory(), ESP8266_WIFI_RF_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->wdev), 1), 1);

    memory_region_add_subregion(get_system_memory(), ESP8266_WIFI_PHY_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&ms->wdev), 2));

    /* Wi-Fi MAC: created only when a "-nic model=esp8266_wifi" is given. */
    for (int i = 0; i < MAX_NICS; i++) {
        NICInfo *nd = &nd_table[i];
        if (nd->used && nd->model && strcmp(nd->model, TYPE_ESP8266_WIFI) == 0) {
            DeviceState *wdev_nic = qdev_new(TYPE_ESP8266_WIFI);
            ms->wifi = ESP8266_WIFI(wdev_nic);
            ms->wifi->ms = ms;
            qdev_set_nic_properties(wdev_nic, nd);
            sysbus_realize_and_unref(SYS_BUS_DEVICE(wdev_nic), &error_fatal);
            break;
        }
    }

    create_unimplemented_device("esp8266.sdio", 0x60000e00, 0x100);

    ms->fw_entry = ESP8266_IRAM_BASE;
    /* The ROM boots the flash image; re-run the full reset so cpu_reset()
     * puts the CPU back into kernel mode (the earlier esp8266_reset() call
     * ran before the ROM was loaded). */
    esp8266_reset(ms);
}

static void esp8266_machine_class_init(ObjectClass *oc, void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);
    mc->desc = "Espressif ESP8266 machine";
    mc->init = esp8266_machine_init;
    mc->max_cpus = 1;
    mc->default_cpus = 1;
    mc->default_ram_size = 0;
    mc->default_cpu_type = TYPE_ESP8266_CPU;
}

static const TypeInfo esp8266_info = {
    .name = TYPE_ESP8266_MACHINE,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(Esp8266MachineState),
    .class_init = esp8266_machine_class_init,
};

static void esp8266_machine_type_init(void)
{
    type_register_static(&esp8266_info);
}

type_init(esp8266_machine_type_init);
