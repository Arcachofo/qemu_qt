TEMPLATE = lib
CONFIG += staticlib
CONFIG -= qt
QT -= core gui
TARGET = hwcore
CONFIG += object_parallel_to_source
OBJECTS_DIR = obj
MOC_DIR = moc

QMAKE_CFLAGS += -std=gnu11 -O2 -m64 -mcx16 -msse2 \
    -fno-strict-aliasing -fno-common -fwrapv -fPIC \
    -pthread

QMAKE_CFLAGS += -Wno-unused-parameter
QMAKE_CFLAGS += -Wno-sign-compare

QMAKE_CFLAGS += -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE

INCLUDEPATH += \
    $$PWD/../../src/build \
    $$PWD/../../src/build/.. \
    $$PWD/../../src/build/qapi \
    $$PWD/../../src/build/trace \
    $$PWD/../../src/build/ui \
    $$PWD/../../src/build/ui/shader \
    /usr/include/glib-2.0 \
    /usr/lib/x86_64-linux-gnu/glib-2.0/include \
    $$PWD/../../src/linux-headers \
    $$PWD/../../src/build/linux-headers \
    $$PWD/../../src/. \
    $$PWD/../../src/include \
    $$PWD/../../src/host/include/x86_64 \
    $$PWD/../../src/host/include/generic \
    $$PWD/../../src/tcg/i386

SOURCES += \
    $$PWD/../../src/hw/core/bus.c \
    $$PWD/../../src/hw/core/clock.c \
    $$PWD/../../src/hw/core/irq.c \
    $$PWD/../../src/hw/core/qdev-clock.c \
    $$PWD/../../src/hw/core/qdev-properties.c \
    $$PWD/../../src/hw/core/qdev.c \
    $$PWD/../../src/hw/core/resetcontainer.c \
    $$PWD/../../src/hw/core/resettable.c \
    $$PWD/../../src/hw/core/vmstate-if.c

HEADERS = $$files($$PWD/../../src/*.h, true)
