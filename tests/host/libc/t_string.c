#define _GNU_SOURCE
#include "test.h"
#include <ctype.h>
#include <locale.h>
#include <strings.h>
#include <sys/mman.h>
#include <wchar.h>
#include <wctype.h>

void *ml_memcpy(void *, const void *, size_t);
void *ml_memmove(void *, const void *, size_t);
void *ml_memset(void *, int, size_t);
int ml_memcmp(const void *, const void *, size_t);
void *ml_memchr(const void *, int, size_t);
void *ml_memrchr(const void *, int, size_t);
void *ml_memmem(const void *, size_t, const void *, size_t);
size_t ml_strlen(const char *);
size_t ml_strnlen(const char *, size_t);
char *ml_strchr(const char *, int);
char *ml_strrchr(const char *, int);
char *ml_strchrnul(const char *, int);
char *ml_strstr(const char *, const char *);
char *ml_strcasestr(const char *, const char *);
int ml_strcmp(const char *, const char *);
int ml_strncmp(const char *, const char *, size_t);
int ml_strcasecmp(const char *, const char *);
int ml_strncasecmp(const char *, const char *, size_t);
int ml_strverscmp(const char *, const char *);
char *ml_strcpy(char *, const char *);
char *ml_strncpy(char *, const char *, size_t);
char *ml_strcat(char *, const char *);
char *ml_strncat(char *, const char *, size_t);
char *ml_stpcpy(char *, const char *);
size_t ml_strspn(const char *, const char *);
size_t ml_strcspn(const char *, const char *);
char *ml_strpbrk(const char *, const char *);
char *ml_strtok_r(char *, const char *, char **);
char *ml_strsep(char **, const char *);
void ml_qsort(void *, size_t, size_t, int (*)(const void *, const void *));
void *ml_bsearch(const void *, const void *, size_t, size_t, int (*)(const void *, const void *));

static int sign(int x) { return (x > 0) - (x < 0); }

/* Two buffers that end at an inaccessible page: reading past the end faults. */
static char *guarded(size_t size)
{
    char *p = mmap(NULL, size + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    mprotect(p + size, 4096, PROT_NONE);
    return p;
}
static void random_text(char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) s[i] = "abcABC\x80\xff"[below(below(4) ? 2 : 8)];
}

