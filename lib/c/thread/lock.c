#include "libc.h"

void __lock_slow(lock_t *l)
{
    /* The holder is usually about to finish, but there is only one CPU: a
     * short spin would only waste the time slice, so sleep at once. */
    while (__atomic_exchange_n(l, 2, __ATOMIC_ACQUIRE)) futex_wait(l, 2, 0);
}

int __abs_to_rel(clockid_t clock, const struct timespec *abstime, struct timespec *rel)
{
    struct timespec now;
    if (abstime->tv_nsec < 0 || abstime->tv_nsec >= 1000000000) return -EINVAL;
    SC(SYS_clock_gettime, clock, &now);
    rel->tv_sec = abstime->tv_sec - now.tv_sec;
    rel->tv_nsec = abstime->tv_nsec - now.tv_nsec;
    if (rel->tv_nsec < 0) rel->tv_sec--, rel->tv_nsec += 1000000000;
    return rel->tv_sec < 0 || (!rel->tv_sec && !rel->tv_nsec) ? -ETIMEDOUT : 0;
}
