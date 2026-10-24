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
    /usr/include/slirp \
    /usr/include/glib-2.0 \
    /usr/lib/x86_64-linux-gnu/glib-2.0/include \
    $$PWD/../src/linux-headers \
    $$PWD/../src/build/linux-headers \
    $$PWD/../src/. \
    $$PWD/../src/include \
    $$PWD/../src/host/include/x86_64 \
    $$PWD/../src/host/include/generic \
    $$PWD/../src/tcg/i386

SOURCES += \
    $$PWD/../src/system/main.c

HEADERS = $$files($$PWD/../src/*.h, true)

# link all static libs (meson uses --start-group, mirror that):
QMAKE_LFLAGS += -fno-pie -no-pie -pthread
LIBS += -Wl,--start-group
# NOTE: every lib EXCEPT qemuutil is whole-archive: this mirrors meson,
# which links the same objects directly, so all QOM type_init constructors
# (e.g. vmstate-if) are present. qemuutil stays a regular archive so its
# stub members are pulled on demand only (else: multiple definition).
LIBS += -Wl,--whole-archive
LIBS += -L$$OUT_PWD/../libs/authz -lauthz
LIBS += -L$$OUT_PWD/../libs/block -lblock
LIBS += -L$$OUT_PWD/../libs/blockdev -lblockdev
LIBS += -L$$OUT_PWD/../libs/chardev -lchardev
LIBS += -L$$OUT_PWD/../libs/common-riscv -lcommon-riscv
LIBS += -L$$OUT_PWD/../libs/crypto -lcrypto
LIBS += -L$$OUT_PWD/../libs/event-loop-base -levent-loop-base
LIBS += -L$$OUT_PWD/../libs/gdb_system -lgdb_system
LIBS += -L$$OUT_PWD/../libs/hwcore -lhwcore
LIBS += -L$$OUT_PWD/../libs/io -lio
LIBS += -L$$OUT_PWD/../libs/libfdt -lfdt
LIBS += -L$$OUT_PWD/../libs/migration -lmigration
LIBS += -L$$OUT_PWD/../libs/qemu-riscv32-softmmu -lqemu-riscv32-softmmu
LIBS += -L$$OUT_PWD/../libs/qmp -lqmp
LIBS += -L$$OUT_PWD/../libs/qom -lqom
LIBS += -L$$OUT_PWD/../libs/tcg_system -ltcg_system
LIBS += -Wl,--no-whole-archive
LIBS += -L$$OUT_PWD/../libs/qemuutil -lqemuutil
PRE_TARGETDEPS += $$OUT_PWD/../libs/authz/libauthz.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/block/libblock.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/blockdev/libblockdev.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/chardev/libchardev.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/common-riscv/libcommon-riscv.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/crypto/libcrypto.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/event-loop-base/libevent-loop-base.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/gdb_system/libgdb_system.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/hwcore/libhwcore.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/io/libio.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/libfdt/libfdt.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/migration/libmigration.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/qemu-riscv32-softmmu/libqemu-riscv32-softmmu.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/qemuutil/libqemuutil.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/qmp/libqmp.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/qom/libqom.a
PRE_TARGETDEPS += $$OUT_PWD/../libs/tcg_system/libtcg_system.a
LIBS += -Wl,--end-group
LIBS += -lz -lrt -lslirp -lglib-2.0 -lgmodule-2.0 -lpcre2-8 -lgcrypt -lutil -lm -pthread
