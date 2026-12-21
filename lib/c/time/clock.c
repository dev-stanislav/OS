/* Clocks and sleeping. */
#include "libc.h"
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

int clock_gettime(clockid_t clock, struct timespec *ts) { return (int)SCE(SYS_clock_gettime, clock, ts); }
int clock_settime(clockid_t clock, const struct timespec *ts)
{
    return (int)SCE(SYS_clock_settime, clock, ts);
}
int clock_getres(clockid_t clock, struct timespec *ts) { return (int)SCE(SYS_clock_getres, clock, ts); }

time_t time(time_t *t)
{
    struct timespec ts;
    SC(SYS_clock_gettime, CLOCK_REALTIME, &ts);
    if (t) *t = ts.tv_sec;
    return ts.tv_sec;
}
int gettimeofday(struct timeval *restrict tv, void *restrict tz)
{
    struct timespec ts;
    if (tz) *(struct timezone *)tz = (struct timezone){ 0, 0 };
    if (!tv) return 0;
    if (clock_gettime(CLOCK_REALTIME, &ts)) return -1;
    *tv = (struct timeval){ ts.tv_sec, ts.tv_nsec / 1000 };
    return 0;
}
int settimeofday(const struct timeval *tv, const struct timezone *tz)
{
    (void)tz;                           /* time zones belong to the user space */
    if (!tv) return 0;
    if (tv->tv_usec < 0 || tv->tv_usec >= 1000000) {
        errno = EINVAL;
        return -1;
    }
    struct timespec ts = { tv->tv_sec, tv->tv_usec * 1000 };
    return clock_settime(CLOCK_REALTIME, &ts);
}
clock_t clock(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts)) return -1;
    return (clock_t)(ts.tv_sec * 1000000 + ts.tv_nsec / 1000);
}
int timespec_get(struct timespec *ts, int base)
{
    return base == TIME_UTC && !clock_gettime(CLOCK_REALTIME, ts) ? base : 0;
}
double difftime(time_t a, time_t b) { return (double)(a - b); }

int nanosleep(const struct timespec *req, struct timespec *rem)
{
    return (int)SCE(SYS_nanosleep, req, rem);
}
/* Returns the error instead of setting errno, as POSIX wants. */
int clock_nanosleep(clockid_t clock, int flags, const struct timespec *req, struct timespec *rem)
{
    if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC) return EINVAL;
    if (!(flags & TIMER_ABSTIME)) return (int)-SC(SYS_nanosleep, req, rem);
    if (req->tv_nsec < 0 || req->tv_nsec >= 1000000000) return EINVAL;
    for (;;) {                          /* again if the clock was set back */
        struct timespec left;
        if (__abs_to_rel(clock, req, &left)) return 0;
        long r = SC(SYS_nanosleep, &left, NULL);
        if (r) return (int)-r;
    }
}
unsigned sleep(unsigned seconds)
{
    struct timespec ts = { seconds, 0 }, left = { 0, 0 };
    if (SC(SYS_nanosleep, &ts, &left) != -EINTR) return 0;
    return (unsigned)left.tv_sec + (left.tv_nsec >= 500000000);
}
int usleep(unsigned usec)
{
    struct timespec ts = { usec / 1000000, (usec % 1000000) * 1000 };
    return nanosleep(&ts, NULL);
}
