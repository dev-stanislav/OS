/* Interrupt lines: shared handlers, unhandled and spurious interrupts.  The
 * interrupts are raised with the INT instruction on the line's vector, which
 * takes exactly the path of a hardware interrupt. */
#include <arch/x86.h>
#include <kernel/internal.h>
#include <kernel/irq.h>
#include <kernel/ktest.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>

#define TEST_IRQ 13             /* legacy FPU error line: no device uses it */

static volatile int calls_a, calls_b;
static volatile bool claim_a, claim_b, context_ok;
static int cookie_a, cookie_b;

static bool handler_a(int irq, void *ctx)
{
    context_ok = irq == TEST_IRQ && ctx == &cookie_a && in_interrupt() && !irqs_enabled();
    calls_a++;
    return claim_a;
}
static bool handler_b(int irq, void *ctx)
{
    (void)irq;
    if (ctx == &cookie_b) calls_b++;
    return claim_b;
}
static void raise_test_irq(void) { __asm__ volatile("int $45"); }       /* 32 + 13 */

static bool find_irq(unsigned irq, struct si_irq *out)
{
    struct si_irq table[16];
    /* Ask for the size first, as user programs do. */
    ssize_t need = irq_sysinfo(NULL, 0, 0);
    if (need < 0 || (size_t)need > sizeof(table) || need % sizeof(table[0])) return false;
    if (irq_sysinfo(table, sizeof(table), 0) != need) return false;
    for (size_t i = 0; i < (size_t)need / sizeof(table[0]); i++) {
        if (table[i].irq != irq) continue;
        *out = table[i];
        return true;
    }
    return false;
}

KTEST(irq_shared_handlers)
{
    struct si_irq before = {0}, after = {0};
    KEXPECT_EQ(irq_request(2, handler_a, NULL, "cascade"), -EINVAL);
    KEXPECT_EQ(irq_request(16, handler_a, NULL, "x"), -EINVAL);
    KEXPECT_EQ(irq_request(-1, handler_a, NULL, "x"), -EINVAL);
    KEXPECT_EQ(irq_request(TEST_IRQ, NULL, NULL, "x"), -EINVAL);

    calls_a = calls_b = 0;
    claim_a = true, claim_b = false;
    KEXPECT_EQ(irq_request(TEST_IRQ, handler_a, &cookie_a, "ktest-a"), 0);
    KEXPECT_EQ(irq_request(TEST_IRQ, handler_b, &cookie_b, "ktest-b"), 0);
    KEXPECT(find_irq(TEST_IRQ, &before));
    KEXPECT(!strcmp(before.name, "ktest-a, ktest-b"));
    KEXPECT_EQ(before.masked, 0);

    /* Every handler on the line is asked, in thread context nothing runs. */
    KEXPECT(!in_interrupt());
    raise_test_irq();
    KEXPECT(!in_interrupt() && irqs_enabled());
    KEXPECT(calls_a == 1 && calls_b == 1 && context_ok);
    /* Nobody claims it: counted as spurious, the line stays usable. */
    claim_a = false;
    raise_test_irq();
    KEXPECT(calls_a == 2 && calls_b == 2);
    KEXPECT(find_irq(TEST_IRQ, &after));
    KEXPECT_EQ(after.count, before.count + 2);
    KEXPECT_EQ(after.spurious, before.spurious + 1);
    KEXPECT_EQ(after.masked, 0);

    /* Removing one handler leaves the other. */
    irq_free(TEST_IRQ, &cookie_a);
    raise_test_irq();
    KEXPECT(calls_a == 2 && calls_b == 3);
    KEXPECT(find_irq(TEST_IRQ, &after) && !strcmp(after.name, "ktest-b"));
    irq_free(TEST_IRQ, &cookie_b);
    irq_free(TEST_IRQ, &cookie_b);              /* twice is harmless */
    KEXPECT(find_irq(TEST_IRQ, &after));
    KEXPECT_EQ(after.masked, 1);                /* an unused line is masked */
    KEXPECT_EQ(after.name[0], 0);
}

KTEST(irq_spurious_irq7_is_ignored)
{
    /* With nothing in service on line 7 the controller meant "false alarm":
     * handlers are not called and no acknowledge is sent. */
    struct si_irq before = {0}, after = {0};
    calls_a = 0;
    claim_a = true;
    bool had = find_irq(7, &before);
    KEXPECT_EQ(irq_request(7, handler_a, &cookie_a, "ktest-7"), 0);
    __asm__ volatile("int $39");
    KEXPECT_EQ(calls_a, 0);
    KEXPECT(find_irq(7, &after));
    KEXPECT_EQ(after.spurious, (had ? before.spurious : 0) + 1);
    KEXPECT_EQ(after.count, had ? before.count : 0);
    irq_free(7, &cookie_a);
    /* The timer still ticks: the controllers were not confused. */
    u64 start = ktime_ns();
    msleep(12);
    KEXPECT(ktime_ns() - start < 100 * NSEC_PER_MSEC);
}
