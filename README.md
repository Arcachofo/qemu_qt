# qemu_qt

QEMU fork for [SimulIDE](https://github.com/lucho331852/SimulIDE): a trimmed
Qt/qmake build producing `qemu-system-arm`, `qemu-system-xtensa` and
`qemu-system-riscv32`, with emulated STM32 and ESP peripherals wired to the
SimulIDE circuit simulator through a shared-memory arena (`simuliface`).

These binaries are **not meant to be used standalone**. SimulIDE launches one
QEMU process per emulated chip, embedded in its `stm32` and `espressif`
plugins, and services the devices' register, GPIO and interrupt traffic over
shared memory while both sides advance on a common virtual clock.

## Target machines

| Binary | Machines | Notes |
|--------|----------|-------|
| `qemu-system-arm` | `stm32-f10xx` (STM32F100/F101/F102/F103) | GPIO, timers, UART, I2C, SPI, ADC, DAC |
| `qemu-system-xtensa` | `esp32-simul`, `esp32s3`, `esp8266-simul` | ESP32 / ESP32-S3 / ESP8266: GPIO/IOMUX, UART, I2C, SPI/HSPI, timers, RTC; Wi-Fi models are partial |
| `qemu-system-riscv32` | `esp32c3` | ESP32-C3 (RISC-V32): GPIO, UART, I2C, SPI |

## How it works with SimulIDE

The whole IPC channel is one small struct, `qemuArena_t`
(`src/system/simuliface.h`), living in a POSIX shared-memory object:

- SimulIDE creates the arena (key = `<pid><chip-id>`) and passes the key as
  `argv[1]` when launching QEMU; remaining arguments are QEMU's own.
- QEMU runs under `-icount` virtual time. Every device-model access posts a
  single outstanding request (`SIM_READ`, `SIM_WRITE`, `SIM_I2C`, `SIM_SPI`,
  `SIM_USART`, `SIM_TIMER`, `SIM_GPIO_IN`, …) stamped with `simuTime` in
  picoseconds; SimulIDE executes it when its circuit-event queue reaches that
  timestamp and releases QEMU by clearing `simuTime`.
- The reverse channel carries interrupts (`irqNumber`/`irqLevel`), published
  GPIO input levels (`gpioIn`/`gpioSeq`), TWI-bridge received bytes
  (`i2cRxData`/`i2cRxReady`) and CPU/APB frequency updates (`SIM_FREQ`).
- Handshake spins are bounded by a 10 s wall-clock timeout: if SimulIDE is
  gone, QEMU exits instead of spinning forever. Set `SIMULIDE_DEBUG=1` to
  disable the timeout (e.g. for breakpoint sessions).

The arena layout is an ABI shared with SimulIDE's `QemuDevice`
(`src/microsim/cores/qemu/qemudevice.h` there): the two structs must match
field for field.

## Repository layout

```
qemu_simulide_qt.pro   Top-level qmake subdirs project (ordered build)
libs/                  One static library per qmake subproject
app-arm/               qemu-system-arm executable
app-xtensa/            qemu-system-xtensa executable
app-riscv32/           qemu-system-riscv32 executable
src/                   Trimmed QEMU v9.2.2 sources (hw/, system/, target/, ...)
```

Upstream QEMU's Meson build is not used here; the `.pro` files under `libs/`
and `app-*/` re-express the 9.2.2 Meson target graph as qmake subprojects
(most libraries link `--whole-archive`, mirroring Meson's `--start-group`
link so all QOM `type_init` constructors are present).

## Building

Requirements: a C compiler, `qmake`, and glib-2.0/gmodule, libslirp,
libgcrypt, pcre2 and zlib.

Linux x86-64 (Debian/Ubuntu: `build-essential` plus the matching `-dev`
packages):

```bash
mkdir -p build && cd build
qmake ../qemu_simulide_qt.pro
make -j$(nproc)
```

Windows x86-64 is a static MinGW cross-build. `src/build/` is the Linux
generated-header snapshot and will not compile for Win32; `src/build_win/`
is the Windows overlay. The SimulIDE MXE tree (`mxe-static`, gcc 5.5) has
no libslirp or libgcrypt, so use an MXE that does (this machine: `mxe-last`):

```bash
./build_w.sh
# or: MXE_ROOT=/path/to/mxe ./build_w.sh
```

This produces `build/app-arm/qemu-system-arm`,
`build/app-xtensa/qemu-system-xtensa` and
`build/app-riscv32/qemu-system-riscv32`. To use them in SimulIDE, stage them
into the plugins with SimulIDE's `scripts/stage-qemu.sh` and rebuild the
`stm32`/`espressif` plugins (staging alone does not update already-built
plugin binaries).

The qmake projects reference generated files under `src/build/`
(`config-host.h`, `qapi/`, `trace/`, per-target config headers, …) that
upstream QEMU's Meson configure produces. Those generated sources are
checked into this repository as a pinned snapshot (Linux x86-64, plus the
Win32 overlay in `src/build_win/`), so a fresh clone builds as-is. Do not
hand-edit them.

## License

This is a fork of [QEMU](https://www.qemu.org) v9.2.2 and is distributed
under the GNU General Public License version 2 or, at your option, any later
version (GPL-2.0-or-later), as stated in the per-file license headers. The
SimulIDE-specific additions (`src/system/simuliface.*`, the ESP/STM32 device
models under `src/hw/`) are under the same terms.
