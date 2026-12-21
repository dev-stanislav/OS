/* Floating point numbers and <math.h>. */
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

typedef double Function(double x);

/* Simpson's rule. */
static double integrate(Function *f, double from, double to, int steps)
{
    double width = (to - from) / steps, sum = f(from) + f(to);
    for (int i = 1; i < steps; i++) sum += f(from + i * width) * (i % 2 ? 4 : 2);
    return sum * width / 3;
}

/* Newton's method with a numeric derivative. */
static double root(Function *f, double x)
{
    for (int i = 0; i < 50; i++) {
        double step = 1e-6, slope = (f(x + step) - f(x - step)) / (2 * step), next = x - f(x) / slope;
        if (fabs(next - x) < 1e-12) return next;
        x = next;
    }
    return NAN;
}

static double bell(double x) { return exp(-x * x); }
static double cubic(double x) { return x * x * x - 2 * x - 5; }

static uint64_t factorial(int n) { return n < 2 ? 1 : n * factorial(n - 1); }

static int count_primes(int limit)
{
    static unsigned char composite[100001];
    int count = 0;
    for (int i = 2; i <= limit; i++) {
        if (composite[i]) continue;
        count++;
        for (int64_t j = (int64_t)i * i; j <= limit; j += i) composite[j] = 1;
    }
    return count;
}

int main(void)
{
    const double pi = acos(-1);

    printf("   x     sin      cos      sqrt     log      exp\n");
    for (double x = 0.5; x <= 2.5; x += 0.5)
        printf("%5.2f %8.5f %8.5f %8.5f %8.5f %8.5f\n", x, sin(x), cos(x), sqrt(x), log(x), exp(x));

    printf("integral of exp(-x*x): %.9f, sqrt(pi) is %.9f\n", integrate(bell, -8, 8, 1000), sqrt(pi));
    printf("root of x^3 - 2x - 5: %.9f\n", root(cubic, 2));
    printf("pow %g, hypot %g, cbrt %g, atan2 %.6f, fmod %g\n", pow(2, 0.5), hypot(3, 4), cbrt(27),
           atan2(1, -1), fmod(7.5, 2));
    printf("floor %g, ceil %g, trunc %g, round %g, rint %g\n", floor(-2.5), ceil(-2.5), trunc(-2.5),
           round(-2.5), rint(-2.5));
    printf("tgamma %g, erf %.6f, log2 %g, log10 %g, expm1 %.6g\n", tgamma(6), erf(1), log2(1024), log10(1000),
           expm1(1e-5));

    int exponent;
    double whole, fraction = modf(-3.75, &whole), mantissa = frexp(20, &exponent);
    printf("-3.75 = %g + %g, 20 = %g * 2^%d, ldexp %g\n", whole, fraction, mantissa, exponent, ldexp(0.625, 5));
    printf("nan %d, infinite %d, sign %d, limits %d %d\n", isnan(NAN) != 0, isinf(HUGE_VAL) != 0,
           signbit(-0.0) != 0, DBL_DIG, FLT_DIG);
    printf("20! = %llu, primes up to 100000: %d\n", (unsigned long long)factorial(20), count_primes(100000));
    printf("rounding: %d %d %ld %lld\n", (int)3.99, (int)-3.99, lround(2.5), (long long)1e15);
    return 0;
}
