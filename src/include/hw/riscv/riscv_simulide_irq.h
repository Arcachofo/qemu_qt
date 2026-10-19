#pragma once

#include <stdbool.h>
#include <stdint.h>

/* A machine-specific hook may consume shared-arena interrupts before the
 * generic RISC-V external-interrupt fallback handles them. */
bool riscv_simulide_irq_dispatch(uint64_t irq_number, uint64_t irq_level);