TEST(string_random)
{
    enum { SIZE = 4096 };
    char *x = guarded(SIZE), *y = guarded(SIZE), *u = guarded(SIZE), *v = guarded(SIZE);
    for (int i = 0; i < 300000 * scale; i++) {
        size_t n = below(below(4) ? 40 : 300), m = below(3) ? n : below(40);
        size_t gap = below(3) ? 0 : below(17);
        char *a = x + SIZE - gap - n - 1, *b = y + SIZE - gap - m - 1;
        random_text(a, n);
        if (below(2)) random_text(b, m);
        else memcpy(b, a, m < n ? m : n), random_text(b + (m < n ? m : n), m < n ? 0 : m - n);
        a[n] = b[m] = 0;
        if (n && below(3) == 0) a[below((unsigned)n)] = 'c';
        size_t k = below(350), min = n < m ? n : m;
        int c = "abcABC\x80"[below(8)];
#define SAME(call) CHECK(call == ml_##call, "n %zu m %zu k %zu c %d", n, m, k, c)
#define SIGN(name, ...) CHECK(sign(name(__VA_ARGS__)) == sign(ml_##name(__VA_ARGS__)), "n %zu m %zu", n, m)
        SAME(strlen(a));
        SAME(strnlen(a, k));
        SAME(strchr(a, c));
        SAME(strrchr(a, c));
        SAME(strchrnul(a, c));
        SAME(memchr(a, c, n + 1));
        SAME(memrchr(a, c, n + 1));
        SAME(memchr(a, c, n));
        SAME(strcspn(a, b + (m > 3 ? m - 3 : 0)));
        SAME(strspn(a, b + (m > 3 ? m - 3 : 0)));
        SAME(strpbrk(a, b + (m > 3 ? m - 3 : 0)));
        size_t cut = below(5), few = below(6);
        SAME(strstr(a, b + (m > 4 ? m - cut : 0)));
        SAME(strstr(a, a + (n > 9 ? n - 9 : 0)));
        SAME(strcasestr(a, b + (m > 4 ? m - 3 : 0)));
        SAME(memmem(a, n, b, m > 6 ? few : m));
        SIGN(strcmp, a, b);
        SIGN(strncmp, a, b, k);
        SIGN(strcasecmp, a, b);
        SIGN(strncasecmp, a, b, k);
        SIGN(memcmp, a, b, min);
        char *d = u + SIZE - gap - n - 1, *e = v + SIZE - gap - n - 1;
        CHECK(ml_strcpy(e, a) == e && !memcmp(e, a, n + 1));
        CHECK(ml_stpcpy(e, a) == e + n);
        memset(d, 'z', n + 1), memset(e, 'z', n + 1);
        if (n) strncpy(d, b, n), ml_strncpy(e, b, n);
        CHECK(!memcmp(d, e, n + 1), "strncpy %zu %zu", n, m);
        size_t from = below((unsigned)n + 1), to = below((unsigned)n + 1);
        size_t len = n - (from > to ? from : to);
        memcpy(d, a, n), memcpy(e, a, n);
        memmove(d + to, d + from, len), ml_memmove(e + to, e + from, len);
        CHECK(!memcmp(d, e, n + 1), "memmove %zu -> %zu %zu", from, to, len);
        ml_memset(e + from, c, n - from), memset(d + from, c, n - from);
        CHECK(!memcmp(d, e, n + 1), "memset %zu %zu", from, n);
        ml_memcpy(e + from, a + from, n - from), memcpy(d + from, a + from, n - from);
        CHECK(!memcmp(d, e, n + 1), "memcpy %zu %zu", from, n);
        char t[2000], w[2000];
        strcpy(t, a), strcpy(w, a);
        strncat(t, b, k), ml_strncat(w, b, k);
        CHECK(!strcmp(t, w));
        strcat(t, a), ml_strcat(w, a);
        CHECK(!strcmp(t, w));
        char *st = NULL, *sw = NULL, *p = strtok_r(t, "ab", &st), *q = ml_strtok_r(w, "ab", &sw);
        for (; p && q; p = strtok_r(NULL, "ab", &st), q = ml_strtok_r(NULL, "ab", &sw))
            CHECK(p - t == q - w && !strcmp(p, q));
        CHECK(!p && !q);
    }
    for (int i = 0; i < 100000 * scale; i++) {
        char a[12], b[12];
        for (int k = 0; k < 11; k++) a[k] = "0129a."[below(6)], b[k] = below(3) ? a[k] : "0129a."[below(6)];
        a[below(12)] = b[below(12)] = a[11] = b[11] = 0;
        CHECK(sign(strverscmp(a, b)) == sign(ml_strverscmp(a, b)), "%s %s", a, b);
    }
    static char big1[300000], big2[300000];             /* the paths for large blocks */
    for (int i = 0; i < 300; i++) {
        size_t n = below(150000), from = below(150000), to = below(150000);
        for (size_t k = 0; k < sizeof(big1); k += 1 + below(64)) big1[k] = big2[k] = (char)rnd();
        memmove(big1 + to, big1 + from, n), ml_memmove(big2 + to, big2 + from, n);
        CHECK(!memcmp(big1, big2, sizeof(big1)), "%zu -> %zu, %zu", from, to, n);
    }
}

