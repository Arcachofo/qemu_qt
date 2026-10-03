# ESP32 RMT Analysis

Source analyzed:

```text
/media/user/soft/Simulation/qemu/qemu_simulide_xtensa/qemu_simulide/hw/ssi/esp32_rmt.c
```

## Purpose

This file implements an emulated ESP32 RMT peripheral. RMT means Remote Control
controller. It is used by ESP32 firmware to generate precisely timed pulse
sequences, commonly for infrared protocols and addressable LEDs such as
WS2812/NeoPixel devices.

## Main Functionality

The device provides:

- Eight transmit channels.
- A 512-word, 32-bit RMT data buffer.
- Per-channel configuration registers.
- TX start and memory-read reset handling.
- Per-channel transmit limits.
- Interrupt enable, status, raw status, and clear registers.
- Optional transmit-memory wrapping.
- A QEMU virtual timer for scheduled transmission.

The register definitions and device state are in:

```text
qemu_simulide/include/hw/ssi/esp32_rmt.h
```

The RMT peripheral is mapped at the ESP32 address `DR_REG_RMT_BASE`, which is
`0x3ff56000` for the original ESP32.

## Transmission Flow

1. Guest firmware writes RMT waveform words into `RMT_DATA`.
2. It configures a channel through `RMT_CHnCONF0` and `RMT_CHnCONF1`.
3. Setting the `TX_START` bit schedules a QEMU virtual timer.
4. The timer calls `send_data()` for active channels.
5. `send_data()` reads up to `txlim[channel]` words from the RMT buffer.
6. Each word is passed to the first device attached to the RMT SSI bus:

   ```c
   ssc->transfer(slave, v);
   ```

7. A zero word ends the transmission and raises the TX-end interrupt.
8. If the limit is reached first, a threshold interrupt is raised and the timer
   is restarted for the next block.

The timer is scheduled by:

```c
timer_mod_anticipate_ns(
    &s->rmt_timer,
    qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1250 * s->txlim[channel]);
```

## SSI Output Connection

During initialization, the RMT device creates an internal SSI bus:

```c
s->rmt = ssi_create_bus(DEVICE(s), "rmt");
```

The intended use is to attach a simulated output device, such as an RGB LED.
The ESP32 machine contains this commented-out connection:

```c
//ssi_create_peripheral(s->rmt.rmt, "rgbled");
```

Therefore, the RMT controller can be active without producing visible output
unless another part of the project attaches an SSI peripheral to this bus.

## Interrupt Handling

The implementation tracks raw and enabled interrupt bits in `int_raw` and
`int_en`.

When transmission reaches the configured limit, it sets the threshold interrupt
for the channel. When it encounters a zero word, it sets the TX-end interrupt
and stops the channel.

The interrupt is raised only when its corresponding enable bit is set. The
guest clears interrupts through `RMT_INT_CLR`.

Transmission is deliberately paused while an interrupt remains pending:

```c
if (s->int_raw & (1 << (channel + 24) | (1 << (channel * 3)))) {
    s->unsent_data = true;
    return;
}
```

When the guest clears the interrupt, the pending transmission is retried.
This is not exact hardware behavior, but prevents the emulated producer from
running ahead of the guest interrupt handler.

## Relation to This Project

Before this port, the `qemu_simulide_qt` project registered the RMT address range
as an unimplemented device:

```c
esp32_soc_add_unimp_device(sys_mem, "esp32.rmt",
                           DR_REG_RMT_BASE, 0x1000);
```

The minimal TX-only port is now present in this project:

- `src/hw/xtensa/esp32/esp32_rmt.c`
- `src/hw/xtensa/esp32/esp32_rmt.h`
- `src/hw/xtensa/esp32/esp32.h`
- `src/hw/xtensa/esp32/esp32.c`
- `libs/qemu-xtensa-softmmu/qemu-xtensa-softmmu.pro`

The device is initialized, realized, mapped at `DR_REG_RMT_BASE`, connected to
`ETS_RMT_INTR_SOURCE`, reset with the other ESP32 peripherals, and included in
the Xtensa build. RMT output is still QEMU-internal: no SSI output device is
attached and no SimulIDE shared-memory action has been added.

## Limitations and Risks

- The implementation does not decode the normal ESP32 RMT pulse format.
- Complete 32-bit RMT words are forwarded directly to an SSI peripheral.
- Timing is simplified and does not use the channel divider or pulse durations.
- Only the first SSI child is selected.
- Output is ineffective if no SSI child is attached.
- Register access sizes are not validated.
- A zero or invalid configured memory size may cause incorrect indexing or a
  division-by-zero error in the buffer calculation.
- The interrupt-pending behavior is a QEMU-specific workaround rather than a
  faithful hardware model.

## Summary

`esp32_rmt.c` is a lightweight ESP32 RMT transmit model. It accepts RMT buffer
data from guest firmware, schedules simplified virtual-time transmission, and
forwards each 32-bit item to an attached SSI device. The minimal port now builds
and wires the controller into this project, but its likely RGB LED connection is
still absent and no output is forwarded to SimulIDE.
