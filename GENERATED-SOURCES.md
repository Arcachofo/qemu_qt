# Pinned generated sources: `src/build/`

Everything under `src/build/` is **generated code, checked into git on
purpose**. Do not hand-edit it, and do not delete it: the qmake build has no
rules to recreate it, and a fresh clone will not compile without it.

## What is in there

These files are the output of upstream QEMU 9.2.2's Meson configure and
code generators, snapshotted as build *inputs* for this qmake-based tree:

- Host/config headers: `config-host.h`, `config-poison.h`,
  `*-softmmu-config-target.h`, `*-softmmu-config-devices.h`
  (Linux, POSIX, `HOST_X86_64`, glib + libslirp + libgcrypt, TCG enabled)
- QAPI/QMP generated C/h (`qapi/`), trace backend output (`trace/`), block
  layer helpers (`block/`), UI/shader plumbing (`ui/`)
- `qemu-version.h` (9.2.2), `qemu-options.def`, gdbstub XML, `linux-headers/`
  and libfdt headers under `subprojects/`
- Some leftovers from targets that are no longer built (e.g.
  `riscv64-softmmu-config-*.h`) — harmless, part of the snapshot as-is.
  Removing them is a separate, separately tested change.

In short: Meson originally *probed the host* and *generated code from
schemas*; qmake here only compiles the result. The `.gitignore` therefore
ignores build directories everywhere **except** `src/build/`
(`!src/build/**` carve-out) — please keep that exception intact.

## When this must be regenerated

Only when the generation inputs change, i.e.:

- the QEMU base version is bumped,
- QAPI schemas or `trace-events` definitions change,
- device/target configuration (enabled devices per target, host features)
  changes.

Day-to-day source work in `src/hw/`, `src/system/`, `src/target/` etc. does
**not** require regeneration.

## How to regenerate

The Meson inputs (`meson.build`, `configure`, `scripts/qapi/`, QAPI schemas,
…) are deliberately not part of this repository. Regenerate externally:

1. Take a pristine QEMU 9.2.2 checkout (the version this tree is based on).
2. Run its Meson configure there for the targets used here
   (`arm-softmmu`, `xtensa-softmmu`, `riscv32-softmmu`) on Linux x86-64,
   matching the feature set recorded in `config-host.h`
   (glib, libslirp and libgcrypt enabled; no GTK/SDL/SPICE/curses/PNG).
3. Replace `src/build/` in this repository with the generated tree from
   that configure (sources and headers only — no object files).
4. Verify before committing: fresh clone → `qmake` → `make` must produce
   all three `qemu-system-*` binaries, each containing the `arena ok`
   simuliface string.
