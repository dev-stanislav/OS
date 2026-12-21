/* strftime() for the C locale, with the GNU flags - _ 0 ^ # and widths. */
#include "time_impl.h"
#include <stdio.h>
#include <string.h>

static const char days[7][10] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday",
                                  "Friday", "Saturday" };
static const char months[12][10] = { "January", "February", "March", "April", "May", "June", "July",
                                     "August", "September", "October", "November", "December" };

struct out {
    char *s;
    size_t pos, max;
};
static void put(struct out *o, char c)
{
    if (o->pos < o->max) o->s[o->pos] = c;
    o->pos++;
}

struct spec { char flag, upcase, swap; int width; };

static void text(struct out *o, struct spec f, const char *s)
{
    int n = (int)strlen(s);
    if (f.flag != '-')
        while (n < f.width) put(o, f.flag == '0' ? '0' : ' '), f.width--;
    for (; *s; s++) {
        char c = *s;
        if (f.upcase && c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (f.swap && c >= 'A' && c <= 'Z') c = (char)(c + 32);
        put(o, c);
    }
}
static void number(struct out *o, struct spec f, int64_t v, int digits, char pad)
{
    char buf[24];
    int n = 0;
    uint64_t u = v < 0 ? 0 - (uint64_t)v : (uint64_t)v;
    do buf[n++] = (char)('0' + u % 10);
    while (u /= 10);
    if (f.flag) pad = f.flag == '_' ? ' ' : f.flag;
    if (f.width > digits) digits = f.width;
    int fill = pad == '-' ? 0 : digits - n - (v < 0);
    if (v < 0 && pad != ' ') put(o, '-');
    while (fill-- > 0) put(o, pad);
    if (v < 0 && pad == ' ') put(o, '-');
    while (n) put(o, buf[--n]);
}

/* ISO 8601: week 1 is the one with the first Thursday. */
static int iso_week(const struct tm *tm, int64_t *year)
{
    int wday = (tm->tm_wday + 6) % 7, week = (tm->tm_yday - wday + 10) / 7;
    *year = (int64_t)tm->tm_year + 1900;
    if (week < 1) {
        (*year)--;
        int yday = tm->tm_yday + 365 + is_leap(*year);
        week = (yday - wday + 10) / 7;
    } else if (week == 53 && (tm->tm_yday - wday + 3) >= 365 + is_leap(*year)) {
        (*year)++;
        week = 1;
    }
    return week;
}

static void format(struct out *o, const char *f, const struct tm *tm, int depth)
{
    int64_t year = (int64_t)tm->tm_year + 1900, iso;
    int hour12 = tm->tm_hour % 12 ? tm->tm_hour % 12 : 12, week;
    const char *nested = NULL;
    for (; *f; f++) {
        if (*f != '%') {
            put(o, *f);
            continue;
        }
        const char *start = f++;
        struct spec p = { 0, 0, 0, 0 };
        for (;; f++) {
            if (*f == '-' || *f == '_' || *f == '0') p.flag = *f;
            else if (*f == '^') p.upcase = 1;
            else if (*f == '#') p.swap = 1;
            else break;
        }
        while (*f >= '0' && *f <= '9') {
            if (p.width < 10000) p.width = p.width * 10 + *f - '0';
            f++;
        }
        if (*f == 'E' || *f == 'O') f++;        /* no alternative forms in the C locale */
        switch (*f) {
        case 'a': case 'A': case 'b': case 'B': case 'h': {
            int day = *f == 'a' || *f == 'A';
            const char *name = day ? ((unsigned)tm->tm_wday < 7 ? days[tm->tm_wday] : "?")
                                   : ((unsigned)tm->tm_mon < 12 ? months[tm->tm_mon] : "?");
            char abbr[4];
            if (*f != 'A' && *f != 'B') strlcpy(abbr, name, sizeof(abbr)), name = abbr;
            if (p.swap) p.upcase = 1, p.swap = 0;
            text(o, p, name);
            break;
        }
        case 'c': nested = "%a %b %e %H:%M:%S %Y"; break;
        case 'D': case 'x': nested = "%m/%d/%y"; break;
        case 'F': nested = "%Y-%m-%d"; break;
        case 'r': nested = "%I:%M:%S %p"; break;
        case 'R': nested = "%H:%M"; break;
        case 'T': case 'X': nested = "%H:%M:%S"; break;
        case '+': nested = "%a %b %e %H:%M:%S %Z %Y"; break;
        case 'C': number(o, p, (year - (year < 0 ? 99 : 0)) / 100, 2, '0'); break;
        case 'd': number(o, p, tm->tm_mday, 2, '0'); break;
        case 'e': number(o, p, tm->tm_mday, 2, ' '); break;
        case 'G': iso_week(tm, &iso); number(o, p, iso, 1, '0'); break;
        case 'g': iso_week(tm, &iso); number(o, p, (iso % 100 + 100) % 100, 2, '0'); break;
        case 'H': number(o, p, tm->tm_hour, 2, '0'); break;
        case 'I': number(o, p, hour12, 2, '0'); break;
        case 'j': number(o, p, tm->tm_yday + 1, 3, '0'); break;
        case 'k': number(o, p, tm->tm_hour, 2, ' '); break;
        case 'l': number(o, p, hour12, 2, ' '); break;
        case 'm': number(o, p, tm->tm_mon + 1, 2, '0'); break;
        case 'M': number(o, p, tm->tm_min, 2, '0'); break;
        case 'n': put(o, '\n'); break;
        case 'P': case 'p':
            p.swap |= *f == 'P';
            text(o, p, tm->tm_hour >= 12 ? "PM" : "AM");
            break;
        case 's': {
            struct tm copy = *tm;
            number(o, p, mktime(&copy), 1, '0');
            break;
        }
        case 'S': number(o, p, tm->tm_sec, 2, '0'); break;
        case 't': put(o, '\t'); break;
        case 'u': number(o, p, tm->tm_wday ? tm->tm_wday : 7, 1, '0'); break;
        case 'U': number(o, p, (tm->tm_yday + 7 - tm->tm_wday) / 7, 2, '0'); break;
        case 'V': week = iso_week(tm, &iso); number(o, p, week, 2, '0'); break;
        case 'w': number(o, p, tm->tm_wday, 1, '0'); break;
        case 'W': number(o, p, (tm->tm_yday + 7 - (tm->tm_wday + 6) % 7) / 7, 2, '0'); break;
        case 'y': number(o, p, (year % 100 + 100) % 100, 2, '0'); break;
        case 'Y': number(o, p, year, 1, '0'); break;
        case 'z': {
            long off = tm->tm_gmtoff, a = off < 0 ? -off : off;
            char buf[16];
            if (tm->tm_isdst < 0) break;
            snprintf(buf, sizeof(buf), "%c%02ld%02ld", off < 0 ? '-' : '+', a / 3600, a / 60 % 60);
            text(o, p, buf);
            break;
        }
        case 'Z': text(o, p, tm->tm_zone ? tm->tm_zone : ""); break;
        case '%': put(o, '%'); break;
        default:                        /* unknown: copied as it is */
            while (start < f) put(o, *start++);
            if (!*f) return;
            put(o, *f);
        }
        if (nested) {
            char buf[128];
            struct out sub = { buf, 0, sizeof(buf) - 1 };
            if (depth < 2) format(&sub, nested, tm, depth + 1);
            buf[sub.pos < sizeof(buf) ? sub.pos : sizeof(buf) - 1] = 0;
            p.swap = 0;
            text(o, p, buf);
            nested = NULL;
        }
    }
}

size_t strftime(char *restrict s, size_t max, const char *restrict fmt, const struct tm *restrict tm)
{
    struct out o = { s, 0, max };
    format(&o, fmt, tm, 0);
    if (o.pos >= max) return 0;
    s[o.pos] = 0;
    return o.pos;
}
