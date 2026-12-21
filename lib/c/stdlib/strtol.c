/* Integer conversion for strtol() and its relatives, wcstol() and scanf(). */
#include <ctype.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#include <wchar.h>
#include "scan.h"

static unsigned digit(int c)
{
    if (c >= '0' && c <= '9') return (unsigned)c - '0';
    if ((c | 32) >= 'a' && (c | 32) <= 'z') return (unsigned)(c | 32) - 'a' + 10;
    return 255;
}

unsigned long long __intscan(struct scan *s, unsigned base, int pok, unsigned long long max)
{
    unsigned long long value = 0, neg = 0;
    int c, overflow = 0, any = 0;
    if (base > 36 || base == 1) {
        errno = EINVAL;
        scan_limit(s, 0);
        return 0;
    }
    while (isspace(c = scan_get(s)));
    if (c == '+' || c == '-') {
        if (c == '-') neg = -1ull;
        c = scan_get(s);
    }
    if ((base == 0 || base == 16) && c == '0') {
        c = scan_get(s);
        any = 1;
        if ((c | 32) == 'x') {
            c = scan_get(s);
            if (digit(c) >= 16) {       /* "0x" alone is a zero and an "x" */
                scan_unget(s);
                if (pok) scan_unget(s);
                else scan_limit(s, 0);
                return 0;
            }
            base = 16;
        } else if (!base) {
            base = 8;
        }
    }
    if (!base) base = 10;
    for (unsigned d; (d = digit(c)) < base; c = scan_get(s)) {
        any = 1;
        if (__builtin_mul_overflow(value, base, &value) ||
            __builtin_add_overflow(value, d, &value))
            overflow = 1;
    }
    scan_unget(s);
    if (!any) {
        scan_limit(s, 0);
        errno = EINVAL;
        return 0;
    }
    if (max & 1) {                      /* unsigned */
        if (overflow || value > max) {
            errno = ERANGE;
            return max;
        }
    } else if (overflow || value > max || (value == max && !neg)) {
        errno = ERANGE;
        return neg ? max : max - 1;     /* the minimum has the bits of `max` */
    }
    return (value ^ neg) - neg;
}

static unsigned long long convert(const char *str, char **end, int base, unsigned long long max)
{
    struct scan s;
    int saved = errno;
    errno = 0;
    scan_string(&s, str);
    unsigned long long v = __intscan(&s, base < 0 ? 99u : (unsigned)base, 1, max);
    if (end) *end = (char *)str + (s.count ? s.count : 0);
    if (!s.count && errno == EINVAL && base >= 0 && base != 1 && base <= 36) errno = 0;
    if (!errno) errno = saved;
    return v;
}

long long strtoll(const char *restrict s, char **restrict end, int base)
{
    return (long long)convert(s, end, base, 1ull << 63);
}
unsigned long long strtoull(const char *restrict s, char **restrict end, int base)
{
    return convert(s, end, base, ULLONG_MAX);
}
long strtol(const char *restrict s, char **restrict end, int base)
{
    return (long)convert(s, end, base, (unsigned long long)LONG_MAX + 1);
}
unsigned long strtoul(const char *restrict s, char **restrict end, int base)
{
    return (unsigned long)convert(s, end, base, ULONG_MAX);
}
intmax_t strtoimax(const char *restrict s, char **restrict end, int base) { return strtoll(s, end, base); }
uintmax_t strtoumax(const char *restrict s, char **restrict end, int base) { return strtoull(s, end, base); }
int atoi(const char *s) { return (int)strtol(s, 0, 10); }
long atol(const char *s) { return strtol(s, 0, 10); }
long long atoll(const char *s) { return strtoll(s, 0, 10); }

intmax_t imaxabs(intmax_t v) { return v < 0 ? -v : v; }
imaxdiv_t imaxdiv(intmax_t n, intmax_t d) { return (imaxdiv_t){ n / d, n % d }; }
int abs(int v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }
long long llabs(long long v) { return v < 0 ? -v : v; }
div_t div(int n, int d) { return (div_t){ n / d, n % d }; }
ldiv_t ldiv(long n, long d) { return (ldiv_t){ n / d, n % d }; }
lldiv_t lldiv(long long n, long long d) { return (lldiv_t){ n / d, n % d }; }
