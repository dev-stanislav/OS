#define _GNU_SOURCE
#include "test.h"
#include <math.h>
#include <stdarg.h>
#include <wchar.h>

int ml_snprintf(char *, size_t, const char *, ...);
int ml_sscanf(const char *, const char *, ...);
int ml_asprintf(char **, const char *, ...);
void ml_free(void *);
double ml_strtod(const char *, char **);
float ml_strtof(const char *, char **);
long double ml_strtold(const char *, char **);
long ml_strtol(const char *, char **, int);
unsigned long ml_strtoul(const char *, char **, int);
long ml_strtoimax(const char *, char **, int);
int *ml___errno_location(void);

static double random_double(void)
{
    union { uint64_t u; double d; } v = { rnd() };
    switch (below(8)) {
    case 0: return (double)(int64_t)(rnd() >> below(64));
    case 1: return (double)below(99999) / 1000;
    case 2: return ldexp(1, (int)below(2100) - 1074);
    case 3: return (double)below(1000) + 0.5;
    case 4: v.u &= 0x800fffffffffffff; return v.d;      /* subnormal */
    case 5: return (double[]){ 0, -0.0, INFINITY, -INFINITY, NAN, 0.1, 9.995, 2e100 }[below(8)];
    default: return v.d;
    }
}

#define COMPARE(...)                                                           \
    do {                                                                       \
        int x = snprintf(a, sizeof(a), f, __VA_ARGS__);                        \
        int y = ml_snprintf(b, sizeof(b), f, __VA_ARGS__);                     \
        CHECK(x == y && !strcmp(a, b), "%s: \"%s\" (%d) but \"%s\" (%d)", f, a, x, b, y); \
    } while (0)

#define BOTH(v) if (stars) COMPARE(width, v); else COMPARE(v)

TEST(printf_random)
{
    static const char *const strings[] = { "", "x", "hello, world", "Привіт", "a\tb" };
    static char a[8192], b[8192];
    for (int i = 0; i < 400000 * scale; i++) {
        char f[64] = "<%", *p = f + 2;
        for (int k = below(4); k > 0; k--) *p++ = "-+ #0"[below(5)];
        int stars = 0;
        if (below(3) == 0) p += sprintf(p, "%u", 1 + below(30));
        else if (below(8) == 0) *p++ = '*', stars = 1;
        int precise = below(2);
        if (precise) p += below(8) ? sprintf(p, ".%u", below(below(50) ? 30 : 400)) : sprintf(p, ".");
        int width = (int)below(60) - 30;
        unsigned kind = below(10);
        if (kind < 4) {
            static const char *const mod[] = { "hh", "h", "", "l", "ll", "z", "j", "t" };
            unsigned m = below(8);
            sprintf(p, "%s%c>", mod[m], "diouxX"[below(6)]);
            long v = (long)rnd() >> below(64);
            if (m < 3) {
                BOTH((int)v);
            } else {
                BOTH(v);
            }
        } else if (kind < 8) {
            double d = random_double();
            unsigned c = below(8);
            /* Where to put the leading bit is open for %a of these. */
            if (c < 2 && (fpclassify(d) == FP_SUBNORMAL)) d = 1.5;
            if (c > 5 && strchr(f, '#')) c -= 2;        /* "%#g" of 999999.5 is wrong in glibc */
            if (below(4)) {
                sprintf(p, "%c>", "aAeEfFgG"[c]);
                BOTH(d);
            } else {
                long double l = (long double)d * (1 + below(3) / 3.0L);
                sprintf(p, "L%c>", "eEfFgGeE"[c]);
                BOTH(l);
            }
        } else if (kind == 8) {
            strcpy(p, "s>");
            const char *s = strings[below(5)];
            BOTH(s);
        } else {
            if (precise) continue;
            strcpy(p, "c>");
            BOTH('q');
        }
    }
}
TEST(printf_hexfloat)
{
    char s[100];
    for (int i = 0; i < 100000 * scale; i++) {
        long double d = random_double() / (1 + below(2) * 2.0L), back;
        if (d != d) continue;
        ml_snprintf(s, sizeof(s), "%La", d);
        back = strtold(s, NULL);
        CHECK(back == d, "%s is not %La", s, d);
        ml_snprintf(s, sizeof(s), "%a", (double)d);
        CHECK(strtod(s, NULL) == (double)d, "%s is not %a", s, (double)d);
    }
}
TEST(printf_other)
{
    char a[600], b[600];
    const char *f = "%2$s %1$d %3$*4$.*5$f|%1$x";
    COMPARE(42, "pos", 3.14159, 12, 3);
    f = "%p %p";
    COMPARE((void *)0x1234abcd, (void *)a);
    f = "%s|%.2s|%ls|%lc|%.3ls|%6ls";
    COMPARE("abc", "abc", L"шир", (wint_t)0x20ac, L"шир", L"є");
    f = "%%|%5c|%-5c|%m";
    errno = *ml___errno_location() = ENOENT;
    COMPARE('a', 'b');
    f = "%.0f %.0f %.0f %.1f %.2f %g %g %g";
    COMPARE(0.5, 1.5, 2.5, 0.25, 1.005, 100000.0, 1e6, 1e-5);
    f = "%.1100f|%.1000e";
    COMPARE(5e-324, 5e-324);
    CHECK(ml_snprintf(NULL, 0, "%d-%s", 12, "abc") == 6);
    CHECK(ml_snprintf(a, 4, "%d-%s", 12, "abc") == 6 && !strcmp(a, "12-"));
    CHECK(ml_snprintf(a, sizeof(a), "%s", (char *)NULL) == 6 && !strcmp(a, "(null)"));
    CHECK(ml_snprintf(a, sizeof(a), "%2147483647d%d", 1, 1) < 0);
    int n = 77;
    ml_snprintf(a, sizeof(a), "abc%n", &n);
    CHECK(n == 77);                     /* %n never writes */
    char *s = NULL;
    CHECK(ml_asprintf(&s, "%0500d", 7) == 500 && s && strlen(s) == 500);
    ml_free(s);
}

