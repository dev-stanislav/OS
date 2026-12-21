/* Broken-down time: proleptic Gregorian calendar without leap seconds. */
#include "time_impl.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

/* Days since 1970-01-01 <-> year, month 1..12, day 1..31 (H. Hinnant's public
 * domain algorithms: years start in March and come in eras of 400). */
int64_t __days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    return era * 146097 + (int64_t)(yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}

int __seconds_to_tm(int64_t t, struct tm *tm)
{
    static const short before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int64_t days = t / 86400;
    int secs = (int)(t % 86400);
    if (secs < 0) secs += 86400, days--;
    if (days < -800000000000 || days > 800000000000) goto overflow;
    int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153, m = mp < 10 ? mp + 2 : mp - 10;     /* 0..11 */
    int64_t year = (int64_t)yoe + era * 400 + (m < 2);
    if (year - 1900 > INT_MAX || year - 1900 < INT_MIN) goto overflow;
    tm->tm_sec = secs % 60;
    tm->tm_min = secs / 60 % 60;
    tm->tm_hour = secs / 3600;
    tm->tm_mday = (int)(doy - (153 * mp + 2) / 5 + 1);
    tm->tm_mon = (int)m;
    tm->tm_year = (int)(year - 1900);
    int wday = (int)((days + 4) % 7);
    tm->tm_wday = wday < 0 ? wday + 7 : wday;
    tm->tm_yday = before[m] + tm->tm_mday - 1 + (m > 1 && is_leap(year));
    tm->tm_isdst = 0;
    return 0;
overflow:
    errno = EOVERFLOW;
    return -1;
}

int64_t __tm_to_seconds(const struct tm *tm)
{
    int64_t mon = tm->tm_mon, year = (int64_t)tm->tm_year + 1900 + mon / 12;
    mon %= 12;
    if (mon < 0) mon += 12, year--;
    return (__days_from_civil(year, (unsigned)mon + 1, 1) + tm->tm_mday - 1) * 86400
           + (int64_t)tm->tm_hour * 3600 + (int64_t)tm->tm_min * 60 + tm->tm_sec;
}

struct tm *gmtime_r(const time_t *restrict t, struct tm *restrict tm)
{
    if (__seconds_to_tm(*t, tm)) return NULL;
    tm->tm_gmtoff = 0;
    tm->tm_zone = "UTC";
    return tm;
}
struct tm *gmtime(const time_t *t)
{
    static struct tm tm;
    return gmtime_r(t, &tm);
}
time_t timegm(struct tm *tm)
{
    time_t t = __tm_to_seconds(tm);
    struct tm new;
    if (!gmtime_r(&t, &new)) return -1;
    *tm = new;
    return t;
}

char *asctime_r(const struct tm *restrict tm, char *restrict buf)
{
    char text[64];                      /* the caller has the classic 26 bytes */
    size_t n = strftime(text, sizeof(text), "%a %b %e %H:%M:%S %Y\n", tm);
    if (!n || n >= 26) {
        errno = EOVERFLOW;
        return NULL;
    }
    return memcpy(buf, text, n + 1);
}
char *asctime(const struct tm *tm)
{
    static char buf[26];
    return asctime_r(tm, buf);
}
char *ctime_r(const time_t *t, char *buf)
{
    struct tm tm;
    return localtime_r(t, &tm) ? asctime_r(&tm, buf) : NULL;
}
char *ctime(const time_t *t)
{
    struct tm *tm = localtime(t);
    return tm ? asctime(tm) : NULL;
}
