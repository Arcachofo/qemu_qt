TEMPLATE = lib
CONFIG += staticlib
CONFIG -= qt
QT -= core gui
TARGET = block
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
    $$PWD/../../src/build/block \
    $$PWD/../../src/. \
    $$PWD/../../src/include \
    $$PWD/../../src/host/include/x86_64 \
    $$PWD/../../src/host/include/generic \
    $$PWD/../../src/tcg/i386

SOURCES += \
    $$PWD/../../src/block.c \
    $$PWD/../../src/block/accounting.c \
    $$PWD/../../src/block/aio_task.c \
    $$PWD/../../src/block/amend.c \
    $$PWD/../../src/block/backup.c \
    $$PWD/../../src/block/blkdebug.c \
    $$PWD/../../src/block/blklogwrites.c \
    $$PWD/../../src/block/blkverify.c \
    $$PWD/../../src/block/block-backend.c \
    $$PWD/../../src/block/block-copy.c \
    $$PWD/../../src/block/commit.c \
    $$PWD/../../src/block/copy-before-write.c \
    $$PWD/../../src/block/copy-on-read.c \
    $$PWD/../../src/block/create.c \
    $$PWD/../../src/block/crypto.c \
    $$PWD/../../src/block/dirty-bitmap.c \
    $$PWD/../../src/block/file-posix.c \
    $$PWD/../../src/block/filter-compress.c \
    $$PWD/../../src/block/graph-lock.c \
    $$PWD/../../src/block/io.c \
    $$PWD/../../src/block/mirror.c \
    $$PWD/../../src/block/monitor/bitmap-qmp-cmds.c \
    $$PWD/../../src/block/nbd.c \
    $$PWD/../../src/block/null.c \
    $$PWD/../../src/block/nvme.c \
    $$PWD/../../src/block/preallocate.c \
    $$PWD/../../src/block/progress_meter.c \
    $$PWD/../../src/block/qapi.c \
    $$PWD/../../src/block/qcow2-bitmap.c \
    $$PWD/../../src/block/qcow2-cache.c \
    $$PWD/../../src/block/qcow2-cluster.c \
    $$PWD/../../src/block/qcow2-refcount.c \
    $$PWD/../../src/block/qcow2-snapshot.c \
    $$PWD/../../src/block/qcow2-threads.c \
    $$PWD/../../src/block/qcow2.c \
    $$PWD/../../src/block/quorum.c \
    $$PWD/../../src/block/raw-format.c \
    $$PWD/../../src/block/reqlist.c \
    $$PWD/../../src/block/snapshot-access.c \
    $$PWD/../../src/block/snapshot.c \
    $$PWD/../../src/block/stream.c \
    $$PWD/../../src/block/throttle-groups.c \
    $$PWD/../../src/block/throttle.c \
    $$PWD/../../src/block/write-threshold.c \
    $$PWD/../../src/blockjob.c \
    $$PWD/../../src/build/block/block-gen.c \
    $$PWD/../../src/job.c \
    $$PWD/../../src/nbd/client-connection.c \
    $$PWD/../../src/nbd/client.c \
    $$PWD/../../src/nbd/common.c \
    $$PWD/../../src/qemu-io-cmds.c \
    $$PWD/../../src/scsi/pr-manager-helper.c \
    $$PWD/../../src/scsi/pr-manager.c \
    $$PWD/../../src/scsi/utils.c

HEADERS = $$files($$PWD/../../src/*.h, true)

include(../../qemu_host.pri)

win32 {
    SOURCES -= $$PWD/../../src/block/file-posix.c
    SOURCES -= $$PWD/../../src/block/nvme.c
    SOURCES -= $$PWD/../../src/scsi/pr-manager-helper.c
    SOURCES -= $$PWD/../../src/scsi/pr-manager.c
    SOURCES += $$PWD/../../src/scsi/pr-manager-stub.c
    SOURCES += $$PWD/../../src/block/file-win32.c
    SOURCES += $$PWD/../../src/block/win32-aio.c
}
