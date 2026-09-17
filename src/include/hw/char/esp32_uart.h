#pragma once
/* Shim for ESP8266 (SimulIDE-qemu uses hw/char/esp32_uart.h).
 * qemu_simulide_qt carries the newer SimulIDE-aware UART at
 * hw/xtensa/esp32/esp32_uart.h (extra tx_timer/frame_time_ns).
 * Forward to it so there is a single ESP32UARTState definition. */
#include "hw/xtensa/esp32/esp32_uart.h"
