TEMPLATE = lib
CONFIG += staticlib
CONFIG -= qt
QT -= core gui
TARGET = qemu-xtensa-softmmu
CONFIG += object_parallel_to_source
OBJECTS_DIR = obj
MOC_DIR = moc

QMAKE_CFLAGS += -std=gnu11 -O2 -m64 -mcx16 -msse2 \
    -fno-strict-aliasing -fno-common -fwrapv -fPIC \
    -pthread

QMAKE_CFLAGS += -Wno-unused-parameter
QMAKE_CFLAGS += -Wno-sign-compare

QMAKE_CFLAGS += -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE
QMAKE_CFLAGS += -DCONFIG_TARGET=\\\"xtensa-softmmu-config-target.h\\\" -DCONFIG_DEVICES=\\\"xtensa-softmmu-config-devices.h\\\"
DEFINES += \
    COMPILING_PER_TARGET

contains(CONFIG, esp32_spi_debug) {
    DEFINES += ESP32_SPI_DEBUG
}

INCLUDEPATH += \
    $$PWD/../../src/build \
    $$PWD/../../src/build/.. \
    $$PWD/../../src/build/target/xtensa \
    $$PWD/../../src/target/xtensa \
    $$PWD/../../src/build/subprojects/dtc/libfdt \
    $$PWD/../../src/subprojects/dtc/libfdt \
    $$PWD/../../src/build/qapi \
    $$PWD/../../src/build/trace \
    $$PWD/../../src/build/ui \
    $$PWD/../../src/build/ui/shader \
    $$PWD/../../src/. \
    $$PWD/../../src/include \
    $$PWD/../../src/host/include/x86_64 \
    $$PWD/../../src/host/include/generic \
    $$PWD/../../src/tcg/i386

