TEMPLATE = lib
CONFIG += staticlib
CONFIG -= qt
QT -= core gui
TARGET = qemu-riscv32-softmmu
CONFIG += object_parallel_to_source
OBJECTS_DIR = obj
MOC_DIR = moc

QMAKE_CFLAGS += -std=gnu11 -O2 -m64 -mcx16 -msse2 \
    -fno-strict-aliasing -fno-common -fwrapv -fPIC \
    -pthread

QMAKE_CFLAGS += -Wno-unused-parameter
QMAKE_CFLAGS += -Wno-sign-compare

QMAKE_CFLAGS += -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE
QMAKE_CFLAGS += -DCONFIG_TARGET=\\\"riscv32-softmmu-config-target.h\\\" -DCONFIG_DEVICES=\\\"riscv32-softmmu-config-devices.h\\\"
DEFINES += \
    COMPILING_PER_TARGET \
    CONFIG_ARM_COMPATIBLE_SEMIHOSTING

INCLUDEPATH += \
    $$PWD/../../src/build/libriscv32-softmmu.a.p \
    $$PWD/../../src/build \
    $$PWD/../../src/build/.. \
    $$PWD/../../src/build/target/riscv \
    $$PWD/../../src/target/riscv \
    $$OUT_PWD/generated \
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
    $$PWD/../../src/hw/riscv/boot.c \
    $$PWD/../../src/hw/riscv/numa.c \
    $$PWD/../../src/hw/riscv/riscv_hart.c \
    $$PWD/../../src/hw/riscv/riscv_simulide_irq.c \
    $$PWD/../../src/hw/riscv/riscv-iommu.c \
    $$PWD/../../src/hw/riscv/riscv-iommu-pci.c \
    $$PWD/../../src/hw/riscv/virt-acpi-build.c \
    $$PWD/../../src/hw/riscv/virt.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_aes.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_ana.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_cache.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_clk.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_ds.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_efuse.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_gp_spi.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_gdma.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_gpio.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_hmac.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_i2c.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_intmatrix.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_jtag.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_rsa.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_rtc_cntl.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_sha.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_spi.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_systimer.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_timg.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_uart.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_xts_aes.c \
    $$PWD/../../src/hw/xtensa/esp32c3/esp32c3_wifi.c \
    $$PWD/../../src/hw/xtensa/esp32/esp32_gpio.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_aes.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_ds.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_efuse.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_gdma.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_hmac.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_rgb.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_rsa.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_sha.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_systimer.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_wifi_net.c \
    $$PWD/../../src/hw/xtensa/esp_common/esp_wifi_packet.c \
    $$PWD/../../src/hw/block/m25p80.c \
    $$PWD/../../src/hw/block/m25p80_sfdp.c \
    $$PWD/../../src/hw/net/opencores_eth.c \
    $$PWD/../../src/hw/ssi/ssi.c \
    $$PWD/../../src/hw/rtc/goldfish_rtc.c \
    $$PWD/../../src/hw/block/virtio-blk-common.c \
    $$PWD/../../src/hw/block/virtio-blk.c \
    $$PWD/../../src/hw/char/virtio-serial-bus.c \
    $$PWD/../../src/hw/hyperv/hv-balloon-stub.c \
    $$PWD/../../src/hw/i386/kvm/xen-stubs.c \
    $$PWD/../../src/hw/intc/riscv_aclint.c \
    $$PWD/../../src/hw/intc/riscv_aplic.c \
    $$PWD/../../src/hw/intc/riscv_imsic.c \
    $$PWD/../../src/hw/intc/sifive_plic.c \
    $$PWD/../../src/hw/net/virtio-net.c \
    $$PWD/../../src/hw/nvram/fw_cfg-acpi.c \
    $$PWD/../../src/hw/scsi/virtio-scsi.c \
    $$PWD/../../src/hw/misc/sifive_test.c \
    $$PWD/../../src/hw/vfio/amd-xgbe.c \
    $$PWD/../../src/hw/vfio/calxeda-xgmac.c \
    $$PWD/../../src/hw/vfio/common.c \
    $$PWD/../../src/hw/vfio/container-base.c \
    $$PWD/../../src/hw/vfio/container.c \
    $$PWD/../../src/hw/vfio/cpr.c \
    $$PWD/../../src/hw/vfio/display.c \
    $$PWD/../../src/hw/vfio/helpers.c \
    $$PWD/../../src/hw/vfio/iommufd.c \
    $$PWD/../../src/hw/vfio/migration.c \
    $$PWD/../../src/hw/vfio/pci-quirks.c \
    $$PWD/../../src/hw/vfio/pci.c \
    $$PWD/../../src/hw/vfio/platform.c \
    $$PWD/../../src/hw/virtio/virtio-balloon-pci.c \
    $$PWD/../../src/hw/virtio/virtio-balloon.c \
    $$PWD/../../src/hw/virtio/virtio-blk-pci.c \
    $$PWD/../../src/hw/virtio/virtio-config-io.c \
    $$PWD/../../src/hw/virtio/virtio-crypto-pci.c \
    $$PWD/../../src/hw/virtio/virtio-input-host-pci.c \
    $$PWD/../../src/hw/virtio/virtio-input-pci.c \
    $$PWD/../../src/hw/virtio/virtio-iommu-pci.c \
    $$PWD/../../src/hw/virtio/virtio-md-pci.c \
    $$PWD/../../src/hw/virtio/virtio-net-pci.c \
    $$PWD/../../src/hw/virtio/virtio-qmp.c \
    $$PWD/../../src/hw/virtio/virtio-rng-pci.c \
    $$PWD/../../src/hw/virtio/virtio-rng.c \
    $$PWD/../../src/hw/virtio/virtio-scsi-pci.c \
    $$PWD/../../src/hw/virtio/virtio-serial-pci.c \
    $$PWD/../../src/hw/virtio/virtio.c \
    $$PWD/../../src/migration/ram.c \
    $$PWD/../../src/migration/target.c \
    $$PWD/../../src/monitor/hmp-cmds-target.c \
    $$PWD/../../src/monitor/hmp-target.c \
    $$PWD/../../src/page-target.c \
    $$PWD/../../src/page-vary-target.c \
    $$PWD/../../src/plugins/api.c \
    $$PWD/../../src/plugins/core.c \
    $$PWD/../../src/plugins/loader.c \
    $$PWD/../../src/semihosting/arm-compat-semi.c \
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
    $$PWD/../../src/target/riscv/arch_dump.c \
    $$PWD/../../src/target/riscv/bitmanip_helper.c \
    $$PWD/../../src/target/riscv/cpu.c \
    $$PWD/../../src/target/riscv/cpu_helper.c \
    $$PWD/../../src/target/riscv/csr.c \
    $$PWD/../../src/target/riscv/esp_cpu.c \
    $$PWD/../../src/target/riscv/crypto_helper.c \
    $$PWD/../../src/target/riscv/debug.c \
    $$PWD/../../src/target/riscv/fpu_helper.c \
    $$PWD/../../src/target/riscv/gdbstub.c \
    $$PWD/../../src/target/riscv/m128_helper.c \
    $$PWD/../../src/target/riscv/machine.c \
    $$PWD/../../src/target/riscv/monitor.c \
    $$PWD/../../src/target/riscv/op_helper.c \
    $$PWD/../../src/target/riscv/pmp.c \
    $$PWD/../../src/target/riscv/pmu.c \
    $$PWD/../../src/target/riscv/riscv-qmp-cmds.c \
    $$PWD/../../src/target/riscv/th_csr.c \
    $$PWD/../../src/target/riscv/time_helper.c \
    $$PWD/../../src/target/riscv/tcg/tcg-cpu.c \
    $$PWD/../../src/target/riscv/translate.c \
    $$PWD/../../src/target/riscv/vector_helper.c \
    $$PWD/../../src/target/riscv/vector_internals.c \
    $$PWD/../../src/target/riscv/vcrypto_helper.c \
    $$PWD/../../src/target/riscv/zce_helper.c \
    $$PWD/../../src/disas/riscv.c \
    $$PWD/../../src/disas/riscv-xthead.c \
    $$PWD/../../src/disas/riscv-xventana.c \
    $$PWD/../../src/trace/control-target.c

