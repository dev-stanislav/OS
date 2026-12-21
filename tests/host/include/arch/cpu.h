/* Host replacement for <arch/cpu.h>: interrupts are a simulated flag. */
#pragma once

#include <kernel/types.h>

typedef uintptr_t irqflags_t;
extern bool host_irqs_enabled;

static inline irqflags_t irq_save(void)
{
    irqflags_t flags = host_irqs_enabled;
    host_irqs_enabled = false;
    return flags;
}
static inline void irq_restore(irqflags_t flags) { host_irqs_enabled = flags != 0; }
static inline bool irqs_enabled(void) { return host_irqs_enabled; }
static inline void irq_enable(void) { host_irqs_enabled = true; }
static inline void irq_disable(void) { host_irqs_enabled = false; }
static inline void cpu_idle(void) {}
static inline void cpu_relax(void) {}
static inline bool cpu_has(u32 feature) { (void)feature; return false; }
