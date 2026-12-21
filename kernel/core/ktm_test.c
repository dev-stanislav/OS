/* Calendar conversion; runs in the kernel and natively (tests/host/mm). */
#include <kernel/ktest.h>
#include <kernel/time.h>

static bool same(const struct ktm *a, int y, int mo, int d, int h, int mi, int s, int wd)
{
    return a->year == y && a->month == mo && a->day == d && a->hour == h && a->minute == mi &&
           a->second == s && a->weekday == wd;
}

KTEST(ktm_known_dates)
{
    struct ktm tm;
    unix_to_ktm(0, &tm);
    KEXPECT(same(&tm, 1970, 1, 1, 0, 0, 0, 4));
    unix_to_ktm(951782400, &tm);                /* leap day of a century year */
    KEXPECT(same(&tm, 2000, 2, 29, 0, 0, 0, 2));
    unix_to_ktm(1234567890, &tm);
    KEXPECT(same(&tm, 2009, 2, 13, 23, 31, 30, 5));
    unix_to_ktm(2147483647, &tm);               /* end of 32-bit time */
    KEXPECT(same(&tm, 2038, 1, 19, 3, 14, 7, 2));
    unix_to_ktm(4107542400ll, &tm);             /* 2100 is not a leap year */
    KEXPECT(same(&tm, 2100, 3, 1, 0, 0, 0, 1));
    unix_to_ktm(-1, &tm);
    KEXPECT(same(&tm, 1969, 12, 31, 23, 59, 59, 3));
    unix_to_ktm(-86400ll * 365, &tm);
    KEXPECT(same(&tm, 1969, 1, 1, 0, 0, 0, 3));

    tm = (struct ktm){.year = 2024, .month = 2, .day = 29, .hour = 12, .minute = 30, .second = 15};
    KEXPECT_EQ(ktm_to_unix(&tm), 1709209815);
    tm = (struct ktm){.year = 1970, .month = 1, .day = 1};
    KEXPECT_EQ(ktm_to_unix(&tm), 0);
    tm = (struct ktm){.year = 1980, .month = 1, .day = 1};      /* FAT epoch */
    KEXPECT_EQ(ktm_to_unix(&tm), 315532800);
}

KTEST(ktm_round_trip)
{
    /* Every 1000003 seconds across four centuries, both directions. */
    for (s64 t = -6000000000ll; t < 8000000000ll; t += 1000003) {
        struct ktm tm;
        unix_to_ktm(t, &tm);
        KEXPECT(tm.month >= 1 && tm.month <= 12 && tm.day >= 1 && tm.day <= 31);
        KEXPECT(tm.hour < 24 && tm.minute < 60 && tm.second < 60 && tm.weekday < 7);
        KEXPECT_EQ(ktm_to_unix(&tm), t);
    }
}

KTEST(ktm_timespec)
{
    struct timespec ts = ns_to_timespec(1500000000);
    KEXPECT(ts.tv_sec == 1 && ts.tv_nsec == 500000000);
    ts = ns_to_timespec(-1);
    KEXPECT(ts.tv_sec == -1 && ts.tv_nsec == 999999999);
    ts = ns_to_timespec(-2000000000);
    KEXPECT(ts.tv_sec == -2 && ts.tv_nsec == 0);
    KEXPECT_EQ(timespec_to_ns(&ts), -2000000000);
    KEXPECT(!timespec_valid(&ts));              /* negative times are not durations */
    ts = ns_to_timespec(86399999999999ll);
    KEXPECT(timespec_valid(&ts) && ts.tv_sec == 86399 && ts.tv_nsec == 999999999);
}
