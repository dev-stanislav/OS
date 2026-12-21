/* Builtins, constants and C11 features.  The output must be the same with
 * clang and with tcc. */
#include <alloca.h>
#include <assert.h>
#include <byteswap.h>
#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <inttypes.h>
#include <iso646.h>
#include <limits.h>
#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdnoreturn.h>
#include <string.h>
#include <wchar.h>

static const double specials[] = { NAN, INFINITY, -INFINITY, HUGE_VAL, 0.0, -0.0, 1.5, -2.5, DBL_MIN / 4, DBL_MAX };
static const float float_specials[] = { NAN, -INFINITY, -0.0f, FLT_MIN / 4, 1.0f };
static const long double long_specials[] = { NAN, HUGE_VALL, -HUGE_VALL, -0.0L, 1.0L, LDBL_MIN / 4 };
static const uint32_t swapped = __builtin_bswap32(0x01020304);
static const uint64_t swapped64 = __builtin_bswap64(0x0102030405060708ULL);
static const uint16_t swapped16 = __builtin_bswap16(0x0102);
unsigned char table[sizeof(int) * 2 + (INT_MAX > 1000 ? 3 : 0)];

typedef struct Node { const char *name; struct Node *next; int values[4]; } Node;
static Node last = { "last", NULL, { [2] = 7 } };
static Node nodes[] = { [1] = { .name = "b", .next = &last, .values = { 1, 2 } }, [0] = { .name = "a", .next = &nodes[1] } };
static const char *const names[] = { [3] = "three", [1] = "one" };
static int (*const functions[])(int) = { isalpha, isdigit, abs };
struct Anonymous { int kind; union { int number; struct { short low, high; }; }; };
struct Flexible { int count; int items[]; };
_Static_assert(offsetof(struct Anonymous, high) == 6, "layout");
static_assert(sizeof(L'x') == 4 && sizeof(u8"\u00e9") == 3 && sizeof("\u20ac") == 4 && sizeof(L"\u00e9") == 8, "literals");

#define TYPE(x) _Generic((x), int: "int", unsigned: "unsigned", long: "long", unsigned long: "unsigned long", \
    long long: "long long", unsigned long long: "unsigned long long", double: "double", float: "float", \
    long double: "long double", char *: "char *", const char *: "const char *", default: "other")
#define SHOW(format, value) printf("%s = " format "\n", #value, value)
#define CLASSES(x) printf("%s: nan %d inf %d finite %d normal %d sign %d class %d\n", #x, !!isnan(x), !!isinf(x), \
    !!isfinite(x), !!isnormal(x), !!signbit(x), fpclassify(x))
#define COMPARE(x, y) printf("%s, %s: %d%d%d%d%d%d\n", #x, #y, !!isless(x, y), !!islessequal(x, y), \
    !!isgreater(x, y), !!isgreaterequal(x, y), !!islessgreater(x, y), !!isunordered(x, y))

static noreturn void leave(int status) { exit(status); }
static inline int square(int x) { return x * x; }
static int sum_vla(int n)
{
    int values[n], total = 0;
    for (int i = 0; i < n; i++) values[i] = square(i);
    for (int i = 0; i < (int)(sizeof(values) / sizeof(*values)); i++) total += values[i];
    return total;
}
static size_t with_alloca(size_t n)
{
    char *p = alloca(n), *q = alloca(1);
    memset(p, 'x', n - 1);
    p[n - 1] = 0;
    *q = 'y';
    return strlen(p) + ((uintptr_t)p % 16) + ((uintptr_t)q % 16) + *q;
}
static const char *where(void) { return __func__; }
static uint64_t mix(uint64_t x) { return (x ^ x >> 30) * 0xbf58476d1ce4e5b9ULL; }

