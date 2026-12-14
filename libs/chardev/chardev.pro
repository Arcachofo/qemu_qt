TEMPLATE = lib
CONFIG += staticlib
CONFIG -= qt
QT -= core gui
TARGET = chardev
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
    $$PWD/../../src/. \
    $$PWD/../../src/include \
    $$PWD/../../src/host/include/x86_64 \
    $$PWD/../../src/host/include/generic \
    $$PWD/../../src/tcg/i386

SOURCES += \
    $$PWD/../../src/chardev/char-fd.c \
    $$PWD/../../src/chardev/char-fe.c \
    $$PWD/../../src/chardev/char-file.c \
    $$PWD/../../src/chardev/char-io.c \
    $$PWD/../../src/chardev/char-mux.c \
    $$PWD/../../src/chardev/char-null.c \
    $$PWD/../../src/chardev/char-parallel.c \
    $$PWD/../../src/chardev/char-pipe.c \
    $$PWD/../../src/chardev/char-pty.c \
    $$PWD/../../src/chardev/char-ringbuf.c \
    $$PWD/../../src/chardev/char-serial.c \
    $$PWD/../../src/chardev/char-socket.c \
    $$PWD/../../src/chardev/char-stdio.c \
    $$PWD/../../src/chardev/char-udp.c \
    $$PWD/../../src/chardev/char.c

HEADERS = $$files($$PWD/../../src/*.h, true)

include(../../qemu_host.pri)

win32 {
    SOURCES -= $$PWD/../../src/chardev/char-fd.c
    SOURCES -= $$PWD/../../src/chardev/char-parallel.c
    SOURCES -= $$PWD/../../src/chardev/char-pty.c
    SOURCES += $$PWD/../../src/chardev/char-console.c
    SOURCES += $$PWD/../../src/chardev/char-win-stdio.c
    SOURCES += $$PWD/../../src/chardev/char-win.c
}
