# qemu_simulide_qt — Project Report

**Date:** 2026-09-13

## 1. What this project is

This repository is a modified build of **QEMU** (system-emulator source) that is
compiled with **qmake/Qt** instead of QEMU's standard `configure` + meson/ninja
toolchain. Its purpose is to act as the simulation core for **SimulIDE**, an
electronics/schematic simulator: SimulIDE renders the circuit and the MCU pins,
while QEMU actually executes the guest firmware (the microcontroller program).

Two standalone executables are produced:

| Binary                | Guest target        | MCU modeled            |
|-----------------------|---------------------|------------------------|
| `qemu-system-arm`     | ARM (Cortex-M)      | STM32 (STM32F1xx)      |
| `qemu-system-xtensa`  | Xtensa LX6          | ESP32                  |

Built artifacts (including both binaries) are found under `build2/` (e.g.
`build2/app-arm/qemu-system-arm`, `build2/app-xtensa/qemu-system-xtensa`).
`build/` is an earlier/parallel build tree.

## 2. Build system overview

`qemu_simulide_qt.pro` is a qmake `subdirs` template project with `ordered`
subdirs. `src/` holds the (nearly stock) QEMU sources; they are grouped into a
set of **static libraries** under `libs/`, each with its own `.pro`:

- `authz`, `block`, `blockdev`, `chardev`, `common`, `common-xtensa`,
  `crypto`, `event-loop-base`, `gdb_system`, `hwcore`, `io`, `libfdt`,
  `migration`, `qemu-arm-softmmu`, `qemu-xtensa-softmmu`, `qemuutil`, `qmp`,
  `qom`, `tcg_system`

Key details:

- All libraries share the same flags: `-std=gnu11`, `-O2`, `-fno-strict-aliasing`,
  `-fno-common`, `-fwrapv`, `-fPIC`, plus `-D_GNU_SOURCE -D_FILE_OFFSET_BITS=64`.
- `libs/common` and `libs/common-xtensa` are architecture-specific variants of
  the "common" code (e.g. xtensa disassembler, ACPI stubs differ).
- Pre-generated QEMU config headers (`config-host.h`, `arm-softmmu-config-*.h`,
  `xtensa-softmmu-config-*.h`, QAPI/trace outputs) live in `src/build/` and are
  on every `INCLUDEPATH`.
- The final app links (`app-arm/app-arm.pro`, `app-xtensa/app-xtensa.pro`)
  mirror meson's link group semantics: everything except `qemuutil` is linked
  `--whole-archive` inside a `--start-group ... --end-group`, so that all QOM
  `type_init` constructors (e.g. `vmstate-if`) are kept. `qemuutil` is a normal
  archive so its stub objects are pulled on demand only (avoiding duplicate
  definitions).
- Both apps compile `src/system/main.c` and produce `qemu-system-*`.

## 3. SimulIDE integration — shared-memory "arena"

The custom glue layer lives in `src/system/simuliface.h` / `simuliface.c`
(copyright Santiago González, 2025).

### 3.1 The arena struct

POSIX shared memory (`shm_open` / `mmap`, `MAP_SHARED`) holds a single
`qemuArena_t` (simuliface.h:17):

```c
typedef struct qemuArena{
    uint64_t simuTime;    // in ps
    uint64_t qemuTime;    // in ps
    uint64_t regData;
    uint64_t regAddr;
    uint64_t irqNumber;
    uint64_t irqLevel;
    uint64_t simuAction;
    uint64_t qemuAction;
    uint64_t running;
    int64_t  loop_timeout_ns;
    double   ps_per_inst;
} qemuArena_t;
```

Action enums (`SIM_READ`, `SIM_WRITE`, `SIM_FREQ`, `SIM_INTERRUPT`, `SIM_I2C`,
`SIM_SPI`, `SIM_USART`, `SIM_TIMER`, `SIM_GPIO_IN`, `SIM_EVENT`) and
architecture-specific actions (`esp32Actions`, `arm32Actions`) are defined in
the header.

### 3.2 Entry point

`main()` (src/system/main.c) simply calls `simuMain()`, which:

1. Reads the shared-memory key from `argv[1]` and maps the arena
   (`simuliface.c:185`).
2. Honors `SIMULIDE_DEBUG=1` to disable spin timeouts.
3. Calls `qemu_init(argc, argv)` with the remaining arguments.
4. Creates a `QEMUTimer` on the **virtual clock** (`simu_event`) and arms it.
5. Sets `m_arena->running = 1` and enters `qemu_main_loop()`.

