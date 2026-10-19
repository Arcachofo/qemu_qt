/*
 * Minimal RISC-V interrupt handoff for qemu_qt's shared arena.
 *
 * This provides the common machine-external interrupt input for RISC-V
 * system targets. A SoC-specific interrupt matrix can replace this mapping
 * when a board model is added.
 */

#include "qemu/osdep.h"
#include "hw/irq.h"
#include "hw/qdev-core.h"
#include "hw/riscv/riscv_simulide_irq.h"
#include "sysemu/cpus.h"
#include "system/simuliface.h"
#include "target/riscv/cpu.h"

__attribute__((weak)) bool riscv_simulide_irq_dispatch(uint64_t irq_number,
                                                       uint64_t irq_level)
{
    (void)irq_number;
    (void)irq_level;
    return false;
}

void setInterrupt(void)
{
    if (!m_arena || !m_arena->irqNumber) {
        return;
    }

    if (riscv_simulide_irq_dispatch(m_arena->irqNumber, m_arena->irqLevel)) {
        m_arena->irqNumber = 0;
        return;
    }

    CPUState *cs = qemu_get_cpu(0);
    if (cs) {
        qemu_irq irq = qdev_get_gpio_in(DEVICE(cs), IRQ_M_EXT);
        qemu_set_irq(irq, m_arena->irqLevel != 0);
    }

    m_arena->irqNumber = 0;
}
