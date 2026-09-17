# STM32 file reorganisation (2026-09-13)

Mirrors the xtensa layout under `src/hw/xtensa` (one folder per target device +
one common folder). New folders created under `src/hw/arm`:

- `src/hw/arm/stm32f10xx/`  — stm32f10xx SoC device
- `src/hw/arm/stm32_common/` — shared STM32 building blocks

## Moved into src/hw/arm/stm32f10xx/

| From | To |
|------|----|
| src/hw/arm/stm32f10xx.c | src/hw/arm/stm32f10xx/stm32f10xx.c |
| src/hw/arm/stm32_rcc.c   | src/hw/arm/stm32f10xx/stm32_rcc.c |
| src/hw/arm/stm32_flash.c | src/hw/arm/stm32f10xx/stm32_flash.c |
| src/hw/timer/stm32_timer.c | src/hw/arm/stm32f10xx/stm32_timer.c |
| src/include/hw/arm/stm32f10xx.h | src/hw/arm/stm32f10xx/stm32f10xx.h |

## Moved into src/hw/arm/stm32_common/

| From | To |
|------|----|
| src/hw/arm/stm32_clktree.c | src/hw/arm/stm32_common/stm32_clktree.c |
| src/include/hw/arm/stm32_clktree.h | src/hw/arm/stm32_common/stm32_clktree.h |
| src/hw/misc/stm32_rcc.c | src/hw/arm/stm32_common/stm32_rcc.c |

## Moved into src/hw/arm/stm32f2xx/

| From | To |
|------|----|
| src/hw/arm/stm32_common/stm32f2xx_adc.c | src/hw/arm/stm32f2xx/stm32f2xx_adc.c |
| src/hw/arm/stm32_common/stm32f2xx_spi.c | src/hw/arm/stm32f2xx/stm32f2xx_spi.c |
| src/hw/arm/stm32_common/stm32f2xx_syscfg.c | src/hw/arm/stm32f2xx/stm32f2xx_syscfg.c |
| src/hw/arm/stm32_common/stm32f2xx_timer.c | src/hw/arm/stm32f2xx/stm32f2xx_timer.c |
| src/hw/arm/stm32_common/stm32f2xx_usart.c | src/hw/arm/stm32f2xx/stm32f2xx_usart.c |

## Moved into src/hw/arm/stm32f4xx/

| From | To |
|------|----|
| src/hw/arm/stm32_common/stm32f4xx_exti.c | src/hw/arm/stm32f4xx/stm32f4xx_exti.c |
| src/hw/arm/stm32_common/stm32f4xx_syscfg.c | src/hw/arm/stm32f4xx/stm32f4xx_syscfg.c |

## Moved into src/hw/arm/stm32l4x5/

| From | To |
|------|----|
| src/hw/arm/stm32_common/stm32l4x5_exti.c | src/hw/arm/stm32l4x5/stm32l4x5_exti.c |
| src/hw/arm/stm32_common/stm32l4x5_gpio.c | src/hw/arm/stm32l4x5/stm32l4x5_gpio.c |
| src/hw/arm/stm32_common/stm32l4x5_rcc.c | src/hw/arm/stm32l4x5/stm32l4x5_rcc.c |
| src/hw/arm/stm32_common/stm32l4x5_syscfg.c | src/hw/arm/stm32l4x5/stm32l4x5_syscfg.c |
| src/hw/arm/stm32_common/stm32l4x5_usart.c | src/hw/arm/stm32l4x5/stm32l4x5_usart.c |

## Notes

- The f2xx / f4xx / l4x5 files are NOT currently built (absent from every
  `.pro`). They reference headers (`hw/gpio/stm32l4x5_gpio.h`,
  `hw/adc/stm32f2xx_adc.h`, etc.) that do not exist in this tree, so they are
  dead/upstream leftovers kept for future use.
- No `.pro` files or `#include` lines were changed in this step (deferred).
  Includes referencing the old paths, e.g. `hw/arm/stm32f10xx.h` and
  `hw/arm/stm32_clktree.h`, will need updating to the new locations.