### 3.3 Register handshake (readReg / writeReg)

Peripheral models forward their register accesses to SimulIDE:

- STM32: `stm32_ioMem_read/write` (src/hw/arm/stm32.c:110) call `readReg()` /
  `writeReg()`; the whole 0x40000000 I/O memory region is bridged to the arena.
- ESP32: e.g. `esp32_gpio_readInput` (src/hw/xtensa/esp32/esp32_gpio.c) posts a
  `SIM_READ` and spins until `m_arena->qemuAction` acknowledges.

`readReg()` (simuliface.c:84) flow:
- `waitForSynch()` — block until SimulIDE finished the previous action.
- Set `regAddr`, `simuAction = SIM_READ`, stamp `simuTime = icount_get_ps()`.
- Spin (with timeout) until `qemuAction` is set by SimulIDE, then return
  `regData` (and raise any pending IRQ).

### 3.4 Time synchronization

QEMU's `icount` virtual clock is the master time base:

- `getQemu_ps()` / `getQemu_ns()` wrap `icount_get_ps()` / `icount_get_ns()`.
- `m_arena->ps_per_inst` scales instruction-count to guest time; this is picked
  up in `src/accel/tcg/icount-common.c` (see `icount_round` and the warp timer).
- `simu_event` (simuliface.c:161) runs on a virtual-clock `QEMUTimer` armed with
  `period_ns` (default 50000 ns); when guest time advances it emits `SIM_EVENT`
  so SimulIDE can run, then re-arms itself. This effectively gives SimulIDE
  periodic slices of simulated time.

### 3.5 Interrupts

SimulIDE can raise guest IRQs by writing `irqNumber`/`irqLevel` into the arena.
`setInterrupt()` is implemented per target:

- STM32: `setInterrupt()` (src/hw/arm/stm32.c:96) → `qemu_set_irq(mcu->irqs[n])`.
- ESP32: `setInterrupt()` (src/hw/xtensa/esp32/esp32.c:93).

It is invoked from several places: the arena-handshake routines, `simu_event`,
and the main loop.

### 3.6 Main loop & lifecycle

`qemu_main_loop()` was patched in `src/system/runstate.c:835`:

```c
while (m_arena->running && !main_loop_should_exit(&status)) {
    main_loop_timeout(m_arena->loop_timeout_ns);
    if (m_arena->irqNumber) setInterrupt();
}
```

So QEMU keeps running (with the timeout-limited main loop) only while SimulIDE
has set `running`; SimulIDE can stop QEMU by clearing it.

### 3.7 Robustness / timeouts

- Every arena spin is bounded by a wall-clock deadline of
  `SIMU_SPIN_TIMEOUT_SEC = 10 s` (simuliface.h:65). On expiry QEMU prints a
  message and exits, preventing an orphaned QEMU from burning 100% CPU when
  SimulIDE has died.
- `SIMULIDE_DEBUG=1` disables the deadlines (spin forever), useful for
  breakpoint/debug sessions.

## 4. Custom/modified QEMU pieces

- `src/system/simuliface.c/.h` — the whole arena glue (new).
- `src/system/main.c` — `main()` → `simuMain()` (modified).
- `src/system/runstate.c` — `qemu_main_loop()` driven by `m_arena->running`.
- `src/accel/tcg/icount-common.c` — instruction-count to time scaling using
  `m_arena->ps_per_inst`.
- `src/hw/arm/stm32.c` — STM32F1xx SoC with arena-backed I/O memory + IRQ bridge.
- `src/hw/gpio/stm32l4x5_gpio.c`, `src/hw/timer/stm32_timer.c`,
  `src/hw/arm/stm32_rcc.c` — STM32 peripherals bridged to the arena.
- `src/hw/xtensa/esp32/*` — full ESP32 device set (gpio, iomux, i2c, spi, uart,
  ledc, timers, wifi, etc.) bridged to the arena.

## 5. Build layout

```
qemu_simulide_qt.pro       # top-level qmake subdirs project
src/                       # QEMU sources (stock + SimulIDE patches)
src/build/                 # pre-generated config/QAPI/trace headers
libs/<name>/<name>.pro     # static library definitions
app-arm/app-arm.pro        # qemu-system-arm
app-xtensa/app-xtensa.pro  # qemu-system-xtensa
build/                     # build tree (older)
build2/                    # build tree (current) -> binaries + static libs
```