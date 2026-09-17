TEMPLATE = lib
CONFIG += staticlib
CONFIG -= qt
QT -= core gui
TARGET = fdt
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
    FDT_ASSUME_MASK=0 \
    NO_YAML \
    NO_VALGRIND

INCLUDEPATH += \
    $$PWD/../../src/build/subprojects/dtc/libfdt \
    $$PWD/../../src/subprojects/dtc/libfdt

SOURCES += \
    $$PWD/../../src/subprojects/dtc/libfdt/fdt.c \
    $$PWD/../../src/subprojects/dtc/libfdt/fdt_addresses.c \
    $$PWD/../../src/subprojects/dtc/libfdt/fdt_check.c \
    $$PWD/../../src/subprojects/dtc/libfdt/fdt_empty_tree.c \
    $$PWD/../../src/subprojects/dtc/libfdt/fdt_overlay.c \
    $$PWD/../../src/subprojects/dtc/libfdt/fdt_ro.c \
    $$PWD/../../src/subprojects/dtc/libfdt/fdt_rw.c \
    $$PWD/../../src/subprojects/dtc/libfdt/fdt_strerror.c \
    $$PWD/../../src/subprojects/dtc/libfdt/fdt_sw.c \
    $$PWD/../../src/subprojects/dtc/libfdt/fdt_wip.c

HEADERS = $$files($$PWD/../../src/*.h, true)