int main(void)
{
    for (size_t i = 0; i < sizeof(specials) / sizeof(*specials); i++) CLASSES(specials[i]);
    for (size_t i = 0; i < sizeof(float_specials) / sizeof(*float_specials); i++) CLASSES(float_specials[i]);
    for (size_t i = 0; i < sizeof(long_specials) / sizeof(*long_specials); i++) CLASSES(long_specials[i]);
    COMPARE(1.0, 2.0);
    COMPARE(2.0f, 2.0);
    COMPARE(3.0L, 2);
    COMPARE(specials[0], 1.0);
    SHOW("%g", specials[0]);
    SHOW("%g", -specials[1]);
    SHOW("%d", specials[0] == specials[0]);

    volatile unsigned u = 0x00ff1200;
    volatile unsigned long long ull = 0x0000a00000000000ULL;
    SHOW("%x", bswap_32(u)), SHOW("%x", bswap_16(u)), SHOW("%llx", (unsigned long long)bswap_64(ull));
    SHOW("%x", bswap_16(0x1234)), SHOW("%x", bswap_32(0x12345678u + 1)), SHOW("%x", swapped);
    SHOW("%" PRIx64, swapped64), SHOW("%x", swapped16);
    SHOW("%d", __builtin_clz(u)), SHOW("%d", __builtin_ctz(u)), SHOW("%d", __builtin_ffs(u));
    SHOW("%d", __builtin_popcount(u)), SHOW("%d", __builtin_parity(u)), SHOW("%d", __builtin_ffs(0));
    SHOW("%d", __builtin_clzll(ull)), SHOW("%d", __builtin_ctzll(ull)), SHOW("%d", __builtin_popcountll(ull));
    SHOW("%d", (int)(8 * sizeof(long)) - __builtin_clzl(u)), SHOW("%d", __builtin_ctzl(u));
    SHOW("%d", (int)__builtin_expect(u == 5, 0)), SHOW("%d", __builtin_constant_p(5));
    SHOW("%d", __builtin_types_compatible_p(int, const int));

    /* 64-bit arithmetic */
    volatile long long a = -1234567890123456789LL, b = 987654321;
    volatile unsigned long long c = 0xfedcba9876543210ULL, d = 0x123456789ULL;
    volatile int shift = 37;
    SHOW("%lld", a * b), SHOW("%lld", a / b), SHOW("%lld", a % b), SHOW("%llu", c / d), SHOW("%llu", c % d);
    SHOW("%lld", a >> shift), SHOW("%llx", c >> shift), SHOW("%llx", c << shift), SHOW("%d", a < b);
    SHOW("%llu", c + d), SHOW("%lld", -a), SHOW("%d", !a), SHOW("%" PRIu64, mix(c));
    SHOW("%.17g", (double)a), SHOW("%.17g", (double)c), SHOW("%.9g", (float)c), SHOW("%.21Lg", (long double)c);
    volatile double big = 1.8e19, small = -3.99;
    SHOW("%llu", (unsigned long long)big), SHOW("%lld", (long long)small), SHOW("%d", (int)small);
    SHOW("%llu", (unsigned long long)(float)big), SHOW("%u", (unsigned)4e9), SHOW("%d", (signed char)300);

    /* literals and types */
    printf("%s %s %s %s %s %s\n", TYPE(1), TYPE(1u), TYPE(1L), TYPE(1ULL), TYPE(1.0f), TYPE(1.0L));
    printf("%s %s %s\n", TYPE("text"), TYPE('c'), TYPE((short)1 + (char)1));
    printf("%s %s %s\n", TYPE(0x80000000), TYPE((size_t)0), TYPE((int64_t)0));
    SHOW("%g", 0x1.8p3), SHOW("%.17g", 0.1), SHOW("%.17g", 1e-320), SHOW("%d", '\x7f' + '\101' + '\n');
    SHOW("%s", "adjacent " "strings \u00e9 \x41" "B"), SHOW("%ls", L"wide \u20ac");
    SHOW("%zu", sizeof(table)), SHOW("%zu", alignof(max_align_t) / alignof(long double));

    /* initialisers */
    for (Node *n = nodes; n; n = n->next) printf("%s %d %d %d\n", n->name, n->values[0], n->values[1], n->values[2]);
    printf("%s %s %d %d %d\n", names[1], names[3], names[2] == NULL, !!functions[0]('x'), functions[2](-5));
    struct Anonymous anonymous = { .kind = 1, .low = 2, .high = 3 };
    SHOW("%x", (unsigned)anonymous.number);
    int *literal = (int[]){ 1, 2, 3, [5] = 6 };
    printf("%d %d %d\n", literal[1], literal[4], literal[5]);
    struct Flexible *flexible = malloc(sizeof(*flexible) + 3 * sizeof(int));
    flexible->count = 3;
    for (int i = 0; i < 3; i++) flexible->items[i] = i * 10;
    SHOW("%d", flexible->items[flexible->count - 1]);
    free(flexible);
    static alignas(64) char aligned[3] = "ab";
    SHOW("%d", (int)((uintptr_t)aligned % 64)), SHOW("%s", aligned);

    /* statements */
    SHOW("%d", sum_vla(20)), SHOW("%zu", with_alloca(1000)), SHOW("%zu", with_alloca(3)), SHOW("%s", where());
    int count = 0;
    for (int i = 0; i < 40; i++) {
        switch (i) {
        case 0 ... 4: count += 1; break;
        case 5: count += 10;                    /* fall through */
        case 6: count += 100; break;
        default: if (i > 30) goto out; continue;
        }
    }
out:
    SHOW("%d", count);
    SHOW("%d", ({ int t = count; t + 1; }));
    bool flag = (bool)0.5;
    flag ^= true;
    SHOW("%d", flag or not flag and true);
    errno = ERANGE;
    SHOW("%d", errno == ERANGE);
    fflush(stdout);
    leave(flag ? 1 : 0);
}
