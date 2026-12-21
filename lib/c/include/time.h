#ifndef _TIME_H
#define _TIME_H

#include <stddef.h>
#include <minios/time.h>
#include <sys/types.h>

#define CLOCKS_PER_SEC ((clock_t)1000000)
#define TIMER_ABSTIME 1
#define TIME_UTC 1

struct tm {
    int tm_sec, tm_min, tm_hour;
    int tm_mday, tm_mon, tm_year;
    int tm_wday, tm_yday, tm_isdst;
    long tm_gmtoff;             /* seconds east of UTC */
    const char *tm_zone;
};

__BEGIN_DECLS
extern char *tzname[2];
extern long timezone;           /* seconds WEST of UTC */
extern int daylight;
/* TZ from the environment, else /Library/Preferences/timezone, else UTC.
 * Accepts names such as "Europe/Kyiv" and POSIX rules. */
void tzset(void);
/* Enumerates the built-in zone names; NULL past the last one. */
const char *minios_timezone_name(size_t index);

time_t time(time_t *t);
double difftime(time_t a, time_t b) __pure2;
clock_t clock(void);
time_t mktime(struct tm *tm);
time_t timegm(struct tm *tm);
time_t timelocal(struct tm *tm);
struct tm *gmtime(const time_t *t);
struct tm *localtime(const time_t *t);
struct tm *gmtime_r(const time_t *__restrict t, struct tm *__restrict tm);
struct tm *localtime_r(const time_t *__restrict t, struct tm *__restrict tm);
char *asctime(const struct tm *tm);
char *asctime_r(const struct tm *__restrict tm, char *__restrict buf);
char *ctime(const time_t *t);
char *ctime_r(const time_t *t, char *buf);
size_t strftime(char *__restrict s, size_t max, const char *__restrict fmt,
                const struct tm *__restrict tm) __attribute__((__format__(__strftime__, 3, 0)));
char *strptime(const char *__restrict s, const char *__restrict fmt,
               struct tm *__restrict tm);

int nanosleep(const struct timespec *req, struct timespec *rem);
int clock_gettime(clockid_t clock, struct timespec *ts);
int clock_settime(clockid_t clock, const struct timespec *ts);
int clock_getres(clockid_t clock, struct timespec *ts);
int clock_nanosleep(clockid_t clock, int flags, const struct timespec *req,
                    struct timespec *rem);
int timespec_get(struct timespec *ts, int base);
__END_DECLS

#endif
