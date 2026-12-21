/* strptime() for the C locale. */
#include "time_impl.h"
#include <ctype.h>
#include <limits.h>
#include <string.h>
#include <strings.h>

static const char *const days[] = { "sunday", "monday", "tuesday", "wednesday", "thursday",
                                    "friday", "saturday" };
static const char *const months[] = { "january", "february", "march", "april", "may", "june",
                                      "july", "august", "september", "october", "november",
                                      "december" };

struct state {
    int century, year2, pm, hour12;     /* -1: not given */
    int have_date, have_yday, have_wday, have_week, week, monday_first;
};

static const char *number(const char *s, int digits, int min, int max, int *out)
{
    int v = 0, n = 0;
    while (isspace((unsigned char)*s)) s++;
    /* Stops where another digit would exceed the range: "%H%M" takes "915". */
    for (; n < digits && isdigit((unsigned char)*s) && (!n || v <= max / 10); n++, s++) {
        if (v > (INT_MAX - 9) / 10) return NULL;
        v = v * 10 + *s - '0';
    }
    if (!n || v < min || v > max) return NULL;
    *out = v;
    return s;
}
static const char *name(const char *s, const char *const *names, int count, int *out)
{
    for (int i = 0; i < count; i++) {
        size_t n = strlen(names[i]);
        if (strncasecmp(s, names[i], n)) n = 3;         /* the short form */
        if (strncasecmp(s, names[i], n)) continue;
        *out = i;
        return s + n;
    }
    return NULL;
}

static const char *parse(const char *s, const char *f, struct tm *tm, struct state *st)
{
    int v;
    for (; *f; f++) {
        if (isspace((unsigned char)*f)) {
            while (isspace((unsigned char)*s)) s++;
            continue;
        }
        if (*f != '%') {
            if (*s++ != *f) return NULL;
            continue;
        }
        f++;
        while (*f == '-' || *f == '_' || *f == '0' || *f == '^' || *f == '#') f++;
        int width = 0;
        while (isdigit((unsigned char)*f)) width = width < 1000 ? width * 10 + *f - '0' : width, f++;
        if (*f == 'E' || *f == 'O') f++;
        const char *nested = NULL;
        switch (*f) {
        case 'a': case 'A': s = name(s, days, 7, &tm->tm_wday); st->have_wday = 1; break;
        case 'b': case 'B': case 'h':
            s = name(s, months, 12, &tm->tm_mon);
            st->have_date |= 1;
            break;
        case 'c': nested = "%a %b %e %H:%M:%S %Y"; break;
        case 'C': s = number(s, 2, 0, 99, &st->century); break;
        case 'd': case 'e':
            s = number(s, 2, 1, 31, &tm->tm_mday);
            st->have_date |= 2;
            break;
        case 'D': case 'x': nested = "%m/%d/%y"; break;
        case 'F': nested = "%Y-%m-%d"; break;
        case 'H': case 'k':
            s = number(s, 2, 0, 23, &tm->tm_hour);
            st->hour12 = 0;
            break;
        case 'I': case 'l':
            if (!(s = number(s, 2, 1, 12, &v))) return NULL;
            tm->tm_hour = v % 12;
            st->hour12 = 1;
            break;
        case 'j':
            if (!(s = number(s, 3, 1, 366, &v))) return NULL;
            tm->tm_yday = v - 1;
            st->have_yday = 1;
            break;
        case 'm':
            if (!(s = number(s, 2, 1, 12, &v))) return NULL;
            tm->tm_mon = v - 1;
            st->have_date |= 1;
            break;
        case 'M': s = number(s, 2, 0, 59, &tm->tm_min); break;
        case 'n': case 't':
            while (isspace((unsigned char)*s)) s++;
            break;
        case 'p': case 'P':
            if (!strncasecmp(s, "am", 2)) st->pm = 0;
            else if (!strncasecmp(s, "pm", 2)) st->pm = 1;
            else return NULL;
            s += 2;
            break;
        case 'r': nested = "%I:%M:%S %p"; break;
        case 'R': nested = "%H:%M"; break;
        case 's': {
            int64_t t = 0;
            int neg = *s == '-';
            s += neg;
            if (!isdigit((unsigned char)*s)) return NULL;
            for (; isdigit((unsigned char)*s); s++) {
                if (t > INT64_MAX / 10 - 1) return NULL;
                t = t * 10 + *s - '0';
            }
            if (neg) t = -t;
            if (!localtime_r(&t, tm)) return NULL;
            break;
        }
        case 'S': s = number(s, 2, 0, 60, &tm->tm_sec); break;
        case 'T': case 'X': nested = "%H:%M:%S"; break;
        case 'u':
            if (!(s = number(s, 1, 1, 7, &v))) return NULL;
            tm->tm_wday = v % 7;
            st->have_wday = 1;
            break;
        case 'U': case 'W':
            s = number(s, 2, 0, 53, &st->week);
            st->have_week = 1;
            st->monday_first = *f == 'W';
            break;
        case 'g': case 'V': s = number(s, 2, 0, 99, &v); break;         /* checked, not used */
        case 'G': s = number(s, 4, 0, 9999, &v); break;
        case 'w': s = number(s, 1, 0, 6, &tm->tm_wday); st->have_wday = 1; break;
        case 'y': s = number(s, 2, 0, 99, &st->year2); break;
        case 'Y': {
            int neg = *s == '-';
            if (!(s = number(s + neg, width ? width : 4, 0, INT_MAX, &v))) return NULL;
            tm->tm_year = (neg ? -v : v) - 1900;
            st->century = st->year2 = -1;
            break;
        }
        case 'z': {
            while (isspace((unsigned char)*s)) s++;
            if (*s == 'Z') {
                tm->tm_gmtoff = 0;
                s++;
                break;
            }
            int sign = *s == '-' ? -1 : 1, h, m = 0;
            if (*s != '+' && *s != '-') return NULL;
            if (!isdigit((unsigned char)s[1]) || !isdigit((unsigned char)s[2])) return NULL;
            h = (s[1] - '0') * 10 + s[2] - '0';
            s += 3;
            if (*s == ':') s++;
            if (isdigit((unsigned char)*s)) {
                if (!isdigit((unsigned char)s[1])) return NULL;
                m = (*s - '0') * 10 + s[1] - '0';
                s += 2;
            }
            if (h > 24 || m > 59) return NULL;
            tm->tm_gmtoff = sign * (h * 3600 + m * 60);
            break;
        }
        case 'Z':                       /* the name alone does not say the offset */
            while (isalpha((unsigned char)*s)) s++;
            break;
        case '%':
            if (*s++ != '%') return NULL;
            break;
        default: return NULL;
        }
        if (nested) s = parse(s, nested, tm, st);
        if (!s) return NULL;
    }
    return s;
}

