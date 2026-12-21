/* Monotonic and wall-clock time, one-shot timers, delays. */
#define LOG_CHANNEL "time"
#include <arch/cpu.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/time.h>

static list_t timers = LIST_INIT(timers);       /* sorted by deadline */
static s64 realtime_offset;                     /* unix ns at boot */

u64 ktime_ns(void) { return clock_ns(); }
s64 realtime_ns(void) { return realtime_offset + (s64)ktime_ns(); }

void realtime_set(s64 unix_ns)
{
    struct ktm tm;
    realtime_offset = unix_ns - (s64)ktime_ns();
    s64 seconds = unix_ns / (s64)NSEC_PER_SEC;
    unix_to_ktm(seconds, &tm);
    /* The CMOS clock has a two-digit year and a century byte. */
    if (tm.year >= 1970 && tm.year < 2200) rtc_write(&tm);
}

void udelay(u32 us) { clock_delay(us); }

void ktimer_start(struct ktimer *timer, u64 deadline_ns)
{
    irqflags_t flags = irq_save();
    list_remove(&timer->node);
    timer->deadline = deadline_ns;
    struct ktimer *t;
    list_for_each(t, &timers, node)
        if (t->deadline > deadline_ns) break;
    list_insert_before(&t->node, &timer->node);
    irq_restore(flags);
}

bool ktimer_cancel(struct ktimer *timer)
{
    irqflags_t flags = irq_save();
    bool pending = list_linked(&timer->node);
    list_remove(&timer->node);
    irq_restore(flags);
    return pending;
}

/* Timer interrupt: expired timers first (they wake sleepers), then the
 * scheduler decides whether the running thread should make room. */
static void tick(void)
{
    u64 now = ktime_ns();
    while (!list_empty(&timers)) {
        struct ktimer *t = list_first(&timers, struct ktimer, node);
        if (t->deadline > now) break;
        list_remove(&t->node);
        t->fn(t);                       /* may re-arm itself */
    }
    sched_tick(now);
}

void time_init(void)
{
    struct ktm tm;
    clock_init(tick);
    if (rtc_read(&tm)) {
        realtime_offset = ktm_to_unix(&tm) * (s64)NSEC_PER_SEC - (s64)ktime_ns();
        kinfo("%04d-%02d-%02d %02d:%02d:%02d UTC, clock source %s", tm.year, tm.month, tm.day,
              tm.hour, tm.minute, tm.second, clock_name());
    } else {
        kwarn("the CMOS clock holds no valid date");
    }
}
