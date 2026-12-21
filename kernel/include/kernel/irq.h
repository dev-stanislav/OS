/* Hardware interrupts.  Lines may be shared (PCI): every handler on the line
 * is called and returns whether its device had raised the interrupt.  The
 * controller is acknowledged by the core.  Handlers run with interrupts
 * disabled and must not block; defer real work with work_queue(). */
#pragma once

#include <kernel/types.h>

typedef bool (*irq_handler_t)(int irq, void *ctx);

int irq_request(int irq, irq_handler_t handler, void *ctx, const char *name);
void irq_free(int irq, void *ctx);
void irq_mask(int irq);
void irq_unmask(int irq);
bool in_interrupt(void);