struct item { int key, seq; char pad[17]; };
static long compares;
static int by_key(const void *a, const void *b)
{
    compares++;
    return ((const struct item *)a)->key - ((const struct item *)b)->key;
}
static int by_int(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    compares++;
    return (x > y) - (x < y);
}
static int by_byte(const void *a, const void *b) { return *(const unsigned char *)a - *(const unsigned char *)b; }
TEST(qsort_random)
{
    static struct item a[2000], b[2000];
    static int v[100000], w[100000];
    for (int i = 0; i < 2000 * scale; i++) {
        size_t n = below(below(10) ? 60 : 2000);
        for (size_t k = 0; k < n; k++) a[k] = (struct item){ (int)below(i % 3 ? 1000000 : 5), (int)k, "" };
        memcpy(b, a, sizeof(a));
        qsort(a, n, sizeof(*a), by_key);
        ml_qsort(b, n, sizeof(*b), by_key);
        long sum = 0;
        for (size_t k = 0; k < n; k++) {
            CHECK(a[k].key == b[k].key, "n %zu", n);
            sum += b[k].seq;
        }
        CHECK(sum == (long)n * ((long)n - 1) / 2);      /* nothing lost or doubled */
        if (n) {
            struct item *hit = ml_bsearch(&a[n / 2], b, n, sizeof(*b), by_key), none = { -1, 0, "" };
            CHECK(hit && hit->key == a[n / 2].key);
            CHECK(!ml_bsearch(&none, b, n, sizeof(*b), by_key));
        }
        unsigned char s[64];
        for (int k = 0; k < 64; k++) s[k] = (unsigned char)rnd();
        ml_qsort(s, 64, 1, by_byte);
        for (int k = 1; k < 64; k++) CHECK(s[k - 1] <= s[k]);
    }
    for (int kind = 0; kind < 6; kind++) {              /* patterns that break quick sorts */
        for (int k = 0; k < 100000; k++)
            v[k] = kind == 0 ? k : kind == 1 ? -k : kind == 2 ? k % 1000 : kind == 3 ? 7
                   : kind == 4 ? (k < 50000 ? k : 100000 - k) : (int)rnd();
        memcpy(w, v, sizeof(v));
        compares = 0;
        ml_qsort(w, 100000, sizeof(int), by_int);
        CHECK(compares < 100000L * 60, "kind %d: %ld comparisons", kind, compares);
        qsort(v, 100000, sizeof(int), by_int);
        CHECK(!memcmp(v, w, sizeof(v)), "kind %d", kind);
    }
}

#define CLASSES(X) X(alpha) X(digit) X(alnum) X(upper) X(lower) X(space) X(punct) X(print) X(cntrl) \
        X(xdigit) X(graph) X(blank)
#define X(name) int ml_is##name(int); int ml_isw##name(wint_t);
CLASSES(X)
#undef X
int ml_tolower(int);
int ml_toupper(int);
wint_t ml_towlower(wint_t);
wint_t ml_towupper(wint_t);
int ml_wcwidth(wchar_t);
size_t ml_mbrtowc(wchar_t *, const char *, size_t, mbstate_t *);
size_t ml_wcrtomb(char *, wchar_t, mbstate_t *);
size_t ml_mbstowcs(wchar_t *, const char *, size_t);
size_t ml_wcstombs(char *, const wchar_t *, size_t);