static void random_number(char *s)
{
    int n = 0, digits = (int)below(below(20) ? 25 : 800);
    if (below(10) == 0) n += sprintf(s, "%s", (const char *[]){ " ", "\t", "+", "-", " -" }[below(5)]);
    if (below(40) == 0) {
        strcpy(s + n, (const char *[]){ "inf", "INFINITY", "nan", "nan(12)", "infx", "na", "0x", "0x.p1", "."
                                        , "e5", "1e", "1e+", "0x1p" }[below(13)]);
        return;
    }
    int hex = below(6) == 0;
    if (hex) n += sprintf(s + n, "0x"), digits %= 40;
    int point = below(3) ? (int)below((unsigned)digits + 1) : -1;
    for (int i = 0; i < digits; i++) {
        if (i == point) s[n++] = '.';
        s[n++] = hex ? "0123456789abcdefABCDEF"[below(22)] : (char)('0' + (below(5) ? below(10) : 0));
    }
    s[n] = 0;
    if (below(2)) n += sprintf(s + n, "%c%d", hex ? 'p' : 'e', (int)below(below(3) ? 40 : 1400) - (below(3) ? 20 : 700));
    if (below(10) == 0) strcpy(s + n, "x");
}
#define SAME_FLOAT(type, x, y)                                                 \
    ((x != x && y != y) || (x == y && !signbit(x) == !signbit(y)))
