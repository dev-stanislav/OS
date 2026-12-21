/* The two 8259 interrupt controllers and the handlers registered on their
 * 16 lines.  Lines can be shared: every handler is asked. */
#define LOG_CHANNEL "irq"
#include <arch/io.h>
#include <arch/x86.h>
#include <kernel/init.h>
#include <kernel/internal.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>
#include <kernel/time.h>

#define PIC1 0x20
#define PIC2 0xA0
#define NR_IRQS 16

struct irq_action {
    struct irq_action *next;
    irq_handler_t handler;
    void *ctx;
    char name[24];
};
static struct {
    struct irq_action *actions;
    u64 count, spurious;
    u32 unhandled;
} lines[NR_IRQS];
static u16 mask = 0xFFFF;
static unsigned nesting;

static void write_mask(void)
{
    outb(PIC1 + 1, (u8)mask);
    outb(PIC2 + 1, (u8)(mask >> 8));
}

void pic_init(void)
{
    outb(PIC1, 0x11);                   /* initialise, expect ICW4 */
    outb(PIC2, 0x11);
    outb(PIC1 + 1, VEC_IRQ0);           /* vectors 32-39 and 40-47 */
    outb(PIC2 + 1, VEC_IRQ0 + 8);
    outb(PIC1 + 1, 0x04);               /* slave on line 2 */
    outb(PIC2 + 1, 0x02);
    outb(PIC1 + 1, 0x01);               /* 8086 mode */
    outb(PIC2 + 1, 0x01);
    mask = 0xFFFF & ~BIT(2);            /* everything off but the cascade */
    write_mask();
}

void irq_mask(int irq)
{
    if (irq < 0 || irq >= NR_IRQS) return;
    irqflags_t flags = irq_save();
    mask |= (u16)BIT(irq);
    write_mask();
    irq_restore(flags);
}

void irq_unmask(int irq)
{
    if (irq < 0 || irq >= NR_IRQS) return;
    irqflags_t flags = irq_save();
    mask &= (u16)~BIT(irq);
    write_mask();
    irq_restore(flags);
}

bool in_interrupt(void) { return nesting > 0; }

int irq_request(int irq, irq_handler_t handler, void *ctx, const char *name)
{
    if (irq < 0 || irq >= NR_IRQS || irq == 2 || !handler) return -EINVAL;
    struct irq_action *action = kzalloc(sizeof(*action));
    if (!action) return -ENOMEM;
    action->handler = handler;
    action->ctx = ctx;
    strlcpy(action->name, name ?: "?", sizeof(action->name));

    irqflags_t flags = irq_save();
    struct irq_action **link = &lines[irq].actions;
    while (*link) link = &(*link)->next;        /* keep registration order */
    *link = action;
    lines[irq].unhandled = 0;
    irq_restore(flags);
    irq_unmask(irq);
    return 0;
}

void irq_free(int irq, void *ctx)
{
    if (irq < 0 || irq >= NR_IRQS) return;
    irqflags_t flags = irq_save();
    struct irq_action *found = NULL;
    for (struct irq_action **link = &lines[irq].actions; *link; link = &(*link)->next) {
        if ((*link)->ctx != ctx) continue;
        found = *link;
        *link = found->next;
        break;
    }
    if (!lines[irq].actions) {
        mask |= (u16)BIT(irq);
        write_mask();
    }
    irq_restore(flags);
    kfree(found);
}

/* In-service register of both controllers. */
static u16 pic_isr(void)
{
    outb(PIC1, 0x0B);
    outb(PIC2, 0x0B);
    return (u16)(inb(PIC1) | (inb(PIC2) << 8));
}

void irq_dispatch(unsigned irq)
{
    u64 start = ktime_ns();
    nesting++;
    stat_interrupts++;
    /* Lines 7 and 15 also signal "the request went away": nothing is in
     * service then and no EOI is due (except to the master for the slave). */
    if ((irq == 7 || irq == 15) && !(pic_isr() & BIT(irq))) {
        lines[irq].spurious++;
        if (irq == 15) outb(PIC1, 0x20);
        nesting--;
        return;
    }
    lines[irq].count++;
    random_irq_sample(irq);
    bool handled = false;
    for (struct irq_action *a = lines[irq].actions; a; a = a->next)
        handled |= a->handler((int)irq, a->ctx);
    if (irq >= 8) outb(PIC2, 0x20);
    outb(PIC1, 0x20);
    if (!handled) {
        lines[irq].spurious++;
        /* A line nobody answers for would interrupt forever. */
        if (++lines[irq].unhandled >= 1000 || !lines[irq].actions) {
            irq_mask((int)irq);
            kwarn("IRQ %u: nobody handles it, line disabled", irq);
        }
    } else {
        lines[irq].unhandled = 0;
    }
    nesting--;
    sched_irq_time(ktime_ns() - start);
}

static ssize_t sysinfo_irqs(void *buf, size_t size, uintptr_t arg)
{
    (void)arg;
    struct si_irq *out = buf;
    size_t n = 0;
    for (unsigned irq = 0; irq < NR_IRQS; irq++) {
        if (!lines[irq].actions && !lines[irq].count && !lines[irq].spurious) continue;
        if ((n + 1) * sizeof(*out) <= size) {
            struct si_irq *e = &out[n];
            memset(e, 0, sizeof(*e));
            e->irq = irq;
            e->masked = (mask >> irq) & 1;
            irqflags_t flags = irq_save();
            e->count = lines[irq].count;
            e->spurious = lines[irq].spurious;
            for (struct irq_action *a = lines[irq].actions; a; a = a->next) {
                if (e->name[0]) strlcat(e->name, ", ", sizeof(e->name));
                strlcat(e->name, a->name, sizeof(e->name));
            }
            irq_restore(flags);
        }
        n++;
    }
    return (ssize_t)(n * sizeof(*out));
}
static int irq_sysinfo_init(void) { return sysinfo_register(SYSINFO_IRQS, sysinfo_irqs); }
INITCALL_CORE(irq_sysinfo_init);