RISCV_DECODE_DIR = $$OUT_PWD/generated
riscv_decoders.target = $$RISCV_DECODE_DIR/.riscv-decoders
riscv_decoders.depends = \
    $$PWD/../../src/target/riscv/insn16.decode \
    $$PWD/../../src/target/riscv/insn32.decode \
    $$PWD/../../src/target/riscv/xthead.decode \
    $$PWD/../../src/target/riscv/XVentanaCondOps.decode \
    $$PWD/../../src/scripts/decodetree.py
riscv_decoders.commands = $$QMAKE_MKDIR $$RISCV_DECODE_DIR && \
    python3 $$PWD/../../src/scripts/decodetree.py --static-decode=decode_insn16 --insnwidth=16 $$PWD/../../src/target/riscv/insn16.decode > $$RISCV_DECODE_DIR/decode-insn16.c.inc && \
    python3 $$PWD/../../src/scripts/decodetree.py --static-decode=decode_insn32 $$PWD/../../src/target/riscv/insn32.decode > $$RISCV_DECODE_DIR/decode-insn32.c.inc && \
    python3 $$PWD/../../src/scripts/decodetree.py --static-decode=decode_xthead $$PWD/../../src/target/riscv/xthead.decode > $$RISCV_DECODE_DIR/decode-xthead.c.inc && \
    python3 $$PWD/../../src/scripts/decodetree.py --static-decode=decode_XVentanaCodeOps $$PWD/../../src/target/riscv/XVentanaCondOps.decode > $$RISCV_DECODE_DIR/decode-XVentanaCondOps.c.inc && \
    touch $$RISCV_DECODE_DIR/.riscv-decoders