SOURCES += \
    $$PWD/../../src/accel/accel-target.c \
    $$PWD/../../src/accel/qtest/qtest.c \
    $$PWD/../../src/accel/stubs/kvm-stub.c \
    $$PWD/../../src/accel/stubs/xen-stub.c \
    $$PWD/../../src/accel/tcg/cpu-exec.c \
    $$PWD/../../src/accel/tcg/cputlb.c \
    $$PWD/../../src/accel/tcg/plugin-gen.c \
    $$PWD/../../src/accel/tcg/tb-maint.c \
    $$PWD/../../src/accel/tcg/tcg-accel-ops-icount.c \
    $$PWD/../../src/accel/tcg/tcg-accel-ops-mttcg.c \
    $$PWD/../../src/accel/tcg/tcg-accel-ops-rr.c \
    $$PWD/../../src/accel/tcg/tcg-accel-ops.c \
    $$PWD/../../src/accel/tcg/tcg-all.c \
    $$PWD/../../src/accel/tcg/tcg-runtime-gvec.c \
    $$PWD/../../src/accel/tcg/tcg-runtime.c \
    $$PWD/../../src/accel/tcg/translate-all.c \
    $$PWD/../../src/accel/tcg/translator.c \
    $$PWD/../../src/accel/tcg/watchpoint.c \
    $$PWD/../../src/build/qapi/qapi-commands-machine-target.c \
    $$PWD/../../src/build/qapi/qapi-commands-misc-target.c \
    $$PWD/../../src/build/qapi/qapi-commands.c \
    $$PWD/../../src/build/qapi/qapi-emit-events.c \
    $$PWD/../../src/build/qapi/qapi-events-machine-target.c \
    $$PWD/../../src/build/qapi/qapi-events-misc-target.c \
    $$PWD/../../src/build/qapi/qapi-events.c \
    $$PWD/../../src/build/qapi/qapi-init-commands.c \
    $$PWD/../../src/build/qapi/qapi-introspect.c \
    $$PWD/../../src/build/qapi/qapi-types-machine-target.c \
    $$PWD/../../src/build/qapi/qapi-types-misc-target.c \
    $$PWD/../../src/build/qapi/qapi-types.c \
    $$PWD/../../src/build/qapi/qapi-visit-machine-target.c \
    $$PWD/../../src/build/qapi/qapi-visit-misc-target.c \
    $$PWD/../../src/build/qapi/qapi-visit.c \
    $$PWD/../../src/cpu-target.c \
    $$PWD/../../src/dump/win_dump.c \
    $$PWD/../../src/fpu/softfloat.c \
    $$PWD/../../src/hw/block/virtio-blk-common.c \
    $$PWD/../../src/hw/block/virtio-blk.c \
    $$PWD/../../src/hw/char/virtio-serial-bus.c \
    $$PWD/../../src/hw/hyperv/hv-balloon-stub.c \
    $$PWD/../../src/hw/i386/kvm/xen-stubs.c \
    $$PWD/../../src/hw/net/virtio-net.c \
    $$PWD/../../src/hw/scsi/virtio-scsi.c \
    $$PWD/../../src/hw/vfio/common.c \
    $$PWD/../../src/hw/vfio/container-base.c \
    $$PWD/../../src/hw/vfio/container.c \
    $$PWD/../../src/hw/vfio/cpr.c \
    $$PWD/../../src/hw/vfio/display.c \
    $$PWD/../../src/hw/vfio/helpers.c \
    $$PWD/../../src/hw/vfio/migration.c \
    $$PWD/../../src/hw/vfio/pci-quirks.c \
    $$PWD/../../src/hw/vfio/pci.c \
    $$PWD/../../src/hw/virtio/virtio-balloon-pci.c \
    $$PWD/../../src/hw/virtio/virtio-balloon.c \
    $$PWD/../../src/hw/virtio/virtio-blk-pci.c \
    $$PWD/../../src/hw/virtio/virtio-config-io.c \
    $$PWD/../../src/hw/virtio/virtio-crypto-pci.c \
    $$PWD/../../src/hw/virtio/virtio-input-host-pci.c \
    $$PWD/../../src/hw/virtio/virtio-input-pci.c \
    $$PWD/../../src/hw/virtio/virtio-iommu-pci.c \
    $$PWD/../../src/hw/virtio/virtio-net-pci.c \
    $$PWD/../../src/hw/virtio/virtio-qmp.c \
    $$PWD/../../src/hw/virtio/virtio-rng-pci.c \
    $$PWD/../../src/hw/virtio/virtio-rng.c \
    $$PWD/../../src/hw/virtio/virtio-scsi-pci.c \
    $$PWD/../../src/hw/virtio/virtio-serial-pci.c \
    $$PWD/../../src/hw/virtio/virtio.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_intc.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_clk.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_intc.c \
    $$PWD/../../src/hw/xtensa/mx_pic.c \
    $$PWD/../../src/hw/xtensa/pic_cpu.c \
    $$PWD/../../src/hw/xtensa/sim.c \
    $$PWD/../../src/hw/xtensa/virt.c \
    $$PWD/../../src/hw/xtensa/xtensa_memory.c \
    $$PWD/../../src/hw/xtensa/xtfpga.c \
    $$PWD/../../src/hw/xtensa/esp8266/esp8266.c \
    # ESP32 MCU devices (MCU-specific files live in this per-target lib)
    $$PWD/../../src/hw/xtensa/esp32/esp32_uart.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_gpio.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_i2c.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_i2c.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_spi.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_rmt.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_frc_timer.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_timg.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_efuse.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_fe.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_aes.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_ana.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_crosscore_int.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_dport.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_flash_enc.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_iomux.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_ledc.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_phya.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_rng.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_rsa.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_rtc_cntl.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_sens.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_sha.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_wifi.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_wifi_net.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_wifi_packet.c \
    # ESP32-S3 MCU devices
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_uart.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_gdma.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_gpio.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_i2c.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_spi.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_gp_spi.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_systimer.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_wifi.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_efuse.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_aes.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_cache.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_ds.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_hmac.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_pms.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_rng.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_rsa.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_rtc_cntl.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_sha.c \
    $$PWD/../../src/hw/xtensa/esp32s3/esp32s3_xts_aes.c \
    # ESP32-C3 helpers reused by the S3 build
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_jtag.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_timg.c \
    # ESP8266 MCU devices
    $$PWD/../../src/hw/xtensa/esp8266/esp8266_gpio.c \
    $$PWD/../../src/hw/xtensa/esp8266/esp8266_frc1.c \
    $$PWD/../../src/hw/xtensa/esp8266/esp8266_iomux.c \
    $$PWD/../../src/hw/xtensa/esp8266/esp8266_rtc.c \
    $$PWD/../../src/hw/xtensa/esp8266/esp8266_i2c.c \
    $$PWD/../../src/hw/xtensa/esp8266/esp8266_dport.c \
    $$PWD/../../src/hw/xtensa/esp8266/esp8266_spi.c \
    $$PWD/../../src/hw/xtensa/esp8266/esp8266_hspi.c \
    $$PWD/../../src/hw/xtensa/esp8266/esp8266_wifi.c \
    $$PWD/../../src/migration/ram.c \
    $$PWD/../../src/migration/target.c \
    $$PWD/../../src/monitor/hmp-cmds-target.c \
    $$PWD/../../src/monitor/hmp-target.c \
    $$PWD/../../src/page-target.c \
    $$PWD/../../src/page-vary-target.c \
    $$PWD/../../src/plugins/api.c \
    $$PWD/../../src/plugins/core.c \
    $$PWD/../../src/plugins/loader.c \
    $$PWD/../../src/semihosting/config.c \
    $$PWD/../../src/semihosting/console.c \
    $$PWD/../../src/semihosting/guestfd.c \
    $$PWD/../../src/semihosting/syscalls.c \
    $$PWD/../../src/semihosting/uaccess.c \
    $$PWD/../../src/system/arch_init.c \
    $$PWD/../../src/system/ioport.c \
    $$PWD/../../src/system/memory.c \
    $$PWD/../../src/system/physmem.c \
    $$PWD/../../src/system/watchpoint.c \
    $$PWD/../../src/target/xtensa/core-dc232b.c \
    $$PWD/../../src/target/xtensa/core-dc233c.c \
    $$PWD/../../src/target/xtensa/core-de212.c \
    $$PWD/../../src/target/xtensa/core-de233_fpu.c \
    $$PWD/../../src/target/xtensa/core-dsp3400.c \
    $$PWD/../../src/target/xtensa/core-esp32.c \
    $$PWD/../../src/target/xtensa/core-esp32s3.c \
    $$PWD/../../src/target/xtensa/core-fsf.c \
    $$PWD/../../src/target/xtensa/core-lx106.c \
    $$PWD/../../src/target/xtensa/core-sample_controller.c \
    $$PWD/../../src/target/xtensa/core-test_kc705_be.c \
    $$PWD/../../src/target/xtensa/core-test_mmuhifi_c3.c \
    $$PWD/../../src/target/xtensa/cpu.c \
    $$PWD/../../src/target/xtensa/dbg_helper.c \
    $$PWD/../../src/target/xtensa/exc_helper.c \
    $$PWD/../../src/target/xtensa/fpu_helper.c \
    $$PWD/../../src/target/xtensa/gdbstub.c \
    $$PWD/../../src/target/xtensa/helper.c \
    $$PWD/../../src/target/xtensa/mmu_helper.c \
    $$PWD/../../src/target/xtensa/monitor.c \
    $$PWD/../../src/target/xtensa/op_helper.c \
    $$PWD/../../src/target/xtensa/translate.c \
    $$PWD/../../src/target/xtensa/translate_tie_esp32s3.c \
    $$PWD/../../src/target/xtensa/win_helper.c \
    $$PWD/../../src/target/xtensa/xtensa-isa.c \
    $$PWD/../../src/target/xtensa/xtensa-semi.c \
    $$PWD/../../src/trace/control-target.c

HEADERS = $$files($$PWD/../../src/*.h, true)

include(../../qemu_host.pri)

win32 {
    SOURCES -= $$PWD/../../src/hw/vfio/amd-xgbe.c
    SOURCES -= $$PWD/../../src/hw/vfio/calxeda-xgmac.c
    SOURCES -= $$PWD/../../src/hw/vfio/common.c
    SOURCES -= $$PWD/../../src/hw/vfio/container-base.c
    SOURCES -= $$PWD/../../src/hw/vfio/container.c
    SOURCES -= $$PWD/../../src/hw/vfio/cpr.c
    SOURCES -= $$PWD/../../src/hw/vfio/display.c
    SOURCES -= $$PWD/../../src/hw/vfio/helpers.c
    SOURCES -= $$PWD/../../src/hw/vfio/iommufd.c
    SOURCES -= $$PWD/../../src/hw/vfio/migration.c
    SOURCES -= $$PWD/../../src/hw/vfio/pci-quirks.c
    SOURCES -= $$PWD/../../src/hw/vfio/pci.c
    SOURCES -= $$PWD/../../src/hw/vfio/platform.c
    SOURCES -= $$PWD/../../src/hw/virtio/virtio-input-host-pci.c
}
