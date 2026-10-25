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

static Esp8266MachineState *esp8266_active_machine;

static void esp8266_simulide_interrupt(void)
{
    if( !m_arena || !m_arena->irqNumber || !esp8266_active_machine ) return;

    uint8_t irq_number = m_arena->irqNumber;
    uint64_t irq_level = m_arena->irqLevel;
    m_arena->irqNumber = 0;

    /* SimulIDE encodes UART RX bytes in bits 8-15 and marks them with bit 5. */
    if( irq_number == 34 ) {
        uart_set_interrupt(ESP32_UART(esp8266_active_machine->uart[0]), irq_level);
    } else if( irq_number == 35 ) {
        uart_set_interrupt(ESP32_UART(esp8266_active_machine->uart[1]), irq_level);
    } else {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "esp8266: unsupported SimulIDE interrupt %u\n",
                      irq_number);
    }
}

/* The user application is loaded at the start of the IRAM, there is
 * no boot ROM in the machine. */
#define ESP8266_IRAM_BASE   0x40000000
#define ESP8266_RAW_MAX     0x100000
#define ESP8266_IROM_BASE   0x40200000
#define ESP8266_IROM_SIZE   0x100000
#define ESP8266_ROM_BASE    0x40000000
#define ESP8266_ROM_SIZE    0x10000
#define ESP8266_ROM_NAME    "esp8266.rom"
#define ESP8266_CALL_USER_ROM_NAME "esp8266-call-user.rom"

#define ESP8266_UART0_BASE  0x60000000
#define ESP8266_UART1_BASE  0x60000f00

#define ESP8266_GPIO_BASE   0x60000300
#define ESP8266_FRC_BASE    0x60000600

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

    if (ms->rom_loaded) {
        /* Boot ROM is present: cpu_reset() already set PC to the
         * ROM reset vector (VECBASE + 0x80).  The ROM will initialise
         * DRAM and peripherals, read the firmware entry from the GPIO
         * cheat, then jump into user code. */
        return;
    }
    /* No boot ROM: jump straight into the user firmware. */
    ms->cpu->env.sregs[PS] = PS_UM;
    ms->cpu->env.regs[1] = 0x3ffffff0;
    ms->cpu->env.pc = ms->fw_entry;
}

static bool esp8266_load_image(const uint8_t *image, size_t image_size,
                                AddressSpace *as, uint64_t *entry,
                                uint8_t *flash_image)
{
    if (image_size < 8 || image[0] != 0xe9) {
        return false;
    }

    /* Arduino's combined image stores the application E9 image at the next
     * flash sector after eboot. With no boot ROM, load and enter that image
     * directly instead of trying to execute eboot without a ROM stack. */
    size_t header_offset = 0;
    if (image_size > 0x1008 && image[0x1000] == 0xe9) {
        header_offset = 0x1000;
    }

    uint8_t segment_count = image[header_offset + 1];
    if (!segment_count || segment_count > 16) {
        error_report("Invalid ESP8266 image segment count %u", segment_count);
        exit(1);
    }

    *entry = ldl_le_p(image + header_offset + 4);

    /* ESP8266 flash cache maps flash offset N at 0x40200000 + N. Arduino
     * images contain eboot at offset zero and the application at 0x1000;
     * only the RAM segments are described by the first E9 header. The whole
     * image is copied into the SPI controller's AHB cache window so the ROM
     * bootloader (and the running firmware) can read it back via 0x40200000
     * or through SPI command-mode reads. */
    if (flash_image) {
        size_t mapped_size = MIN(image_size, (size_t)ESP8266_MAX_FLASH_SZ);
        memcpy(flash_image, image, mapped_size);
    }

    size_t offset = header_offset + 8;
    for (unsigned i = 0; i < segment_count; ++i) {
        if (offset + 8 > image_size) {
            error_report("Truncated ESP8266 image segment header");
            exit(1);
        }

        uint32_t address = ldl_le_p(image + offset);
        uint32_t length = ldl_le_p(image + offset + 4);
        offset += 8;
        if (length > 16 * MiB || offset + length > image_size) {
            error_report("Invalid ESP8266 image segment %u length %u", i, length);
            exit(1);
        }

        if (address < ESP8266_IROM_BASE ||
            address >= ESP8266_IROM_BASE + ESP8266_IROM_SIZE) {
            char *name = g_strdup_printf("esp8266.segment.%u", i);
            rom_add_blob_fixed_as(name, image + offset, length, address, as);
            g_free(name);
        }
        offset += length;
    }
    return true;
}

