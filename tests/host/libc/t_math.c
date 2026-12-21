#define _GNU_SOURCE
#include "test.h"
#include <fenv.h>
#include <math.h>

/* name, tolerance in ulp: 0 = the same bits, -1 = but any zero */
#define UNARY(X) X(sin, 1) X(cos, 1) X(tan, 1) X(asin, 1) X(acos, 1) X(atan, 1) X(sinh, 2) X(cosh, 2)     \
    X(tanh, 2) X(asinh, 2) X(acosh, 3) X(atanh, 2) X(exp, 1) X(exp2, 1) X(exp10, 4) X(expm1, 1) X(log, 1) \
    X(log2, 1) X(log10, 2) X(log1p, 2) X(sqrt, 0) X(cbrt, 4) X(erf, 1) X(erfc, 6) X(ceil, 0) X(floor, 0)  \
    X(trunc, 0) X(round, 0) X(rint, 0) X(nearbyint, 0) X(fabs, 0) X(logb, 0)
#define BINARY(X) X(pow, 1) X(atan2, 1) X(hypot, 1) X(fmod, 0) X(remainder, -1) X(fdim, 0) X(fmax, -1) \
    X(fmin, -1) X(copysign, 0) X(nextafter, 0)
#define X(name, ulp) double ml_##name(double); float ml_##name##f(float); long double ml_##name##l(long double);
UNARY(X)
#undef X
#define X(name, ulp) double ml_##name(double, double); float ml_##name##f(float, float); \
    long double ml_##name##l(long double, long double);
BINARY(X)
#undef X
double ml_tgamma(double), ml_lgamma(double), ml_j0(double), ml_y1(double), ml_jn(int, double);
double ml_fma(double, double, double), ml_frexp(double, int *), ml_ldexp(double, int), ml_modf(double, double *);
float ml_fmaf(float, float, float);
double ml_scalbn(double, int), ml_remquo(double, double, int *);
long ml_lrint(double), ml_lround(double);
int ml_ilogb(double);
void ml_sincos(double, double *, double *);

static double special(void)
{
    return (double[]){ 0, -0.0, 1, -1, 0.5, INFINITY, -INFINITY, NAN, 1e300, 5e-324, 2, 1e-300, 0x1p52, 0x1p53,
                       2.5, -2.5 }[below(16)];
}
static double value(void)
{
    union { uint64_t u; double d; } v = { rnd() };
    double x = ldexp((double)(int64_t)rnd(), -63);      /* -1 .. 1 */
    switch (below(6)) {
    case 0: return v.d == v.d ? v.d : NAN;        /* no signalling ones */
    case 1: return x;
    case 2: return x * 100;
    case 3: return below(8) ? x * 1e6 : special();
    case 4: return ldexp(x, (int)below(80) - 40);
    default: return x * 10;
    }
}
static int64_t bits(double x)
{
    int64_t i;
    memcpy(&i, &x, 8);
    return i < 0 ? INT64_MIN - i : i;
}
static int32_t bitsf(float x)
{
    int32_t i;
    memcpy(&i, &x, 4);
    return i < 0 ? INT32_MIN - i : i;
}
static int close_to(double a, double b, int ulp)
{
    if (a != a || b != b) return a != a && b != b;
    if (a == b && ulp >= 0 && !signbit(a) != !signbit(b)) return 0;
    if (ulp < 0) ulp = 0;
    return llabs(bits(a) - bits(b)) <= ulp;
}
static int close_tof(float a, float b, int ulp)
{
    if (a != a || b != b) return a != a && b != b;
    if (a == b && ulp >= 0 && !signbit(a) != !signbit(b)) return 0;
    if (ulp < 0) ulp = 0;
    return llabs((long long)bitsf(a) - bitsf(b)) <= ulp;
}
static int close_tol(long double a, long double b, int ulp)
{
    if (a != a || b != b) return a != a && b != b;
    if (a == b) return ulp < 0 || !signbit(a) == !signbit(b);
    if (isinf(a) || isinf(b)) return 0;
    return fabsl(a - b) <= ulp * (nextafterl(fabsl(a), INFINITY) - fabsl(a));
}

