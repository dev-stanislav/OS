/* Dates as people type them, for date, touch and find. */
#include <cmd.h>
#include <ctype.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static void spaces(const char **s)
{
    while (isspace((unsigned char)**s)) ++*s;
}

/* Exactly `digits` digits (or, if negative, up to that many). */
static bool number(const char **s, int digits, int min, int max, int *out)
{
    int v = 0, n = 0, limit = digits < 0 ? -digits : digits;
    while (n < limit && isdigit((unsigned char)**s)) v = v * 10 + (*(*s)++ - '0'), n++;
    if (!n || (digits > 0 && n != digits) || v < min || v > max) return false;
    *out = v;
    return true;
}

static bool clock_time(const char **s, struct tm *tm)
{
    tm->tm_sec = 0;
    if (!number(s, -2, 0, 23, &tm->tm_hour) || *(*s)++ != ':' || !number(s, 2, 0, 59, &tm->tm_min)) return false;
    if (**s == ':') {
        ++*s;
        if (!number(s, 2, 0, 60, &tm->tm_sec)) return false;
        if (**s == '.') for (++*s; isdigit((unsigned char)**s); ++*s) {}
    }
    return true;
}

static bool relative(const char *s, struct tm *tm)
{
    static const struct { const char *name; int unit; } units[] = {
        {"second", 0}, {"sec", 0}, {"minute", 1}, {"min", 1}, {"hour", 2}, {"day", 3}, {"week", 4},
        {"month", 5}, {"year", 6},
    };
    while (*s) {
        int sign = 1, n;
        if (*s == '+' || *s == '-') sign = *s++ == '-' ? -1 : 1;
        spaces(&s);
        if (!number(&s, -6, 0, 999999, &n)) return false;
        spaces(&s);
        size_t len = strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"), i = 0;
        const char *name = s;
        s += len;
        if (len && tolower((unsigned char)name[len - 1]) == 's') len--;
        while (i < CMD_COUNT(units) && (strlen(units[i].name) != len || strncasecmp(units[i].name, name, len))) i++;
        if (i == CMD_COUNT(units)) return false;
        spaces(&s);
        if (!strncasecmp(s, "ago", 3)) sign = -sign, s += 3, spaces(&s);
        n *= sign;
        switch (units[i].unit) {
        case 0: tm->tm_sec += n; break;
        case 1: tm->tm_min += n; break;
        case 2: tm->tm_hour += n; break;
        case 3: tm->tm_mday += n; break;
        case 4: tm->tm_mday += n * 7; break;
        case 5: tm->tm_mon += n; break;
        case 6: tm->tm_year += n; break;
        }
    }
    return true;
}

bool cmd_parse_date(const char *s, struct timespec *out)
{
    clock_gettime(CLOCK_REALTIME, out);
    time_t now = out->tv_sec;
    struct tm tm;
    spaces(&s);
    if (!*s) return false;
    if (*s == '@') {
        long long v;
        if (!cmd_number(s + 1, -99999999999LL, 99999999999LL, &v)) return false;
        *out = (struct timespec){.tv_sec = v};
        return true;
    }
    if (!localtime_r(&now, &tm)) return false;
    static const struct { const char *name; int days; } words[] = {
        {"now", 0}, {"today", 0}, {"yesterday", -1}, {"tomorrow", 1},
    };
    for (size_t i = 0; i < CMD_COUNT(words); i++) {
        size_t n = strlen(words[i].name);
        if (strncasecmp(s, words[i].name, n) || isalpha((unsigned char)s[n])) continue;
        s += n;
        spaces(&s);
        tm.tm_mday += words[i].days;
        break;
    }
    bool utc = false;
    if (strlen(s) >= 10 && s[4] == '-') {
        int year, month;
        if (!number(&s, 4, 1902, 9999, &year) || *s++ != '-' || !number(&s, 2, 1, 12, &month) || *s++ != '-' ||
            !number(&s, 2, 1, 31, &tm.tm_mday)) return false;
        tm.tm_year = year - 1900;
        tm.tm_mon = month - 1;
        tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
        out->tv_nsec = 0;
        if (*s == 'T' && s[1]) s++;
        spaces(&s);
        if (isdigit((unsigned char)*s) && !clock_time(&s, &tm)) return false;
        if (*s == 'Z') utc = true, s++;
        struct tm check = tm;               /* rejects February 30 */
        check.tm_hour = 12;
        if (timegm(&check) == (time_t)-1 || check.tm_mon != month - 1) return false;
    } else if (isdigit((unsigned char)*s) && s[strspn(s, "0123456789")] == ':') {
        if (!clock_time(&s, &tm)) return false;
        out->tv_nsec = 0;
    }
    spaces(&s);
    if (!relative(s, &tm)) return false;
    tm.tm_isdst = -1;
    out->tv_sec = utc ? timegm(&tm) : mktime(&tm);
    return true;
}