TEST(ctype_ascii)
{
    for (int c = -1; c < 256; c++) {
        /* bytes above 127 are not letters: the encoding is UTF-8 */
#define X(name) CHECK(!is##name(c) == !ml_is##name(c), #name " %d", c);
        CLASSES(X)
#undef X
        CHECK(tolower(c) == ml_tolower(c) && toupper(c) == ml_toupper(c), "%d", c);
    }
}
TEST(wctype_unicode)
{
    /* Tables of different Unicode versions differ a little. */
    int differ[14] = { 0 };
    for (wint_t c = 0; c < 0x110000; c++) {
        int k = 0;
#define X(name) differ[k++] += !isw##name(c) != !ml_isw##name(c);
        CLASSES(X)
#undef X
        differ[k++] += towlower(c) != ml_towlower(c);
        differ[k++] += towupper(c) != ml_towupper(c);
    }
    static const char *const names[] = { "alpha", "digit", "alnum", "upper", "lower", "space", "punct",
                                         "print", "cntrl", "xdigit", "graph", "blank", "tolower", "toupper" };
    static const int limit[] = { 9000, 0, 9000, 300, 300, 4, 9000, 6000, 10, 0, 6000, 4, 60, 60 };
    for (int k = 0; k < 14; k++) CHECK(differ[k] <= limit[k], "%s: %d differences", names[k], differ[k]);
    static const wchar_t ukrainian[] = L"АБВГҐДЕЄЖЗИІЇЙКЛМНОПРСТУФХЦЧШЩЬЮЯ";
    for (const wchar_t *p = ukrainian; *p; p++) {
        CHECK(ml_iswupper((wint_t)*p) && ml_iswalpha((wint_t)*p));
        CHECK(ml_towlower((wint_t)*p) == towlower((wint_t)*p) && ml_iswlower(ml_towlower((wint_t)*p)));
        CHECK(ml_towupper(ml_towlower((wint_t)*p)) == (wint_t)*p && ml_wcwidth(*p) == 1);
    }
    CHECK(ml_wcwidth(0x4e2d) == 2 && ml_wcwidth(0x301) == 0 && ml_wcwidth(0x1f600) == 2 && ml_wcwidth(7) == -1);
}
TEST(utf8_random)
{
    for (int i = 0; i < 500000 * scale; i++) {
        char s[9];
        int n = (int)below(9);
        for (int k = 0; k < n; k++)
            s[k] = (char)(below(3) ? 0x80 | below(64) : below(2) ? 0xc0 | below(64) : below(128));
        s[n] = 0;
        wchar_t a = 0, b = 0;
        mbstate_t x, y;
        memset(&x, 0, sizeof(x)), memset(&y, 0, sizeof(y));
        size_t p = mbrtowc(&a, s, (size_t)n, &x), q = ml_mbrtowc(&b, s, (size_t)n, &y);
        if (a > 0x10ffff || (unsigned char)s[0] >= 0xf5) p = (size_t)-1, a = 0;     /* glibc is lax */
        if (p == (size_t)-2 && q == (size_t)-1) p = q;      /* finds the error later */
        CHECK(p == q && a == b, "%zd %zd %x %x (%02x %02x %02x %02x)", p, q, a, b, (unsigned char)s[0],
              (unsigned char)s[1], (unsigned char)s[2], (unsigned char)s[3]);
        wchar_t w1[10], w2[10];
        p = mbstowcs(w1, s, 10), q = ml_mbstowcs(w2, s, 10);
        if (!strpbrk(s, "\xf4\xf5\xf6\xf7\xf8\xf9\xfa\xfb\xfc\xfd"))
            CHECK(p == q && (p == (size_t)-1 || !wmemcmp(w1, w2, p + 1)));
        char m1[8] = "", m2[8] = "";
        wchar_t c = (wchar_t)(rnd() >> (43 + below(16)));
        if (c > 0x10ffff) c -= 0x100000;
        p = wcrtomb(m1, c, NULL), q = ml_wcrtomb(m2, c, NULL);
        CHECK(p == q && (p == (size_t)-1 || !memcmp(m1, m2, p)), "%x %zd %zd", c, p, q);
    }
    /* A character that arrives byte by byte. */
    mbstate_t st;
    memset(&st, 0, sizeof(st));
    wchar_t c = 0;
    CHECK(ml_mbrtowc(&c, "\xe2", 1, &st) == (size_t)-2 && ml_mbrtowc(&c, "\x82", 1, &st) == (size_t)-2
          && ml_mbrtowc(&c, "\xac", 1, &st) == 1 && c == 0x20ac);
}
