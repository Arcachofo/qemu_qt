TEMPLATE = subdirs
CONFIG += ordered
SUBDIRS += \
    libs/gdb_system \
    libs/authz \
    libs/block \
    libs/blockdev \
    libs/chardev \
    libs/common \
    libs/common-riscv \
    libs/crypto \
    libs/event-loop-base \
    libs/hwcore \
    libs/io \
    libs/migration \
    libs/qemu-arm-softmmu \
    libs/qemuutil \
    libs/qmp \
    libs/qom \
    libs/libfdt \
    libs/tcg_system \
    app-arm \
    libs/common-xtensa \
    libs/qemu-xtensa-softmmu \
    app-xtensa \
    libs/qemu-riscv32-softmmu \
    app-riscv32 \
    libs/qemu-riscv64-softmmu \
    app-riscv64