TEST(strtod_random)
{
    static char s[2000];
    for (int i = 0; i < 300000 * scale; i++) {
        random_number(s);
        char *e1, *e2;
        errno = *ml___errno_location() = 0;
        double x = strtod(s, &e1), y = ml_strtod(s, &e2);
        CHECK(SAME_FLOAT(double, x, y) && e1 == e2, "%s: %a (%td) but %a (%td)", s, x, e1 - s, y, e2 - s);
        CHECK(errno == *ml___errno_location() || (x && fabs(x) <= 0x1p-1022), "%s: errno %d but %d", s,
              errno, *ml___errno_location());
        float xf = strtof(s, &e1), yf = ml_strtof(s, &e2);
        CHECK(SAME_FLOAT(float, xf, yf) && e1 == e2, "%s: %a but %a", s, xf, yf);
        long double xl = strtold(s, &e1), yl = ml_strtold(s, &e2);
        CHECK(SAME_FLOAT(long double, xl, yl) && e1 == e2, "%s: %La but %La", s, xl, yl);
    }
    for (int i = 0; i < 100000 * scale; i++) {          /* round trip */
        double d = random_double();
        if (d != d) continue;
        ml_snprintf(s, sizeof(s), "%.17g", d);
        CHECK(ml_strtod(s, NULL) == d, "%s", s);
    }
}
TEST(strtol_random)
{
    for (int i = 0; i < 300000 * scale; i++) {
        char s[40], *e1, *e2;
        int n = 0, base = below(3) ? (int[]){ 0, 10, 16, 8 }[below(4)] : (int)below(39) - 1;
        if (below(4) == 0) s[n++] = " +-"[below(3)];
        if (below(4) == 0) n += sprintf(s + n, "%s", below(2) ? "0x" : "0");
        for (int k = (int)below(24); k > 0; k--) s[n++] = "0123456789abcdefzZ-"[below(below(3) ? 10 : 19)];
        s[n] = 0;
        if (strstr(s, "0b")) continue;          /* C23, here only in glibc */
        errno = *ml___errno_location() = 0;
        long x = strtol(s, &e1, base), y = ml_strtol(s, &e2, base);
        int bad = base < 0 || base == 1 || base > 36;
        CHECK(x == y && (bad || e1 == e2) && errno == *ml___errno_location(), "%s base %d: %ld %d but %ld %d", s, base, x,
              errno, y, *ml___errno_location());
        errno = *ml___errno_location() = 0;
        unsigned long ux = strtoul(s, &e1, base), uy = ml_strtoul(s, &e2, base);
        CHECK(ux == uy && (bad || e1 == e2) && errno == *ml___errno_location(), "%s", s);
    }
}

TEST(scanf_random)
{
    static const char *const formats[] = { "%d %d", "%i,%x", "%3d%2d%d", "%s %s", "%5s%n", "%[a-f]%[^ ]",
        "%c%c", "%*d %d", " %o %u", "%lf %f", "%d%%%d", "%2c%s", "%[]x]%s", "%*s %s", "%hhd %hd", "%ms %d" };
    static const char alphabet[] = "0123456789 0123456789abcdefx.-+%,] \te";
    for (int i = 0; i < 300000 * scale; i++) {
        char text[32];
        int n = (int)below(20);
        for (int k = 0; k < n; k++) text[k] = alphabet[below(sizeof(alphabet) - 1)];
        text[n] = 0;
        union { char bytes[3][64]; char *ptr; } x, y;
        memset(&x, 0, sizeof(x));
        memset(&y, 0, sizeof(y));
        unsigned k = below(sizeof(formats) / sizeof(*formats));
        if (k == 9 && strpbrk(text, "ex")) continue;    /* glibc accepts "1e+" as a number */
        if (k == 1 && strpbrk(text, "xb")) continue;      /* and "0x" */
        if (k == 11 && n < 2) continue;                 /* and one character for %2c */
        int r = sscanf(text, formats[k], x.bytes[0], x.bytes[1], x.bytes[2]);
        int q = ml_sscanf(text, formats[k], y.bytes[0], y.bytes[1], y.bytes[2]);
        int same;
        if (k == 15) {
            same = r == q && (r < 1 || !strcmp(x.ptr, y.ptr)) && !memcmp(x.bytes[1], y.bytes[1], 128);
            if (r > 0) free(x.ptr);
            if (q > 0) ml_free(y.ptr);
        } else {
            same = r == q && !memcmp(&x, &y, sizeof(x));
        }
        CHECK(same, "\"%s\" as \"%s\": %d but %d", text, formats[k], r, q);
    }
}
