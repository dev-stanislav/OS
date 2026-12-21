/* Clocks, sleeping and timers. */
#pragma once

#include <kernel/list.h>
#include <kernel/types.h>
#include <minios/time.h>

#define NSEC_PER_USEC 1000ull
#define NSEC_PER_MSEC 1000000ull
#define NSEC_PER_SEC 1000000000ull
#define HZ 250                          /* scheduler tick */

u64 ktime_ns(void);                     /* monotonic, since boot */
s64 realtime_ns(void);                  /* unix time in ns (UTC) */
void realtime_set(s64 unix_ns);         /* also updates the RTC */

void thread_sleep_ns(u64 ns);           /* uninterruptible */
int thread_sleep_interruptible(u64 ns); /* 0 or -EINTR */
static inline void msleep(u32 ms) { thread_sleep_ns(ms * NSEC_PER_MSEC); }
void udelay(u32 us);                    /* busy wait, any context */

/* One-shot timers; fn runs in interrupt context and may re-arm itself. */
struct ktimer {
    struct list_node node;
    u64 deadline;
    void (*fn)(struct ktimer *timer);
};
static inline void ktimer_init(struct ktimer *t, void (*fn)(struct ktimer *))
{
    list_init(&t->node);
    t->fn = fn;
}
void ktimer_start(struct ktimer *timer, u64 deadline_ns);  /* re-arms */
bool ktimer_cancel(struct ktimer *timer);                  /* was pending? */

static inline s64 timespec_to_ns(const struct timespec *ts)
{
    return ts->tv_sec * (s64)NSEC_PER_SEC + ts->tv_nsec;
}
struct timespec ns_to_timespec(s64 ns);
static inline bool timespec_valid(const struct timespec *ts)
{
    return ts->tv_sec >= 0 && ts->tv_nsec >= 0 && ts->tv_nsec < (s64)NSEC_PER_SEC;
}
/* Broken-down UTC <-> unix seconds (RTC driver, FAT timestamps). */
struct ktm {
    int year, month, day, hour, minute, second, weekday;    /* month 1..12 */
};
s64 ktm_to_unix(const struct ktm *tm);
void unix_to_ktm(s64 seconds, struct ktm *tm);
