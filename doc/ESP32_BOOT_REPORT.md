# ESP32 Boot and Strap-Mode Report

## Boot flow

The ESP32 machine is initialized by `esp32_machine_init()` in
`src/hw/xtensa/esp32/esp32.c`.

1. The SoC and peripherals are created.
2. An MTD drive, if supplied, is attached to SPI1/CS0 as the main flash.
3. The SoC is realized and CPU0 is reset so its MMU/address space is ready.
4. Firmware loading uses one of two paths:
   - With `-kernel` or `-bios`, an Xtensa ELF is loaded directly. If its entry
     point is not `0x40000400`, QEMU writes a trampoline at the reset vector
     that jumps to the ELF entry point.
   - Without an ELF, QEMU loads `esp32-v3-rom.bin` for CPU0 and
     `esp32-v3-rom-app.bin` for CPU1 from the firmware search path.
5. On reset, CPU0 starts at the Xtensa reset vector and normally enters the
   external ESP32 ROM bootloader.
6. The ROM reads `GPIO_STRAP` and selects UART download mode or SPI flash boot.

The ROM bootloader is not implemented in C in this project; it is supplied as
an external binary.

Relevant code:

- Machine initialization and firmware loading:
  `src/hw/xtensa/esp32/esp32.c:859-967`
- SoC reset:
  `src/hw/xtensa/esp32/esp32.c:172-224`

## Strap register

The strap value is stored in `Esp32GpioState.strap_mode` and exposed as the
ESP32 `GPIO_STRAP` register at GPIO offset `0x38`.

- Declaration: `src/hw/xtensa/esp32/esp32_gpio.h:15-35`
- Register read/write handling: `src/hw/xtensa/esp32/esp32_gpio.c:105-137`
  and `:165-228`
- QEMU property: `strap_mode`
- Default value: `0x12`, assigned in `esp32_gpio_init()`

The strap bits are:

| Bit | Pin |
| ---: | --- |
| `0x01` | GPIO5 |
| `0x02` | GPIO15 / MTDO |
| `0x04` | GPIO4 |
| `0x08` | GPIO2 |
| `0x10` | GPIO0 |
| `0x20` | GPIO12 / MTDI |

`0x12` is the default normal flash-boot configuration. The project also
defines `0x0f` as the UART boot configuration.

## Selecting strap mode

The strap property can be set before startup with QEMU's generic property
option:

```text
-global driver=esp32.gpio,property=strap_mode,value=0x0f
```

This sets the value returned by the `GPIO_STRAP` register and allows the
external ROM binary to select UART download mode.

## How reset uses the strap value

`esp32_soc_reset()` derives a flash-boot flag from the current strap value:

```c
bool flash_boot_mode =
    ((strap_mode & 0x10) || (strap_mode & 0x1f) == 0x0c);
```

The result is used to:

- Set flash-encryption download mode to the inverse of flash boot mode.
- Store the mode in `s->timg[0].flash_boot_mode`.
- Enable flash-boot-specific watchdog behavior in the timer-group model.

The watchdog logic is in `src/hw/xtensa/esp32/esp32_timg.c:547-562`.

## Implementation limitations

- `esp32_gpio_reset()` is currently empty:
  `src/hw/xtensa/esp32/esp32_gpio.c:236-239`.
- Strap pins are not sampled from simulated GPIO inputs during reset.
- `strap_mode` is an internal QEMU property/state value rather than a
  pin-level latch.
- Runtime writes to `GPIO_STRAP` are accepted, although real ESP32 strap pins
  are latched during reset.
- No SimulIDE shared-memory action currently configures strap mode or models
  reset-time strap sampling.
- Direct ELF loading bypasses the ROM boot process, so strap mode has limited
  effect in that path.
- The ROM files are not present in this workspace and must be supplied through
  QEMU's firmware search path.

## Conclusion

This is a QEMU property-based strap model. Configure `strap_mode` before
startup, let the external ESP32 ROM inspect `GPIO_STRAP`, and use the derived
`flash_boot_mode` to adjust QEMU peripheral behavior. It is not currently a
physical GPIO/reset sampling model.
