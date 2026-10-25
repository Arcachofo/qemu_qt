# ESP8266 Wi-Fi emulation: status

Last updated: 2026-10-25

## Goal
Make an ESP8266 station sketch associate with the open emulated AP `Simu_Wifi`,
obtain DHCP, resolve DNS, and complete a TCP / HTTP exchange. The historical
headless run used an out-of-tree `wifi_connect.ino`; the current in-tree smoke
sketch is `tests/esp8266/wifi_scan_connect/wifi_scan_connect.ino`.

## Current behaviour: passing
This section describes the historical headless run; the current in-tree sketch
has not been re-run in this pass. A 30 s re-run of the same historical firmware
against the current QEMU build on 2026-10-25 completed 17 HTTP cycles with an
18th in progress. The sketch connects, obtains DHCP, resolves `example.com`,
opens TCP port 80, receives an HTTP 200 response, and reports PASS. The original
25 s headless run completed 26 consecutive test cycles with no resets:

```
Connecting to open AP 'Simu_Wifi'............
Connected; DHCP configuration:
  IP:      192.168.4.15
  Gateway: 192.168.4.2
  Mask:    255.255.255.0
  DNS:     192.168.4.3
  MAC:     18:FE:34:CD:EF:01

--- Traffic test 1 ---
Resolving example.com ...
DNS OK: 104.20.23.154
Connecting TCP port 80 ...
TCP connected in 500 ms
TX: 59/59 request bytes
HTTP status: HTTP/1.1 200 OK
PASS: DNS, TCP TX/RX and successful HTTP response
```

## Key fixes
- **Lost TX completions (DHCP REQUEST never sent).** The NIC tracked only one
  pending LMAC TX entry and completed it 10 ms after the frame was handed to
  `esp_wifi_net`. The synthetic AP answers association immediately, so the guest
  sent the DHCP discover before the assoc completion fired; the discover
  overwrote `tx_entry`. Firmware's active esf (`[lmac_table-0x30+40]`) stayed on
  the assoc frame, and `lmacProcessTXStartData` (`0x40103fb4`) only installs a
  new active esf when the old one is zero. The single completion then left an
  AC's access state stuck at 2, `ppCheckTxIdle` aborted, and the queued REQUEST
  was never transmitted.
  Fix in `esp8266_wifi.c`: a FIFO of pending `{entry, ac, len}` kicks with one
  frame in flight; the next frame is started only after the previous TX-success
  has been processed (`[lmac_table-0x30+40] == 0`), using a short start timer.
- **UART baud / Soft WDT during Serial output.** The shared ESP32 UART model
  selected REF_TICK (1 MHz) when `TICK_REF_ALWAYS_ON` was clear, yielding
  1440 baud on ESP8266 and a 3 s busy-wait in `uart_do_write_char` while
  printing the HTTP preview. Added an `apb-clock` device property; ESP8266 sets
  it so UART0/1 always use the 80 MHz APB clock (115273 baud at CLKDIV 694).
- **TX descriptor length.** Mask the descriptor length with `0x00000fff`
  (bits 12-15 carry flags such as `0xb000` on authentication frames).
- **RX filter banks.** STA matches use bank 0 (`BIT(28)` DA, `BIT(30)` BSSID);
  SoftAP matches use bank 1 (`BIT(29)`, `BIT(31)`); broadcast/multicast
  destinations are accepted.
- **RX control `sig_mode`.** Legacy frames use `sig_mode=0` (previously 1).
- **TX-success / WDEV `0x14`.** Do not write the AC index into
  `ESP8266_WIFI_RX_DONE_REG` (`0x14`); the SDK keeps the last RX node there and
  asserts if it becomes NULL.

## Verified facts
- TX queue model: `lmacTxFrame` stores `{esf, hw_ac, flag=1}` per 36-byte queue
  entry in the runtime-located LMAC table; the kick writes WDEV
  `0x0da4/0x0d94/0x0da0/0x0d98/0x0d90`. `wDev_EnableTransmit` (`0x40103138`)
  is invoked with the queue entry.
- TX start: WDEV status bit 18 -> `lmacProcessTXStartData`; TX success: bit 19
  -> `lmacProcessTxSuccess` (`0x40104160`). Success requires the active esf at
  `[lmac_table-0x30+40]` and access state byte `entry+17 == 2`.
- `lmacRecycleMPDU` clears the active esf; the next queued frame can then be
  started.
- RX path: WDEV ISR -> `wDev_AppendRxBlocks` -> `lmacRxDone` ->
  `pp_post`/`ets_post`; data then flows through `ieee80211_deliver_data` ->
  `ethernet_input` -> `ip4_input` -> `udp_input` -> `dhcp_recv`.
- DHCP negotiation (slirp): offer `192.168.4.15`, gateway `192.168.4.2`,
  DNS `192.168.4.3`; MAC `18:fe:34:cd:ef:01`; AP `10:01:00:c4:0a:56`.

## Remaining guesses / limitations
- WDEV TX-start/TX-success status bit values (18/19) were inferred from SDK
  disassembly, not hardware documentation.
- The 10 ms TX-success delay and 1 ms inter-frame start gap are model
  constants, not measured air time.
- The channel is hardcoded to 1 (`esp8266_wifi.c` realize/reset); the guest
  channel register encoding is still unknown.
- Beacons are dropped (logged as `RX drop, no free node`) when the guest has no
  free RX descriptor; the AP keeps running and this is harmless so far.
- The RX filter-bank split assumes bank 0 = STA and bank 1 = SoftAP; verified
  for this test only.

## Debug code
- The `esp_trace_fns[]` additions and extra function-register traces in
  `src/target/xtensa/op_helper.c` have been reverted; `WIFI_TRACE` is disabled
  again in `esp_wifi_net.c`.
- `LOG_UNIMP` diagnostics remain in `esp8266_wifi.c` (visible only with
  `-d unimp`): `guest TX`, `TX start`, `TX-success precond`, `TX complete`.
- `ESP8266_EXP_NO_TX_SUCCESS` remains as an experiment switch (set to 0).

## Harness
- The historical headless run used an ad-hoc `/tmp/opencode/run_probe9.py`
  harness (fake SimuLIDE arena, slirp user net `192.168.4.0/24`); that harness
  and its `qemu_probe9.log` / `qemu_err9.log` / `writes9.log` are not in the
  tree.
- Build: `make -C build2/libs/qemu-xtensa-softmmu -j$(nproc)` then
  `make -C build2/app-xtensa -j$(nproc)`.
- Firmware: compile
  `tests/esp8266/wifi_scan_connect/wifi_scan_connect.ino` for NodeMCU 1.0;
  the build directory is generated by the Arduino tooling. Disassemble with
  the Arduino ESP8266 `xtensa-lx106-elf-objdump`.
- The shared-arena regression test for the non-Wi-Fi bridge is
  `tests/esp8266_bridge_smoke.py`.

## Next steps
1. Re-run the current in-tree sketch from the SimuLIDE GUI (not only the
   headless arena).
2. Exercise reconnect / AP loss / scan edge cases.
3. Consider gating or trimming the remaining `LOG_UNIMP` TX diagnostics.
4. Add the harness and sketches to version control along with the Wi-Fi
   regression test; the model fixes themselves are in `c403b9e` and `617774f`.
