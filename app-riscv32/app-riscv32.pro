TEMPLATE = app
TARGET = qemu-system-riscv32
CONFIG += console
CONFIG -= app_bundle
QT -= core gui
CONFIG -= qt
QMAKE_LINK = $$QMAKE_LINK_C
CONFIG += object_parallel_to_source
OBJECTS_DIR = obj
MOC_DIR = moc

QMAKE_CFLAGS += -std=gnu11 -O2 -m64 -mcx16 -msse2 \
    -fno-strict-aliasing -fno-common -fwrapv -fPIC \
    -pthread -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE

QMAKE_CFLAGS += -Wno-unused-parameter
QMAKE_CFLAGS += -Wno-sign-compare

QMAKE_CFLAGS += -DCONFIG_TARGET=\\\"riscv32-softmmu-config-target.h\\\" -DCONFIG_DEVICES=\\\"riscv32-softmmu-config-devices.h\\\"
DEFINES += \
    COMPILING_PER_TARGET

INCLUDEPATH += \
    $$PWD/../src/build/qemu-system-arm.p \
    $$PWD/../src/build \
    $$PWD/../src/build/.. \
    $$PWD/../src/build/subprojects/dtc/libfdt \
    $$PWD/../src/subprojects/dtc/libfdt \
    $$PWD/../src/build/qapi \
    $$PWD/../src/build/trace \
    $$PWD/../src/build/ui \
    $$PWD/../src/build/ui/shader \
    $$PWD/../src/. \
    $$PWD/../src/include \
    $$PWD/../src/host/include/x86_64 \
    $$PWD/../src/host/include/generic \
    $$PWD/../src/tcg/i386

SOURCES += \
    $$PWD/../src/system/main.c

HEADERS = $$files($$PWD/../src/*.h, true)

include(../qemu_host.pri)

# link all static libs (meson uses --start-group, mirror that):
unix: QMAKE_LFLAGS += -fno-pie -no-pie
QMAKE_LFLAGS += -pthread
LIBS += -Wl,--start-group
# NOTE: every lib EXCEPT qemuutil is whole-archive: this mirrors meson,
# which links the same objects directly, so all QOM type_init constructors
# (e.g. vmstate-if) are present. qemuutil stays a regular archive so its
# stub members are pulled on demand only (else: multiple definition).
LIBS += -Wl,--whole-archive
LIBS += -L$$OUT_PWD/../libs/authz$$QEMU_LIB_SUFFIX -lauthz
LIBS += -L$$OUT_PWD/../libs/block$$QEMU_LIB_SUFFIX -lblock
LIBS += -L$$OUT_PWD/../libs/blockdev$$QEMU_LIB_SUFFIX -lblockdev
LIBS += -L$$OUT_PWD/../libs/chardev$$QEMU_LIB_SUFFIX -lchardev
LIBS += -L$$OUT_PWD/../libs/common-riscv$$QEMU_LIB_SUFFIX -lcommon-riscv
LIBS += -L$$OUT_PWD/../libs/crypto$$QEMU_LIB_SUFFIX -lcrypto
LIBS += -L$$OUT_PWD/../libs/event-loop-base$$QEMU_LIB_SUFFIX -levent-loop-base
LIBS += -L$$OUT_PWD/../libs/gdb_system$$QEMU_LIB_SUFFIX -lgdb_system
LIBS += -L$$OUT_PWD/../libs/hwcore$$QEMU_LIB_SUFFIX -lhwcore
LIBS += -L$$OUT_PWD/../libs/io$$QEMU_LIB_SUFFIX -lio
LIBS += -L$$OUT_PWD/../libs/libfdt$$QEMU_LIB_SUFFIX -lfdt
LIBS += -L$$OUT_PWD/../libs/migration$$QEMU_LIB_SUFFIX -lmigration
LIBS += -L$$OUT_PWD/../libs/qemu-riscv32-softmmu$$QEMU_LIB_SUFFIX -lqemu-riscv32-softmmu
LIBS += -L$$OUT_PWD/../libs/qmp$$QEMU_LIB_SUFFIX -lqmp
LIBS += -L$$OUT_PWD/../libs/qom$$QEMU_LIB_SUFFIX -lqom
LIBS += -L$$OUT_PWD/../libs/tcg_system$$QEMU_LIB_SUFFIX -ltcg_system
LIBS += -Wl,--no-whole-archive
LIBS += -L$$OUT_PWD/../libs/qemuutil$$QEMU_LIB_SUFFIX -lqemuutil
PRE_TARGETDEPS += $$OUT_PWD/../libs/authz$$QEMU_LIB_SUFFIX/libauthz.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/block$$QEMU_LIB_SUFFIX/libblock.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/blockdev$$QEMU_LIB_SUFFIX/libblockdev.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/chardev$$QEMU_LIB_SUFFIX/libchardev.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/common-riscv$$QEMU_LIB_SUFFIX/libcommon-riscv.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/crypto$$QEMU_LIB_SUFFIX/libcrypto.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/event-loop-base$$QEMU_LIB_SUFFIX/libevent-loop-base.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/gdb_system$$QEMU_LIB_SUFFIX/libgdb_system.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/hwcore$$QEMU_LIB_SUFFIX/libhwcore.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/io$$QEMU_LIB_SUFFIX/libio.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/libfdt$$QEMU_LIB_SUFFIX/libfdt.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/migration$$QEMU_LIB_SUFFIX/libmigration.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/qemu-riscv32-softmmu$$QEMU_LIB_SUFFIX/libqemu-riscv32-softmmu.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/qemuutil$$QEMU_LIB_SUFFIX/libqemuutil.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/qmp$$QEMU_LIB_SUFFIX/libqmp.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/qom$$QEMU_LIB_SUFFIX/libqom.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/tcg_system$$QEMU_LIB_SUFFIX/libtcg_system.a
LIBS += -Wl,--end-group
unix: LIBS += -lz -lrt -lslirp -lglib-2.0 -lgmodule-2.0 -lpcre2-8 -lgcrypt -lutil -lm -pthread
win32: LIBS += $$QEMU_WIN_LIBS
