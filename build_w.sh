#!/bin/bash
# Cross-build qemu_qt for Windows (x86_64, static MinGW).
#
# mxe-static (gcc 5.5, the SimulIDE app toolchain) has no libslirp or
# libgcrypt. This script uses mxe-last, which does. The QEMU executables
# are standalone; they do not need to match SimulIDE's compiler.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
MXE_ROOT="${MXE_ROOT:-/media/user/240-data/mxe-last/mxe}"
if [ ! -x "$MXE_ROOT/usr/bin/x86_64-w64-mingw32.static-qmake-qt5" ]; then
    echo "MXE qmake not found under $MXE_ROOT" >&2
    echo "Set MXE_ROOT to an MXE tree with glib, libgcrypt, libslirp and pixman." >&2
    exit 1
fi

export PATH="$MXE_ROOT/usr/bin:$PATH"
cd "$ROOT"
rm -rf build_w
mkdir build_w
cd build_w
x86_64-w64-mingw32.static-qmake-qt5 ../qemu_simulide_qt.pro
make -j"$(nproc)"
echo
echo "Windows binaries:"
find "$ROOT/build_w" -name 'qemu-system-*.exe' -print
