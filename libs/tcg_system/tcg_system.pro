TEMPLATE = lib
CONFIG += staticlib
CONFIG -= qt
QT -= core gui
TARGET = tcg_system
CONFIG += object_parallel_to_source
OBJECTS_DIR = obj
MOC_DIR = moc

QMAKE_CFLAGS += -std=gnu11 -O2 -m64 -mcx16 -msse2 \
    -fno-strict-aliasing -fno-common -fwrapv -fPIC \
    -pthread

QMAKE_CFLAGS += -Wno-unused-parameter
QMAKE_CFLAGS += -Wno-sign-compare

QMAKE_CFLAGS += -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE
DEFINES += \
    CONFIG_SOFTMMU

INCLUDEPATH += \
    $$PWD/../../src/build/tcg \
    $$PWD/../../src/tcg \
    $$PWD/../../src/build \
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
    $$PWD/../../src/tcg/optimize.c \
    $$PWD/../../src/tcg/perf.c \
    $$PWD/../../src/tcg/region.c \
    $$PWD/../../src/tcg/tcg-common.c \
    $$PWD/../../src/tcg/tcg-op-gvec.c \
    $$PWD/../../src/tcg/tcg-op-ldst.c \
    $$PWD/../../src/tcg/tcg-op-vec.c \
    $$PWD/../../src/tcg/tcg-op.c \
    $$PWD/../../src/tcg/tcg.c

HEADERS = $$files($$PWD/../../src/*.h, true)
