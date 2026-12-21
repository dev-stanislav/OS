/* printf() and scanf() with every kind of value. */
#include <inttypes.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

static void integers(void)
{
    signed char c = -100;
    short s = -30000;
    long l = -2000000000L;
    unsigned long long big = 18446744073709551615ULL;

    printf("%hhd %hd %d %ld %lld\n", c, s, INT_MIN, l, LLONG_MIN);
    printf("%u %lu %llu\n", UINT_MAX, 4000000000UL, big);
    printf("%x %X %#x %o %#o\n", 48879, 48879, 48879, 511, 511);
    printf("[%6d] [%-6d] [%06d] [%+d] [% d] [%.4d]\n", 42, 42, 42, 42, 42, 42);
    printf("[%*d] [%-*d]\n", 8, 123, 8, 123);
    printf("%zu %td %jd\n", sizeof(int), (ptrdiff_t)-5, (intmax_t)-6);
}

/* <inttypes.h> has formats for the types of <stdint.h>; int64_t is computed
 * with 64 bits on every machine, also on a 32-bit one. */
static void wide_integers(void)
{
    int64_t a = INT64_C(1234567890123456789), b = -987654321;
    uint64_t bits = UINT64_C(0xf0f0f0f0f0f0f0f0);

    printf("%" PRId64 " + %" PRId64 " = %" PRId64 "\n", a, b, a + b);
    printf("%" PRId64 " * 7 = %" PRId64 "\n", b, b * 7);
    printf("%" PRId64 " / %" PRId64 " = %" PRId64 " rest %" PRId64 "\n", a, b, a / b, a % b);
    printf("%" PRIx64 " >> 12 = %" PRIx64 ", << 12 = %" PRIx64 "\n", bits, bits >> 12, bits << 12);
}

static void floating_point(void)
{
    double pi = 3.14159265358979323846;
    long double third = 1.0L / 3;

    printf("%f %.2f %10.3f [%-10.1f]\n", pi, pi, pi, pi);
    printf("%e %.3E %g %g %g\n", pi * 1e10, pi / 1e10, pi, 1e20, 0.0001);
    printf("%a %.0f %.0f %#.0f\n", 0.5, 2.5, 3.5, 4.0);
    printf("%.20Lf\n", third);
    printf("%f %f %f\n", 1.0 / 0.0, -1.0 / 0.0, 0.0 * -0.0);
}

static void text(void)
{
    char buffer[16];
    int length;

    printf("%c %s [%8s] [%-8s] [%.3s] %%\n", 'A', "text", "right", "left", "cut off");
    printf("%ls %s\n", L"wide \u20ac", "\u041f\u0440\u0438\u0432\u0456\u0442");
    printf("pointers: %d %p\n", (void *)buffer != NULL, (void *)0);
    length = snprintf(buffer, sizeof(buffer), "%s", "longer than the buffer");
    printf("\"%s\" of %d characters\n", buffer, length);
}

static void reading(void)
{
    int number, hexadecimal, count;
    double real;
    char word[10], rest[20];

    count = sscanf("  42 0x1F 2.5e3 word:the rest", "%d %x %lf %9[a-z]:%19[^\n]", &number, &hexadecimal,
                   &real, word, rest);
    printf("%d values: %d %d %g <%s> <%s>\n", count, number, hexadecimal, real, word, rest);
}

int main(void)
{
    integers();
    wide_integers();
    floating_point();
    text();
    reading();
    return 0;
}
