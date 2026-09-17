TEMPLATE = lib
CONFIG += staticlib
CONFIG -= qt
QT -= core gui
TARGET = io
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
    $$PWD/../../src/io/channel-buffer.c \
    $$PWD/../../src/io/channel-command.c \
    $$PWD/../../src/io/channel-file.c \
    $$PWD/../../src/io/channel-null.c \
    $$PWD/../../src/io/channel-socket.c \
    $$PWD/../../src/io/channel-tls.c \
    $$PWD/../../src/io/channel-util.c \
    $$PWD/../../src/io/channel-watch.c \
    $$PWD/../../src/io/channel-websock.c \
    $$PWD/../../src/io/channel.c \
    $$PWD/../../src/io/dns-resolver.c \
    $$PWD/../../src/io/net-listener.c \
    $$PWD/../../src/io/task.c

HEADERS = $$files($$PWD/../../src/*.h, true)
