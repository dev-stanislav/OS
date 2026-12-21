/* Calendar functions of kernel/time.h, which the clock driver provides. */
#include <kernel/time.h>

static bool leap(int y) { return (y % 4 == 0 && y % 100) || y % 400 == 0; }
static int month_days(int y, int m)
{
    static const u8 days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return days[m - 1] + (m == 2 && leap(y));
}
s64 ktm_to_unix(const struct ktm *tm)
{
    s64 days = tm->day - 1;
    for (int y = 1970; y < tm->year; y++) days += 365 + leap(y);
    for (int m = 1; m < tm->month; m++) days += month_days(tm->year, m);
    return days * 86400 + tm->hour * 3600 + tm->minute * 60 + tm->second;
}
void unix_to_ktm(s64 seconds, struct ktm *tm)
{
    s64 days = seconds / 86400;
    int rest = (int)(seconds % 86400);
    *tm = (struct ktm){.year = 1970, .month = 1, .hour = rest / 3600, .minute = rest / 60 % 60,
                       .second = rest % 60, .weekday = (int)((days + 4) % 7)};
    while (days >= 365 + leap(tm->year)) days -= 365 + leap(tm->year++);
    while (days >= month_days(tm->year, tm->month)) days -= month_days(tm->year, tm->month++);
    tm->day = (int)days + 1;
}
