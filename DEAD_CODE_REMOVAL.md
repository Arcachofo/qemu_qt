# Dead code removal report (2026-09-13)

Removed **973** `.c` source files that were **never compiled** (absent from every
`libs/*.pro` / `app-*.pro` SOURCES list) and unrelated to the SimulIDE targets
(STM32 + ESP32/XTENSA).

No `.pro` files were edited. No headers were deleted. Build verified with a full
clean rebuild of both `qemu-system-arm` and `qemu-system-xtensa`.

## Kept (explicitly excluded)

- `src/hw/arm/stm32f10xx/`, `stm32_common/`, `stm32f2xx/`, `stm32f4xx/`, `stm32l4x5/`
- Everything under `src/hw/xtensa/` (esp32, esp32s3, esp32c3, esp8266, esp_common, boards/cores)
- Everything under `src/target/xtensa/` (incl. `core-esp32/`, `core-esp32s3/` `.inc.c` files)
- The ARM `virt` machine and its deps (`virt.c`, `virt-acpi-build.c`, `smmuv3.c`, `smmu-common.c`)
- All compiled files listed in any `.pro`

## Removed by category

| Category | Files |
|----------|-------|
| `subprojects/berkeley-softfloat-3/` + `berkeley-testfloat-3/` (unused; QEMU uses `fpu/softfloat.c`) | 455 |
| `hw/misc/` (unbuilt peripherals) | 80 |
| `stubs/` (40 of 46, unbuilt) | 40 |
| `hw/display/` | 25 |
| `hw/timer/` | 24 |
| `hw/net/` | 28 |
| `hw/char/` | 21 |
| `hw/pci-host/` | 20 |
| `hw/intc/`, `hw/i2c/`, `hw/dma/`, `hw/audio/`, `hw/acpi/`, `hw/9pfs/`, `hw/ssi/`, `hw/nvram/`, `disas/` (non-arm/xtensa), `contrib/plugins/`, `hw/ipmi/`, `hw/remote/`, `hw/isa/`, `hw/ide/`, `hw/gpio/`, `hw/usb/`, `hw/input/`, `hw/block/`, `hw/xen/`, `hw/tpm/`, `hw/core/`, `hw/watchdog/`, `hw/sd/`, `hw/nubus/`, `hw/misc/macio/`, `hw/arm/` (bcm2835, collie, omap_sx1, strongarm), `hw/net/fsl_etsec/`, `hw/fsi/`, `hw/cpu/`, `hw/virtio/`, `hw/rtc/`, `hw/scsi/`, `hw/smbios/`, `hw/mem/`, `hw/adc/`, `fsdev/`, `semihosting/`, `hw/s390x/`, `hw/pci-bridge/`, `hw/pci/`, `hw/mips/`, `hw/loongarch/`, `hw/i386/kvm/`, `system/` (device_tree-stub.c), `gdbstub/` (user.c), `accel/` (accel-user.c), `backends/` (hostmem-epc.c), `replay/` | rest |

Empty directories left behind after deletion were removed (`hw/ipmi`, `hw/xen`,
`hw/tpm`, `hw/9pfs`, `hw/loongarch`, `hw/adc`, `hw/isa`, `hw/dma`,
`hw/misc/macio`, `hw/nubus`, `hw/s390x`, `hw/remote`, `hw/fsi`, `hw/mips`,
`hw/net/fsl_etsec`, `contrib/plugins`, `include/hw/dma`, `include/hw/watchdog`).

## Safety checks performed

- Confirmed none of the deleted files are referenced by any `.pro`.
- Confirmed no compiled `.c` file `#include`s a deleted file.
- Confirmed deleted files were all `.c` (no headers touched).
- Full clean rebuild + launch of both binaries succeeded.