char *strptime(const char *restrict s, const char *restrict fmt, struct tm *restrict tm)
{
    static const short before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365 };
    struct state st = { -1, -1, -1, -1, 0, 0, 0, 0, 0, 0 };
    if (!(s = parse(s, fmt, tm, &st))) return NULL;
    if (st.hour12 == 1 && st.pm == 1) tm->tm_hour += 12;
    if (st.year2 >= 0 || st.century >= 0) {
        int year2 = st.year2 >= 0 ? st.year2 : 0;
        int century = st.century >= 0 ? st.century : year2 < 69 ? 20 : 19;
        tm->tm_year = century * 100 + year2 - 1900;
    }
    int64_t year = (int64_t)tm->tm_year + 1900;
    int64_t new_year = __days_from_civil(year, 1, 1);
    int leap = is_leap(year);
    if (st.have_week && !st.have_date && !st.have_yday && (unsigned)tm->tm_wday < 7) {
        int first = (int)((new_year % 7 + 11) % 7), wday = tm->tm_wday;
        if (st.monday_first) first = (first + 6) % 7, wday = (wday + 6) % 7;
        tm->tm_yday = (7 - first) % 7 + (st.week - 1) * 7 + wday;
        st.have_yday = 1;
    }
    /* The remaining fields follow from the date or the day of the year. */
    if (st.have_date && (unsigned)tm->tm_mon < 12) {
        tm->tm_yday = before[tm->tm_mon] + tm->tm_mday - 1 + (leap && tm->tm_mon > 1);
        st.have_yday = tm->tm_mday > 0;
    } else if (st.have_yday && tm->tm_yday >= 0 && tm->tm_yday < 365 + leap) {
        int mon = 11;
        while (before[mon] + (leap && mon > 1) > tm->tm_yday) mon--;
        tm->tm_mon = mon;
        tm->tm_mday = tm->tm_yday - before[mon] - (leap && mon > 1) + 1;
    }
    if (st.have_yday && !st.have_wday) tm->tm_wday = (int)(((new_year + tm->tm_yday) % 7 + 11) % 7);
    return (char *)s;
}
