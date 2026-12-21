/* Classes, case mapping and terminal width of Unicode characters. */
#include <string.h>
#include <wctype.h>
#include "libc.h"
#include "wctype_tables.h"

static int in(const uint32_t *table, size_t n, wint_t c)
{
    if (c > 0x10ffff) return 0;
    size_t lo = 0, hi = n;
    while (lo < hi) {                   /* last range starting at or before c */
        size_t mid = (lo + hi) / 2;
        if (table[mid] >> 11 <= c) lo = mid + 1;
        else hi = mid;
    }
    return lo && c - (table[lo - 1] >> 11) <= (table[lo - 1] & 2047);
}
#define IN(table, c) in(table, countof(table), c)

static wint_t map(const struct case_run *runs, size_t n, wint_t c)
{
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (runs[mid].first <= c) lo = mid + 1;
        else hi = mid;
    }
    /* Runs of stride 2 (upper and lower case alternate) may contain others. */
    for (size_t i = lo; i-- > 0 && lo - i <= 2;) {
        wint_t off = c - runs[i].first;
        if (off % runs[i].stride == 0 && off / runs[i].stride < runs[i].count)
            return c + (wint_t)runs[i].delta;
    }
    return c;
}

wint_t towlower(wint_t c)
{
    if (c < 128) return c - 'A' < 26 ? c + 32 : c;
    return map(to_lower, countof(to_lower), c);
}
wint_t towupper(wint_t c)
{
    if (c < 128) return c - 'a' < 26 ? c - 32 : c;
    return map(to_upper, countof(to_upper), c);
}
int iswdigit(wint_t c) { return c - '0' < 10; }
int iswxdigit(wint_t c) { return c - '0' < 10 || (c | 32) - 'a' < 6; }
int iswalpha(wint_t c) { return c < 128 ? (c | 32) - 'a' < 26 : IN(alpha, c); }
int iswalnum(wint_t c) { return iswdigit(c) || iswalpha(c); }
int iswupper(wint_t c) { return c < 128 ? c - 'A' < 26 : IN(upper, c); }
int iswlower(wint_t c) { return c < 128 ? c - 'a' < 26 : IN(lower, c); }
int iswblank(wint_t c)
{
    return c == ' ' || c == '\t' || c == 0x1680 || (c - 0x2000 < 11 && c != 0x2007) ||
           c == 0x205f || c == 0x3000;
}
int iswspace(wint_t c)
{
    return iswblank(c) || c - 9 < 5 || c == 0x85 || c == 0x2028 || c == 0x2029;
}
int iswcntrl(wint_t c) { return c < 32 || c - 127 < 33 || c == 0x2028 || c == 0x2029; }
int iswprint(wint_t c) { return c < 128 ? c - 32 < 95 : IN(printable, c); }
int iswgraph(wint_t c) { return iswprint(c) && !iswspace(c); }
int iswpunct(wint_t c) { return iswgraph(c) && !iswalnum(c); }

int wcwidth(wchar_t wc)
{
    wint_t c = (wint_t)wc;
    if (c < 128) return c - 32 < 95 ? 1 : c ? -1 : 0;
    if (!iswprint(c)) return -1;
    return IN(width0, c) ? 0 : IN(width2, c) ? 2 : 1;
}
int wcswidth(const wchar_t *s, size_t n)
{
    int total = 0;
    for (; n && *s; n--, s++) {
        int w = wcwidth(*s);
        if (w < 0) return -1;
        total += w;
    }
    return total;
}

static int (*const tests[])(wint_t) = {
    iswalnum, iswalpha, iswblank, iswcntrl, iswdigit, iswgraph,
    iswlower, iswprint, iswpunct, iswspace, iswupper, iswxdigit,
};
wctype_t wctype(const char *name)
{
    static const char names[][7] = { "alnum", "alpha", "blank", "cntrl", "digit", "graph",
                                     "lower", "print", "punct", "space", "upper", "xdigit" };
    for (unsigned i = 0; i < countof(names); i++)
        if (!strcmp(name, names[i])) return i + 1;
    return 0;
}
int iswctype(wint_t c, wctype_t type) { return type && type <= countof(tests) ? tests[type - 1](c) : 0; }
wctrans_t wctrans(const char *name)
{
    return !strcmp(name, "tolower") ? 1 : !strcmp(name, "toupper") ? 2 : 0;
}
wint_t towctrans(wint_t c, wctrans_t t) { return t == 1 ? towlower(c) : t == 2 ? towupper(c) : c; }
int wcscasecmp(const wchar_t *a, const wchar_t *b)
{
    while (*a && towlower((wint_t)*a) == towlower((wint_t)*b)) a++, b++;
    wint_t x = towlower((wint_t)*a), y = towlower((wint_t)*b);
    return x == y ? 0 : x < y ? -1 : 1;
}
