#include <stdio.h>
#include <string.h>
#include "abi.h"

static int errors;
extern int common_number;

static void check(int ok, const char *what, int line)
{
    if (ok) return;
    printf("abi_caller.c:%d: %s is wrong\n", line, what);
    errors++;
}
#define CHECK(condition) check(condition, #condition, __LINE__)

#define SIZE(T) (sizeof(T) == sizeof(L1) && _Alignof(T) == _Alignof(L1) ? 10 : (int)sizeof(T))
#define CALLS(T)                                                               \
    static T again_##T(T *v) { return *v; }                                    \
    static T either_##T(int c, T *v, T *w) { return c ? *v : *w; }             \
    static void test_##T(void)                                                 \
    {                                                                          \
        T a, b, c, d;                                                          \
        fill(&a, SIZE(T), 1), fill(&b, SIZE(T), 2), fill(&c, SIZE(T), 3), fill(&d, SIZE(T), 4); \
        check(take_##T(a) == sum(&a, SIZE(T)), "take_" #T, __LINE__);          \
        T r = return_##T(3);                                                   \
        check(!memcmp(&r, &c, SIZE(T)), "return_" #T, __LINE__);               \
        check(take_##T(return_##T(4)) == sum(&d, SIZE(T)), "take_" #T "(return_" #T ")", __LINE__); \
        check(take_many_##T(1, a, 2, b, 3, c, 4, d, 5) ==                      \
              sum(&a, SIZE(T)) + 3 * sum(&b, SIZE(T)) + 5 * sum(&c, SIZE(T)) + 7 * sum(&d, SIZE(T)) + 54321, \
              "take_many_" #T, __LINE__);                                      \
        /* structures that are not simple variables */                        \
        check(take_many_##T(1, *address_##T(1), 2, return_##T(2), 3, again_##T(&c), 4, \
                            either_##T(errors < 0, &a, &d), 5) ==                \
              sum(&a, SIZE(T)) + 3 * sum(&b, SIZE(T)) + 5 * sum(&c, SIZE(T)) + 7 * sum(&d, SIZE(T)) + 54321, \
              "take_many_" #T " with expressions", __LINE__);                  \
    }
EACH_STRUCT(CALLS)

static int callback(int a, double b, void *context) { return a * 1000 + (int)(b * 100) + *(int *)context; }
static int list(const char *types, ...)
{
    va_list ap;
    int result;
    va_start(ap, types);
    result = variadic_list(types, ap);
    va_end(ap);
    return result;
}
/* What variadic() computes. */
static int expected(int n, const double *v)
{
    double total = 0;
    for (int round = 1; round <= 2; round++)
        for (int i = 0; i < n; i++) total = total * 1.5 + round * v[i];
    return (int)total;
}

int main(void)
{
#define RUN(T) test_##T();
    EACH_STRUCT(RUN)
    CHECK(many_ints(1, 2, 3, 4, 5, 6, 7, 8, 9, 10) == 385);
    CHECK(many_ints(-1, -2, -3, -4, 250, -6, -7, 8, -9, -10) == -1 - 4 - 9 - 16 + 1250 - 36 - 49 + 64 - 81 - 100);
    CHECK(many_doubles(1, 2, 3, 4, 5, 6, 7, 8, 9, 10) == 385);
    CHECK(mixed(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, &shared_number, 14, 15, 16, 17) == 1786);

    volatile int big = 0x12345681;
    CHECK(return_char(big) == -127);
    CHECK(return_uchar(big) == 129);
    CHECK(return_short(0x12348001) == -32767);
    CHECK(return_bool(big) == 1);
    CHECK(return_bool(0x10000) == 0);
    CHECK(return_bool(0x10000) + return_bool(big) == 1);
    CHECK(return_long_long(big) == 0x1234568112345681LL);
    CHECK(return_float(-7) == -1.75f);
    CHECK(return_double(-7) == -0.875);
    CHECK(return_long_double(-7) == -0.4375L);
    CHECK(take_small(big, big, big, big, big) == -127 * 2 + 129 * 3 + 0x5681 * 5 + 0x5681 * 7 + 11);

    int context = 4;
    CHECK(call(callback, &context) == 1254 + 3054);
    CHECK(get_callback()(7, 0.3, &context) == 707);

    S8 s8 = { 3, 4 };
    S12 s12 = { 1, 2, 3 };
    S40 s40 = { { 10, [9] = 20 } };
    F2 f2 = { 1.5f, 2.5f };
    D2 d2 = { 0.5, 0.25 };
    CHECK(variadic("iLdlDp", 1, 2LL, 3.5, 4L, 5.25L, &context) ==
          expected(6, (double[]){ 1, 2, 3.5, 4, 5.25, 4 }));
    CHECK(list("iLdlDp", 1, 2LL, 3.5, 4L, 5.25L, &context) == expected(6, (double[]){ 1, 2, 3.5, 4, 5.25, 4 }));
    CHECK(variadic("iiiiiiiiii", 1, 2, 3, 4, 5, 6, 7, 8, 9, 10) ==
          expected(10, (double[]){ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 }));
    CHECK(variadic("dddddddddid", 1., 2., 3., 4., 5., 6., 7., 8., 9., 10, 11.) ==
          expected(11, (double[]){ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }));
    CHECK(variadic("8c4F2id8c", s8, s12, s40, f2, d2, 6, 7., s8, s12) ==
          expected(9, (double[]){ 11, 14, 30, 6.5, 1, 6, 7, 11, 14 }));
    M1 m1 = { 7, 0.5 };
    M6 m6 = { 1.5f, 0.25f, 9 };
    F4 f4 = { 1, 2, 3, 4 };
    CHECK(variadic("1i6d16f26116611", m1, 1, m6, 2., m1, m6, f4, d2, m6, m1, m1, m6, m6, m1, m1) ==
          expected(15, (double[]){ 8, 1, 29, 2, 8, 29, 4, 1, 29, 8, 8, 29, 29, 8, 8 }));
    CHECK(list("1i6d16f26116611", m1, 1, m6, 2., m1, m6, f4, d2, m6, m1, m1, m6, m6, m1, m1) ==
          expected(15, (double[]){ 8, 1, 29, 2, 8, 29, 4, 1, 29, 8, 8, 29, 29, 8, 8 }));
    CHECK(variadic("ddddddd2d", 1., 2., 3., 4., 5., 6., 7., d2, 9.) ==
          expected(9, (double[]){ 1, 2, 3, 4, 5, 6, 7, 1, 9 }));
    CHECK(variadic_struct("iid", 1, 2, 3.).a[9] == expected(3, (double[]){ 1, 2, 3 }));
    CHECK(list("i8c4F2id8c", 1, s8, s12, s40, f2, d2, 6, 7., s8, s12) ==
          expected(10, (double[]){ 1, 11, 14, 30, 6.5, 1, 6, 7, 11, 14 }));

    Bits mine, theirs;
    memset(&mine, 0, sizeof(mine));
    memset(&theirs, 0, sizeof(theirs));
    mine.a = 5, mine.b = 21, mine.c = -33, mine.d = 0x1234567891ULL, mine.e = 2, mine.f = 1, mine.g = -200;
    set_bits(&theirs);
    CHECK(get_bits(&mine));
    CHECK(!memcmp(&mine, &theirs, sizeof(mine)));

    CHECK(shared_number == 5 && !strcmp(shared_text, "shared"));
    CHECK(shared_struct.a == 77 && shared_struct.b == 'x');
    common_number += 2;
    CHECK(common_number == 2);
    printf("%d errors\n", errors);
    return errors != 0;
}
