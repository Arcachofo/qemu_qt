# ESP8266 SimulIDE first milestone

## Scope

This milestone adds an ESP-12E / NodeMCU-style ESP8266 QEMU component for basic
digital GPIO, UART0, GPIO16, software-PWM workloads, and Wi-Fi station
networking. It targets firmware compiled for ESP8266 Arduino Core **3.1.2**,
using the **NodeMCU 1.0 (ESP-12E Module)** board profile. It starts the existing
`esp8266-simul` machine with `-kernel`; the machine handles Xtensa ELF, raw
IRAM, and Espressif E9 images.

ADC/A0 sampling, external SPI/I2C, UART1/Serial1, and GPIO interrupt delivery to
guest handlers are outside this milestone. GPIO input is sampled when guest
software reads the GPIO input register. Software PWM is represented by the
firmware's timed GPIO transitions, not by a separately modeled PWM peripheral.
The Wi-Fi status and its remaining limitations are documented in
`doc/ESP8266_WIFI_STATUS.md`.

## Bridge architecture

The implementation uses the existing shared-arena `SIM_READ` / `SIM_WRITE`
protocol documented in `PROJECT_REPORT.md`. It does not use the removed legacy
ESP32 bridge.

- QEMU's ESP8266 GPIO model forwards output/direction changes and reads circuit
  input through `readReg()` / `writeReg()` in `src/hw/xtensa/esp8266/esp8266_gpio.c`.
- ESP8266 IO_MUX writes are stored in QEMU for guest readback and forwarded to
  the simulator. The RTC GPIO OUT/ENABLE/IN registers are bridged for GPIO16.
- The SimulIDE `Esp8266Gpio` module owns circuit pin state and samples input
  pins and applies IO_MUX weak pull-ups. Its bridge address window is
  `0x300–0x8ff`, covering GPIO, RTC GPIO (`0x768`, `0x774`, `0x78c`), and
  IO_MUX (`0x804–0x840`). IO_MUX function 0 on GPIO1/GPIO3 keeps UART0
  ownership, so later GPIO writes cannot force the UART pads back to input.
- UART0 TX uses the existing shared UART register bridge. UART RX bytes use the
  shared interrupt slot and are inserted into the existing ESP32-compatible
  UART model's RX FIFO; the ESP8266 machine dispatches that slot to its UARTs.

## SimulIDE component

The `Esp8266` item is registered under `Micro/Espressif`. Its package is
`resources/data/ESP/esp8266/esp8266.package`, exposing the commonly used
NodeMCU aliases alongside the GPIO numbers:

| Board label | GPIO |
|---|---:|
| D0–D8 | 16, 5, 4, 0, 2, 14, 12, 13, 15 |
| RX / TX | 3 / 1 |
| G06–G11 | 6, 7, 8, 9, 10, 11 (module flash; G09 is SD_DATA2) |

GPIO16 uses the ESP8266 RTC GPIO registers. A0 is present as an unconnected pin
until ADC sampling is implemented. GPIO6–GPIO11 are exposed on the flash side
and are normally connected to module flash; G09 is the SD_DATA2 pad that was
previously left unconnected.

## Verification

From `qemu_qt/`, run:

```sh
python3 tests/esp8266_bridge_smoke.py
```

The test starts the Xtensa machine with a minimal merged E9 firmware image and a
simulated shared-arena peer. It checks GPIO direction/output, IO_MUX register
bridging and readback, GPIO16 RTC output/input, UART0 TX, and delivery of one
UART0 RX byte. This exercises the E9 load path and QEMU bridge boundary. The
fixture is a synthetic one-segment image rather than a binary produced by
Arduino Core 3.1.2; an Arduino sketch still needs to be exercised in a SimulIDE
circuit.

`tests/esp8266/nodemcu_gpio_uart_pwm.ino` is the manual firmware smoke sketch.
Compile it with the board/core above, load its generated `.bin` into the SimulIDE
component, connect a switch or logic source to D2, and observe D1, D5, and UART0.
Open the component's UART0 serial monitor to see `Serial.println()` output.
`tests/esp8266_component_load.sim2` is a minimal circuit for checking the
component registration and package loading in the built SimulIDE application;
it was opened successfully in headless mode during this implementation.

The Wi-Fi scan/associate/DHCP/DNS/TCP/HTTP path is documented in
`doc/ESP8266_WIFI_STATUS.md`. Its core fixes are committed in `c403b9e` and
`617774f`; the headless harness and sketches remain untracked.

## Relevant implementation files

- `src/hw/xtensa/esp8266/esp8266.c` — machine setup, IO_MUX/RTC register windows,
  UART RX dispatch, and clock initialization.
- `src/hw/xtensa/esp8266/esp8266_gpio.c` — GPIO register bridge, status
  W1TS/W1TC registers, and GPIO16 RTC bridge.
- `src/hw/xtensa/esp8266/esp8266_wifi.c` — ESP8266 Wi-Fi MAC/RF model.
- `src/hw/xtensa/esp_common/esp_wifi_net.c` — shared 802.11 AP and packet model.
- `../simulide/src/microsim/cores/qemu/esp8266/esp8266.cpp` — SimulIDE component,
  firmware launch arguments, package pins, and UART0 setup.
- `../simulide/src/microsim/cores/qemu/esp8266/esp8266gpio.cpp` — simulator-side
  GPIO, IO_MUX ownership, and RTC GPIO pin state.
- `tests/esp8266_bridge_smoke.py` — shared-arena regression test.
- `doc/ESP8266_WIFI_STATUS.md` — Wi-Fi verification status.
