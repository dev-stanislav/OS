#include <stdlib.h>
#include <wchar.h>
#include "scan.h"

static long double convert(const char *str, char **end, int prec)
{
    struct scan s;
    int saved = errno;
    errno = 0;
    scan_string(&s, str);
    long double v = __floatscan(&s, prec, 1);
    if (end) *end = (char *)str + s.count;
    if (errno != ERANGE) errno = saved;
    return v;
}
/* The cast can overflow or vanish where the wider type did not. */
#define NARROW(type, prec)                                                     \
    {                                                                          \
        long double v = convert(s, end, prec);                                 \
        type r = (type)v;                                                      \
        if (__builtin_isinf(r) ? !__builtin_isinf(v) : !r && v) errno = ERANGE; \
        return r;                                                              \
    }
float strtof(const char *restrict s, char **restrict end) NARROW(float, 0)
double strtod(const char *restrict s, char **restrict end) NARROW(double, 1)
long double strtold(const char *restrict s, char **restrict end) { return convert(s, end, 2); }
double atof(const char *s) { return strtod(s, 0); }

/* Numbers are ASCII, so the wide variants convert that prefix. */
static char *narrow(const wchar_t *s, char *buf, size_t size)
{
    size_t n = 0;
    while (s[n] > 0 && s[n] < 128) n++;
    char *out = n < size ? buf : malloc(n + 1);
    if (!out) return 0;
    for (size_t i = 0; i < n; i++) out[i] = (char)s[i];
    out[n] = 0;
    return out;
}
#define WIDE(type, name, call)                                                 \
    {                                                                          \
        char buf[128], *stop, *str = narrow(s, buf, sizeof(buf));              \
        if (!str) return 0;                                                    \
        type v = call;                                                         \
        if (end) *end = (wchar_t *)s + (stop - str);                           \
        if (str != buf) free(str);                                             \
        return v;                                                              \
    }
long wcstol(const wchar_t *restrict s, wchar_t **restrict end, int base)
    WIDE(long, wcstol, strtol(str, &stop, base))
unsigned long wcstoul(const wchar_t *restrict s, wchar_t **restrict end, int base)
    WIDE(unsigned long, wcstoul, strtoul(str, &stop, base))
long long wcstoll(const wchar_t *restrict s, wchar_t **restrict end, int base)
    WIDE(long long, wcstoll, strtoll(str, &stop, base))
unsigned long long wcstoull(const wchar_t *restrict s, wchar_t **restrict end, int base)
    WIDE(unsigned long long, wcstoull, strtoull(str, &stop, base))
double wcstod(const wchar_t *restrict s, wchar_t **restrict end)
    WIDE(double, wcstod, strtod(str, &stop))
