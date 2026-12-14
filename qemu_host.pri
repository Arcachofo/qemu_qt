# Host include paths and Windows link libraries.
# $$PWD is this file's directory (qemu_qt/). Include this after INCLUDEPATH
# is filled in: on win32 it prepends the Windows generated-header overlay.

win32 {
    # MXE qmake: QT_INSTALL_PREFIX is <mxe>/usr/<host>/qt5.
    # dirname() only accepts a variable, not a $$[] property.
    QT_PFX = $$[QT_INSTALL_PREFIX]
    MXE_PREFIX = $$clean_path($$dirname(QT_PFX))
    MXE_HOST = $$basename(MXE_PREFIX)
    MXE_BIN = $$clean_path($$MXE_PREFIX/../bin)
    PKGCONFIG = $$MXE_BIN/$${MXE_HOST}-pkg-config

    QEMU_GEN = $$PWD/src/build_win
    # Windows config-host.h / qemu-options.def / device configs must win
    # over the Linux snapshot still used for identical generated C.
    INCLUDEPATH = $$QEMU_GEN $$INCLUDEPATH

    QEMU_PKG_CFLAGS = $$system($$PKGCONFIG --cflags glib-2.0 gmodule-2.0 libgcrypt slirp pixman-1)
    QEMU_WIN_LIBS = $$system($$PKGCONFIG --libs glib-2.0 gmodule-2.0 libgcrypt slirp pixman-1 zlib)
    isEmpty(QEMU_PKG_CFLAGS)|isEmpty(QEMU_WIN_LIBS) {
        error("pkg-config failed ($$PKGCONFIG). qemu_qt for Windows needs an MXE sysroot with glib, libgcrypt, libslirp and pixman. See build_w.sh.")
    }
    QMAKE_CFLAGS += $$QEMU_PKG_CFLAGS -DLIBSLIRP_STATIC
    # oslib-win32 / char-win pull these in; pkg-config does not.
    QEMU_WIN_LIBS += -lpathcch -ldxguid
    # win32-g++ spec builds into release/, not the project directory.
    QEMU_LIB_SUFFIX = /release
} else {
    QEMU_LIB_SUFFIX =
    INCLUDEPATH += \
        /usr/include/slirp \
        /usr/include/glib-2.0 \
        /usr/lib/x86_64-linux-gnu/glib-2.0/include \
        $$PWD/src/linux-headers \
        $$PWD/src/build/linux-headers
}
