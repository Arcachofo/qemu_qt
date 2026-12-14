TEMPLATE = lib
CONFIG += staticlib
CONFIG -= qt
QT -= core gui
TARGET = qemu-arm-softmmu
CONFIG += object_parallel_to_source
OBJECTS_DIR = obj
MOC_DIR = moc

QMAKE_CFLAGS += -std=gnu11 -O2 -m64 -mcx16 -msse2 \
    -fno-strict-aliasing -fno-common -fwrapv -fPIC \
    -pthread

QMAKE_CFLAGS += -Wno-unused-parameter
QMAKE_CFLAGS += -Wno-sign-compare

QMAKE_CFLAGS += -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE
QMAKE_CFLAGS += -DCONFIG_TARGET=\\\"arm-softmmu-config-target.h\\\" -DCONFIG_DEVICES=\\\"arm-softmmu-config-devices.h\\\"
DEFINES += \
    COMPILING_PER_TARGET

INCLUDEPATH += \
    $$PWD/../../src/build/libqemu-arm-softmmu.a.p \
    $$PWD/../../src/build \
    $$PWD/../../src/build/.. \
    $$PWD/../../src/build/target/arm \
    $$PWD/../../src/target/arm \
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
    $$PWD/../../src/build/arm-softmmu-gdbstub-xml.c \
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
    $$PWD/../../src/hw/arm/armv7m.c \
    $$PWD/../../src/hw/arm/boot.c \
    $$PWD/../../src/hw/arm/smmuv3.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32f10xx.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_gpio.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_afio.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_exti.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_uart.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_dma.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_adc.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_dac.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_rtc.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_iwdg.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_crc.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_i2c.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_spi.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_timer.c \
    $$PWD/../../src/hw/arm/stm32_common/stm32_clktree.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_flash.c \
    $$PWD/../../src/hw/arm/stm32f10xx/stm32_rcc.c \
    $$PWD/../../src/hw/arm/virt-acpi-build.c \
    $$PWD/../../src/hw/arm/virt.c \
    $$PWD/../../src/hw/block/virtio-blk-common.c \
    $$PWD/../../src/hw/block/virtio-blk.c \
    $$PWD/../../src/hw/char/virtio-serial-bus.c \
    $$PWD/../../src/hw/hyperv/hv-balloon-stub.c \
    $$PWD/../../src/hw/i386/kvm/xen-stubs.c \
    $$PWD/../../src/hw/intc/arm_gicv3_cpuif.c \
    $$PWD/../../src/hw/intc/arm_gicv3_cpuif_common.c \
    $$PWD/../../src/hw/intc/armv7m_nvic.c \
    $$PWD/../../src/hw/net/virtio-net.c \
    $$PWD/../../src/hw/nvram/fw_cfg-acpi.c \
    $$PWD/../../src/hw/scsi/virtio-scsi.c \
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
    $$PWD/../../src/hw/virtio/virtio-mem-pci.c \
    $$PWD/../../src/hw/virtio/virtio-mem.c \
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
    $$PWD/../../src/target/arm/arch_dump.c \
    $$PWD/../../src/target/arm/arm-powerctl.c \
    $$PWD/../../src/target/arm/arm-qmp-cmds.c \
    $$PWD/../../src/target/arm/cortex-regs.c \
    $$PWD/../../src/target/arm/cpu.c \
    $$PWD/../../src/target/arm/debug_helper.c \
    $$PWD/../../src/target/arm/gdbstub.c \
    $$PWD/../../src/target/arm/helper.c \
    $$PWD/../../src/target/arm/kvm-stub.c \
    $$PWD/../../src/target/arm/machine.c \
    $$PWD/../../src/target/arm/ptw.c \
    $$PWD/../../src/target/arm/tcg/cpu-v7m.c \
    $$PWD/../../src/target/arm/tcg/cpu32.c \
    $$PWD/../../src/target/arm/tcg/crypto_helper.c \
    $$PWD/../../src/target/arm/tcg/gengvec.c \
    $$PWD/../../src/target/arm/tcg/hflags.c \
    $$PWD/../../src/target/arm/tcg/iwmmxt_helper.c \
    $$PWD/../../src/target/arm/tcg/m_helper.c \
    $$PWD/../../src/target/arm/tcg/mve_helper.c \
    $$PWD/../../src/target/arm/tcg/neon_helper.c \
    $$PWD/../../src/target/arm/tcg/op_helper.c \
    $$PWD/../../src/target/arm/tcg/psci.c \
    $$PWD/../../src/target/arm/tcg/tlb_helper.c \
    $$PWD/../../src/target/arm/tcg/translate-m-nocp.c \
    $$PWD/../../src/target/arm/tcg/translate-mve.c \
    $$PWD/../../src/target/arm/tcg/translate-neon.c \
    $$PWD/../../src/target/arm/tcg/translate-vfp.c \
    $$PWD/../../src/target/arm/tcg/translate.c \
    $$PWD/../../src/target/arm/tcg/vec_helper.c \
    $$PWD/../../src/target/arm/vfp_helper.c \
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
