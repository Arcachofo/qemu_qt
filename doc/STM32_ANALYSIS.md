# STM32 Implementation Analysis

**Date:** 2026-09-20

## 1. Scope

STM32 support in this tree (`qemu_qt`, QEMU built as Qt/qmake project for
SimulIDE) lives under `src/hw/arm/stm32*/` and is linked into
`qemu-system-arm` via `libs/qemu-arm-softmmu/qemu-arm-softmmu.pro`.
Reorg history: `src/hw/arm/STM32_REORG.md` (2026-09-13).

## 2. Built vs. dead code

Only 5 STM32 files are compiled
(`libs/qemu-arm-softmmu/qemu-arm-softmmu.pro:86-90`):

| File | Provides |
|---|---|
| `src/hw/arm/stm32f10xx/stm32f10xx.c` | `stm32f1xx-soc` QOM type + `stm32-f10xx` machine |
| `src/hw/arm/stm32f10xx/stm32_timer.c` | 8x general-purpose timers (`stm32-timer`) |
| `src/hw/arm/stm32f10xx/stm32_rcc.c` | F1 RCC (`stm32-rcc`) + HCLK/PCLK update path |
| `src/hw/arm/stm32f10xx/stm32_flash.c` | Flash memory (`stm32-flash`) + regs (`stm32-flash-regs`) |
| `src/hw/arm/stm32_common/stm32_clktree.c/.h` | Bespoke `Clk` clock-tree (Beckus) |

Not built (dead / future use, ~4.8 kLOC total):

- `src/hw/arm/stm32f2xx/`: `stm32f2xx_adc.c`, `stm32f2xx_spi.c`,
  `stm32f2xx_syscfg.c`, `stm32f2xx_timer.c`, `stm32f2xx_usart.c`
- `src/hw/arm/stm32f4xx/`: `stm32f4xx_exti.c`, `stm32f4xx_syscfg.c`
- `src/hw/arm/stm32l4x5/`: `stm32l4x5_exti.c`, `stm32l4x5_gpio.c`,
  `stm32l4x5_rcc.c`, `stm32l4x5_syscfg.c`, `stm32l4x5_usart.c`
- `src/hw/arm/stm32_common/stm32_rcc.c`: upstream Cardenas reset/enable-only RCC

These reference headers that do not exist in this tree
(`hw/adc/stm32f2xx_adc.h`, `hw/misc/stm32f4xx_exti.h`,
`hw/gpio/stm32l4x5_gpio.h`, `hw/misc/stm32l4x5_rcc*.h`, ...), so they
cannot be enabled by just adding them to a `.pro` file. Any F2/F4/L4
bring-up is a port, not a flag flip.

## 3. Live F1 SoC architecture

Machine: `stm32-f10xx` (`stm32f10xx.c:417-425`).
SoC: `stm32f1xx-soc` (`TYPE_STM32F1XX_SOC`), Cortex-M3 via `ARMv7MState`.

```
stm32_f10xx_init_machine()
 +-- qdev_new(stm32f1xx-soc): cpu-type=cortex-m3, flash/ram/osc from model table
 +-- sysbus_realize -> stm32f10xx_soc_realize()
      +-- SRAM @0x20000000 (ram_size from model)
      +-- Flash @0x08000000 (pflash drive) + alias @0x00000000
      +-- ARMv7M (num-irq=61, bitband, cpuclk=sysclk, refclk=sysclk/8)
      +-- ioMem @0x40000000 size 0x23400 -> readReg()/writeReg() to SimulIDE
      +-- stm32-rcc @0x40021000, IRQ STM32_RCC_IRQ
      +-- stm32-timer x8 (TIM1 0x40012C00, TIM2 0x40000000, ... TIM8 0x40013400)
      +-- stm32-flash-regs @0x40022000
```

Model table (`stm32_f10xx_get_model`, keyed off `m_arena->regData`):
F101/F102/F103 x density -> osc 4.5/6/8 MHz, flash 16-512 KB, RAM 6-64 KB.

### 3.1 Hybrid co-simulation split

- QEMU owns: CPU/NVIC/SysTick, RCC clock math, TIM counters + IRQs,
  flash array.
- SimulIDE owns: GPIO, UART, SPI, I2C, ADC, AFIO/EXTI. Any access to
  `0x40000000` outside RCC/TIM/flash-regs windows goes through the
  shared-memory arena (`src/system/simuliface.{h,c}`):
  `stm32_ioMem_read/write -> readReg(offset)/writeReg(offset, data)`,
  actions `SIM_READ/SIM_WRITE/SIM_FREQ/SIM_EVENT/SIM_INTERRUPT`, IRQ
  back-channel via `m_arena->irqNumber/irqLevel -> setInterrupt()`.