TEST(math_double)
{
    for (int i = 0; i < 100000 * scale; i++) {
        double x = value(), y = value(), a, b;
#define X(name, ulp) a = name(x), b = ml_##name(x);                            \
        CHECK(close_to(a, b, ulp), #name "(%a): %a but %a", x, a, b);
        UNARY(X)
#undef X
#define X(name, ulp) a = name(x, y), b = ml_##name(x, y);                      \
        CHECK(close_to(a, b, ulp), #name "(%a, %a): %a but %a", x, y, a, b);
        BINARY(X)
#undef X
    }
}
TEST(math_float)
{
    for (int i = 0; i < 100000 * scale; i++) {
        float x = (float)value(), y = (float)value(), a, b;
#define X(name, ulp) a = name##f(x), b = ml_##name##f(x);                      \
        CHECK(close_tof(a, b, ulp + 2 * (ulp > 0)), #name "f(%a): %a but %a", x, a, b);
        UNARY(X)
#undef X
#define X(name, ulp) a = name##f(x, y), b = ml_##name##f(x, y);                \
        CHECK(close_tof(a, b, ulp + 2 * (ulp > 0)), #name "f(%a, %a): %a but %a", x, y, a, b);
        BINARY(X)
#undef X
    }
}
/* powl() works in the 64 bits of its result, so huge results lose some. */
#define LONG_ULP(name, ulp) (!strcmp(#name, "pow") || !strcmp(#name, "exp10") ? 16384 : 4 * ulp)
TEST(math_long)
{
    for (int i = 0; i < 50000 * scale; i++) {
        long double x = value() * (1 + below(2) / 3.0L), y = value(), a, b;
#define X(name, ulp) a = name##l(x), b = ml_##name##l(x);                      \
        CHECK(close_tol(a, b, LONG_ULP(name, ulp)), #name "l(%La): %La but %La", x, a, b);
        UNARY(X)
#undef X
#define X(name, ulp) a = name##l(x, y), b = ml_##name##l(x, y);                \
        CHECK(close_tol(a, b, LONG_ULP(name, ulp)), #name "l(%La, %La): %La but %La", x, y, a, b);
        BINARY(X)
#undef X
    }
}
TEST(math_other)
{
    for (int i = 0; i < 100000 * scale; i++) {
        double x = value(), y = value(), z = value(), a, b, pa, pb;
        int na, nb, n = (int)below(200) - 100;
        CHECK(close_to(fma(x, y, z), ml_fma(x, y, z), 0), "fma(%a, %a, %a)", x, y, z);
        CHECK(close_tof(fmaf((float)x, (float)y, (float)z), ml_fmaf((float)x, (float)y, (float)z), 0));
        a = frexp(x, &na), b = ml_frexp(x, &nb);
        CHECK(close_to(a, b, 0) && (na == nb || !isfinite(x)), "frexp %a", x);
        CHECK(close_to(ldexp(x, n * 10), ml_ldexp(x, n * 10), 0), "ldexp(%a, %d)", x, n * 10);
        CHECK(close_to(scalbn(x, n), ml_scalbn(x, n), 0));
        a = modf(x, &pa), b = ml_modf(x, &pb);
        CHECK(close_to(a, b, 0) && close_to(pa, pb, 0), "modf %a", x);
        if (isfinite(x) && y != 0 && y == y) {
            a = remquo(x, y, &na), b = ml_remquo(x, y, &nb);
            CHECK(close_to(a, b, 0) && (na & 7) == (nb & 7), "remquo(%a, %a) %d %d", x, y, na, nb);
        }
        if (fabs(x) < 1e18) CHECK(lrint(x) == ml_lrint(x) && lround(x) == ml_lround(x), "%a", x);
        if (isfinite(x) && x) CHECK(ilogb(x) == ml_ilogb(x));
        ml_sincos(x, &pa, &pb);
        CHECK(close_to(sin(x), pa, 1) && close_to(cos(x), pb, 1));
        if (fabs(x) < 1000) {
            if (x > -170 && x < 171) {
                a = tgamma(x), b = ml_tgamma(x);
                CHECK(close_to(a, b, 10), "tgamma(%a) %a %a", x, a, b);
            }
            if (x > 0) {
                a = lgamma(x), b = ml_lgamma(x);
                CHECK(close_to(a, b, 5) || fabs(a - b) < 1e-15, "lgamma(%a) %a %a", x, a, b);
            }
        }
        if (fabs(x) > 1e-3 && fabs(x) < 1e6) {
            CHECK(fabs(j0(x) - ml_j0(x)) < 1e-15 && fabs(jn(3, x) - ml_jn(3, x)) < 1e-14, "%a", x);
            if (x > 0) CHECK(fabs(y1(x) - ml_y1(x)) <= 1e-14 * fmax(1, fabs(y1(x))), "%a", x);
        }
    }
    int modes[] = { FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO };
    for (int m = 0; m < 4; m++) {
        fesetround(modes[m]);
        for (int i = 0; i < 10000; i++) {
            double x = value() * 3;
            double a = rint(x), b = ml_rint(x);
            CHECK(close_to(a, b, 0), "mode %d rint(%a): %a %a", m, x, a, b);
        }
    }
    fesetround(FE_TONEAREST);
}
