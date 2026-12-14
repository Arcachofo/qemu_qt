# Windows generated-header overlay

Host headers (`config-host.h`, `config-poison.h`, `qemu-options.def`) are
the MinGW configure output of QEMU 9.2.2 (`CONFIG_WIN32`, no `CONFIG_POSIX`).

Target headers are the Linux snapshot with host-only devices removed
(`CONFIG_VFIO*`, `CONFIG_VIRTIO_INPUT_HOST`). `CONFIG_XTENSA_ESP8266` is
kept: the Windows xtensa-only configure this was taken from had dropped it.

Identical generated C (qapi/, trace/, …) stays in `src/build/` and is still
compiled. Do not hand-edit these headers.