- TIM capture/compare pin toggles are pushed out the same way
  (`Stm32_channel_setPin -> writeReg(iomem.addr, ch|state)`).
- RCC pushes clock changes out (`SIM_FREQ` with PCLK1/2, plus
  `updtCpuFreqHz(hclk)` -> `ps_per_inst`, `loop_timeout_ns`).

### 3.2 Clock tree

`stm32_clktree.{c,h}` implements a `Clk` DAG: enable flag, mult/div,
selected input, user IRQ list, recursive freq propagation:

```
HSI/HSE/LSE/LSI -> HSI/2, HSE/2, HSE/128 -> PLLXTPRE -> PLL
  -> SYSCLK (HSI/HSE/PLL mux) -> HCLK (HPRE) -> PCLK1/PCLK2 (PPRE1/2)
  -> PERIPHCLK[GPIOx, AFIO, UARTx, TIMx, ADCx, RTC, DAC, CRC, DMA1]
```

F1 RCC (`stm32f10xx/stm32_rcc.c`) decodes CR/CFGR/BDCR/CSR/APB1ENR/APB2ENR/
AHBENR per RM0008, drives the tree, and fires `hclk_upd_irq_handler` on
HCLK change. TIM input freq = `2*PCLK/(PSC+1)` (`stm32_timer.c:338`,
hardware x2 rule when APB prescaler != 1).

### 3.3 Flash

`stm32_flash.c`: RAM-backed ROM device at `base_address`, `blk_pread`
image load, SP/PC capture, legacy reset writes `R13/R15 + thumb`.
Control regs (ACR/KEYR/OPTKEYR/SR/CR/AR/OBR/WRPR): KEYR unlock
`0x45670123/0xCDEF89AB`, PG/PER/MER/STRT handling, 1 KB page erase,
read-only toggling of the flash MemoryRegion.

### 3.4 Timers

`stm32_timer.c` (856 lines, modified by Santiago Gonzalez 2025):
`ptimer` counter + 4 channels each with a `QEMUTimer` match event.
Implements CR1/CR2/SMCR/DIER/SR/EGR/CCMR1-2/CCER/CNT/PSC/ARR/RCR/CCR1-4/
BDTR/DCR/DMAR (basic/up-down, one-shot, OCM frozen/active/toggle/forced/
PWM1-2). UIF -> `qemu_set_irq`. Clock input via clktree user IRQ.

## 4. Findings / tech debt

1. Stale includes after reorg: e.g. `stm32_clktree.c:22` still includes
   `hw/arm/stm32f10xx/stm32f10xx.h` and `hw/arm/stm32_common/stm32_rcc.c`
   includes `hw/misc/stm32_rcc.h` (missing). New locations are
   `hw/arm/stm32f10xx/stm32f10xx.h` and
   `hw/arm/stm32_common/stm32_clktree.h` — `STM32_REORG.md:61-62`
   already flags this as deferred.
2. QOM name collision latent: F1 RCC registers `"stm32-rcc"`;
   the dead upstream `stm32_common/stm32_rcc.c` registers
   `TYPE_STM32_RCC` too. Building both would duplicate the type.
3. `flash-regs` device is created (`stm32f10xx.c:383-384`) with
   `qdev_new` + `sysbus_mmio_map` but never `sysbus_realize`d,
   unlike RCC/timers — reset/realize path is suspect.
4. Singletons (`Stm32F1xxState *mcu`, `Stm32Flash *flash`), no `VMState`
   on SoC/RCC/TIM — no migration, no multi-instance.
5. `SYSCLK_FRQ 24 MHz` init + `ps_per_inst`/`loop_timeout_ns` coupling in
   `simuliface.c:117-132` ties emulated instruction timing to the HCLK
   IRQ round-trip; a `FIXME simulation run slow` note remains in
   `stm32_rcc.c:716`.

## 5. Suggested next steps

- A (low risk): fix F1 include paths, realize `flash-regs` properly,
  add a `stm32-f10xx` boot smoke test (RCC switch updates
  `ps_per_inst`, TIM IRQ fires).
- B: port needed F2/F4/L4 peripherals one by one onto the
  `readReg/writeReg` arena model instead of reviving upstream logic.
- C: migrate the bespoke clktree to QEMU `hw/clock.h` (the dead L4 RCC
  already uses it) — larger refactor.
