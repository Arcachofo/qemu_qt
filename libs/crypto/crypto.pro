TEMPLATE = lib
CONFIG += staticlib
CONFIG -= qt
QT -= core gui
TARGET = crypto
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
    $$PWD/../../src/crypto/afsplit.c \
    $$PWD/../../src/crypto/akcipher.c \
    $$PWD/../../src/crypto/block-luks.c \
    $$PWD/../../src/crypto/block-qcow.c \
    $$PWD/../../src/crypto/block.c \
    $$PWD/../../src/crypto/cipher.c \
    $$PWD/../../src/crypto/der.c \
    $$PWD/../../src/crypto/hash-gcrypt.c \
    $$PWD/../../src/crypto/hash.c \
    $$PWD/../../src/crypto/hmac-gcrypt.c \
    $$PWD/../../src/crypto/hmac.c \
    $$PWD/../../src/crypto/ivgen-essiv.c \
    $$PWD/../../src/crypto/ivgen-plain.c \
    $$PWD/../../src/crypto/ivgen-plain64.c \
    $$PWD/../../src/crypto/ivgen.c \
    $$PWD/../../src/crypto/pbkdf-gcrypt.c \
    $$PWD/../../src/crypto/pbkdf.c \
    $$PWD/../../src/crypto/rsakey.c \
    $$PWD/../../src/crypto/secret.c \
    $$PWD/../../src/crypto/secret_common.c \
    $$PWD/../../src/crypto/tlscreds.c \
    $$PWD/../../src/crypto/tlscredsanon.c \
    $$PWD/../../src/crypto/tlscredspsk.c \
    $$PWD/../../src/crypto/tlscredsx509.c \
    $$PWD/../../src/crypto/tlssession.c

HEADERS = $$files($$PWD/../../src/*.h, true)
