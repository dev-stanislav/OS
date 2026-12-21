/* Calendar arithmetic (proleptic Gregorian, UTC). */
#include <kernel/time.h>

/* Days from 1970-01-01 to year-month-day (Howard Hinnant's algorithm). */
static s64 days_from_civil(s64 y, unsigned m, unsigned d)
{
    y -= m <= 2;
    s64 era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (s64)doe - 719468;
}

s64 ktm_to_unix(const struct ktm *tm)
{
    return days_from_civil(tm->year, (unsigned)tm->month, (unsigned)tm->day) * 86400 +
           tm->hour * 3600 + tm->minute * 60 + tm->second;
}

void unix_to_ktm(s64 seconds, struct ktm *tm)
{
    s64 days = seconds / 86400, rem = seconds % 86400;
    if (rem < 0) rem += 86400, days--;
    tm->hour = (int)(rem / 3600);
    tm->minute = (int)(rem % 3600 / 60);
    tm->second = (int)(rem % 60);
    tm->weekday = (int)(((days % 7) + 11) % 7);         /* 1970-01-01: Thursday */

    days += 719468;
    s64 era = (days >= 0 ? days : days - 146096) / 146097;
    unsigned doe = (unsigned)(days - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    tm->day = (int)(doy - (153 * mp + 2) / 5 + 1);
    tm->month = (int)(mp < 10 ? mp + 3 : mp - 9);
    tm->year = (int)((s64)yoe + era * 400 + (tm->month <= 2));
}

struct timespec ns_to_timespec(s64 ns)
{
    struct timespec ts = {ns / (s64)NSEC_PER_SEC, ns % (s64)NSEC_PER_SEC};
    if (ts.tv_nsec < 0) {
        ts.tv_nsec += NSEC_PER_SEC;
        ts.tv_sec--;
    }
    return ts;
}
