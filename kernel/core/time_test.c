/* Clocks and timers. */
#include <arch/cpu.h>
#include <kernel/internal.h>
#include <kernel/irq.h>
#include <kernel/ktest.h>
#include <kernel/sched.h>
#include <kernel/time.h>

KTEST(time_monotonic_and_delay)
{
    u64 previous = ktime_ns();
    for (int i = 0; i < 1000; i++) {
        u64 now = ktime_ns();
        KEXPECT(now >= previous);
        previous = now;
    }
    u64 start = ktime_ns();
    udelay(3000);
    u64 elapsed = ktime_ns() - start;
    KEXPECT(elapsed >= 3000 * NSEC_PER_USEC && elapsed < 60 * NSEC_PER_MSEC);
    /* Also with interrupts off, where no tick can help. */
    irqflags_t flags = irq_save();
    start = ktime_ns();
    udelay(2000);
    elapsed = ktime_ns() - start;
    irq_restore(flags);
    KEXPECT(elapsed >= 2000 * NSEC_PER_USEC && elapsed < 60 * NSEC_PER_MSEC);
}

static volatile u64 fired_at;
static volatile int fired;
static void record(struct ktimer *t)
{
    (void)t;
    fired_at = ktime_ns();
    fired++;
}
static void periodic(struct ktimer *t)
{
    if (++fired < 4) ktimer_start(t, t->deadline + 8 * NSEC_PER_MSEC);
}

KTEST(time_ktimer_fires_once_not_early)
{
    struct ktimer timer;
    ktimer_init(&timer, record);
    fired = 0;
    u64 deadline = ktime_ns() + 15 * NSEC_PER_MSEC;
    ktimer_start(&timer, deadline);
    msleep(40);
    KEXPECT_EQ(fired, 1);
    KEXPECT(fired_at >= deadline && fired_at < deadline + 30 * NSEC_PER_MSEC);
    KEXPECT(!ktimer_cancel(&timer));
    msleep(20);
    KEXPECT_EQ(fired, 1);
}

KTEST(time_ktimer_cancel_and_rearm)
{
    struct ktimer timer, second;
    ktimer_init(&timer, record);
    ktimer_init(&second, record);
    fired = 0;
    KEXPECT(!ktimer_cancel(&timer));            /* never started */
    ktimer_start(&timer, ktime_ns() + 10 * NSEC_PER_MSEC);
    KEXPECT(ktimer_cancel(&timer));
    KEXPECT(!ktimer_cancel(&timer));
    msleep(25);
    KEXPECT_EQ(fired, 0);
    /* Starting again moves the deadline instead of queueing twice. */
    ktimer_start(&timer, ktime_ns() + 200 * NSEC_PER_MSEC);
    ktimer_start(&timer, ktime_ns() + 10 * NSEC_PER_MSEC);
    ktimer_start(&second, ktime_ns() + 5 * NSEC_PER_MSEC);
    msleep(30);
    KEXPECT_EQ(fired, 2);
    KEXPECT(!ktimer_cancel(&timer) && !ktimer_cancel(&second));
    /* A deadline in the past fires at the next tick. */
    ktimer_start(&timer, 0);
    msleep(10);
    KEXPECT_EQ(fired, 3);
}

KTEST(time_ktimer_rearms_itself)
{
    struct ktimer timer;
    ktimer_init(&timer, periodic);
    fired = 0;
    u64 start = ktime_ns();
    ktimer_start(&timer, start + 8 * NSEC_PER_MSEC);
    for (int i = 0; i < 50 && fired < 4; i++) msleep(4);
    u64 elapsed = ktime_ns() - start;
    KEXPECT_EQ(fired, 4);
    KEXPECT(elapsed >= 32 * NSEC_PER_MSEC && elapsed < 150 * NSEC_PER_MSEC);
    KEXPECT(!ktimer_cancel(&timer));
}

KTEST(time_wall_clock)
{
    struct ktm tm;
    s64 now = realtime_ns();
    KEXPECT(now > 1600000000ll * (s64)NSEC_PER_SEC);       /* after 2020 */
    msleep(5);
    KEXPECT(realtime_ns() > now);

    /* Setting the clock reaches the CMOS clock and reads back. */
    s64 target = 1234567890ll * (s64)NSEC_PER_SEC;          /* 2009-02-13 23:31:30 */
    realtime_set(target);
    s64 delta = realtime_ns() - target;
    KEXPECT(delta >= 0 && delta < (s64)NSEC_PER_SEC);
    KEXPECT(rtc_read(&tm));
    KEXPECT_EQ(tm.year, 2009);
    KEXPECT_EQ(tm.month, 2);
    KEXPECT_EQ(tm.day, 13);
    KEXPECT_EQ(tm.hour, 23);
    KEXPECT_EQ(tm.minute, 31);
    KEXPECT(tm.second >= 30 && tm.second <= 32);
    realtime_set(now + (realtime_ns() - target));
    delta = realtime_ns() - now;
    KEXPECT(delta >= 0 && delta < (s64)NSEC_PER_SEC);
}