static void esp8266_machine_init(MachineState *machine)
{
    Esp8266MachineState *ms = ESP8266_MACHINE(machine);

    ms->cpu = XTENSA_CPU(cpu_create(machine->cpu_type));
    ms->cpu->env.sregs[PRID] = 0;
    ms->fw_entry = ESP8266_IRAM_BASE;
    esp8266_active_machine = ms;
    setSimulideInterruptHandler(esp8266_simulide_interrupt);
    updtCpuFreqHz(80000000);

    /* Peripheral devices are created and realized before the first
     * esp8266_reset() below: their instance_init builds the MMIO regions,
     * timers and backing stores that the reset helpers touch. Address
     * mapping happens later, next to the other window mappings. */
    object_initialize_child(OBJECT(machine), "dport", &ms->dport,
                            TYPE_ESP8266_DPORT);
    object_initialize_child(OBJECT(machine), "iomux", &ms->iomux,
                            TYPE_ESP8266_IOMUX);
    object_initialize_child(OBJECT(machine), "rtc", &ms->rtc,
                            TYPE_ESP8266_RTC);
    object_initialize_child(OBJECT(machine), "i2c", &ms->i2c,
                            TYPE_ESP8266_I2C);
    object_initialize_child(OBJECT(machine), "spi", &ms->spi,
                            TYPE_ESP8266_SPI);
    object_initialize_child(OBJECT(machine), "wdev", &ms->wdev,
                            TYPE_ESP8266_WDEV);
    ms->wdev.ms = ms;
    sysbus_realize(SYS_BUS_DEVICE(&ms->dport), &error_fatal);
    sysbus_realize(SYS_BUS_DEVICE(&ms->iomux), &error_fatal);
    sysbus_realize(SYS_BUS_DEVICE(&ms->rtc), &error_fatal);
    sysbus_realize(SYS_BUS_DEVICE(&ms->i2c), &error_fatal);
    sysbus_realize(SYS_BUS_DEVICE(&ms->spi), &error_fatal);
    sysbus_realize(SYS_BUS_DEVICE(&ms->wdev), &error_fatal);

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

    bool have_fw = machine->firmware || machine->kernel_filename;
    const char *fw_path = have_fw
        ? (machine->firmware ? machine->firmware : machine->kernel_filename)
        : NULL;

    /* E9 images (the Arduino/SDK combined flash layout) rely on the ROM's
     * chip/DRAM initialisation and are entered through the "call-user" ROM
     * handoff.  Raw flat blobs and ELF images are self-contained and must be
     * entered directly (the original behaviour); otherwise a short example
     * such as blink.bin would be overwritten by the ROM at 0x40000000 and
     * never run. */
    bool is_e9 = false;
    if (fw_path) {
        g_autofree char *fw_buf = NULL;
        gsize fw_len = 0;
        if (g_file_get_contents(fw_path, &fw_buf, &fw_len, NULL)
            && fw_len >= 8 && (uint8_t)fw_buf[0] == 0xe9) {
            is_e9 = true;
        }
    }

    /* The mask ROM is proprietary and is therefore not bundled. When an E9
     * user firmware image is supplied, load the "call-user" variant of the
     * ROM: it performs the same chip initialisation but then reads the
     * firmware entry from the GPIO cheat register (offset 0x80, served by the
     * SimulIDE bridge) and jumps straight into user code, bypassing the
     * on-flash bootloader chain (which is not modelled).  Self-contained
     * firmware remains supported without it. */
    if (have_fw && is_e9) {
        const char *rom_name = ESP8266_CALL_USER_ROM_NAME;
        g_autofree char *rom_filename = qemu_find_file(QEMU_FILE_TYPE_BIOS, rom_name);
        if (!rom_filename) {
            rom_name = ESP8266_ROM_NAME;
            rom_filename = qemu_find_file(QEMU_FILE_TYPE_BIOS, rom_name);
        }
        if (rom_filename) {
            gsize fsize = 0;
            g_autoptr(GError) gerr = NULL;
            g_autofree char *rom_data = NULL;

            if (!g_file_get_contents(rom_filename, &rom_data, &fsize, &gerr)) {
                error_report("Could not read ESP8266 ROM '%s': %s", rom_filename, gerr->message);
                exit(1);
            }
            if (fsize < ESP8266_ROM_SIZE) {
                error_report("ESP8266 ROM '%s' is too small", rom_filename);
                exit(1);
            }

            rom_add_blob_fixed(rom_name, rom_data, ESP8266_ROM_SIZE, ESP8266_ROM_BASE);
            ms->rom_loaded = true;
            printf("Qemu: ROM loaded: %s\n", rom_name );
        }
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
    /* GPIO interrupt output is extint 4 (ETS_GPIO_INUM). Input-change
     * detection and the pin-config registers are still TODO. */
    sysbus_connect_irq(SYS_BUS_DEVICE(gpio), 0,
                       xtensa_get_extints(&ms->cpu->env)[4]);
    ms->gpio = gpio;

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

    uint64_t entry = ESP8266_IRAM_BASE;

    /* Firmware may be an ELF, an Espressif 0xe9 image, or a self-contained
     * flat IRAM blob. */
    if (machine->firmware || machine->kernel_filename) {
        const char *fw = machine->firmware ? machine->firmware
                                           : machine->kernel_filename;
        int size = load_elf(fw, NULL, translate_phys_addr, ms->cpu,
                            &entry, NULL, NULL, NULL, 0 /* little-endian */,
                            EM_XTENSA, 0, 0);
        if (size < 0) {
            g_autofree char *image = NULL;
            gsize image_size = 0;
            g_autoptr(GError) error = NULL;
            if (!g_file_get_contents(fw, &image, &image_size, &error)) {
                error_report("Error: could not read firmware '%s': %s", fw,
                             error->message);
                exit(1);
            }
            if (!esp8266_load_image((uint8_t *)image, image_size,
                                    CPU(ms->cpu)->as, &entry,
                                    ms->spi.flash_image)) {
                if (image_size > ESP8266_RAW_MAX) {
                    error_report("Error: firmware image (%zu bytes) larger "
                                 "than IRAM (%d bytes)", image_size,
                                 ESP8266_RAW_MAX);
                    exit(1);
                }
                rom_add_blob_fixed_as("esp8266.raw", image, image_size,
                                      ESP8266_IRAM_BASE, CPU(ms->cpu)->as);
                entry = ESP8266_IRAM_BASE;
            }
        }
    } else {
        error_report("Error: no firmware specified, use -bios <fw>");
        exit(1);
    }

    ms->fw_entry = entry;
    if (ms->rom_loaded) {
        Esp8266GpioState *gs = ESP8266_GPIO(ms->gpio);
        gs->user_entry = entry;
        /* ROM bootloader will initialise DRAM and peripherals, then
         * read the firmware entry from the GPIO cheat at offset 0x80.
         * Re-run the full reset so that cpu_reset() puts the CPU back
         * into kernel mode (the earlier esp8266_reset() call set
         * PS=PS_UM before the ROM was loaded). */
        esp8266_reset(ms);
    } else {
        ms->cpu->env.pc = entry;
    }
    qemu_log("esp8266: loaded firmware, entry point 0x%08" PRIx64 "\n", entry);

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