QMAKE_EXTRA_TARGETS += riscv_decoders
PRE_TARGETDEPS += $$RISCV_DECODE_DIR/.riscv-decoders

RISCV_GDB_XML = $$RISCV_DECODE_DIR/riscv32-softmmu-gdbstub-xml.c
SOURCES += $$RISCV_GDB_XML
riscv_gdb_xml.target = $$RISCV_GDB_XML
riscv_gdb_xml.depends = \
    $$PWD/../../src/scripts/feature_to_c.py \
    $$PWD/../../src/gdb-xml/riscv-32bit-cpu.xml \
    $$PWD/../../src/gdb-xml/riscv-32bit-fpu.xml \
    $$PWD/../../src/gdb-xml/riscv-64bit-fpu.xml \
    $$PWD/../../src/gdb-xml/riscv-32bit-virtual.xml
riscv_gdb_xml.commands = $$QMAKE_MKDIR $$RISCV_DECODE_DIR && \
    python3 $$PWD/../../src/scripts/feature_to_c.py \
    $$PWD/../../src/gdb-xml/riscv-32bit-cpu.xml \
    $$PWD/../../src/gdb-xml/riscv-32bit-fpu.xml \
    $$PWD/../../src/gdb-xml/riscv-64bit-fpu.xml \
    $$PWD/../../src/gdb-xml/riscv-32bit-virtual.xml > $$RISCV_GDB_XML
QMAKE_EXTRA_TARGETS += riscv_gdb_xml
PRE_TARGETDEPS += $$RISCV_GDB_XML

HEADERS = $$files($$PWD/../../src/*.h, true)
HEADERS += \
    $$PWD/../../src/build/riscv32-softmmu-config-target.h \
    $$PWD/../../src/build/riscv32-softmmu-config-devices.h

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
