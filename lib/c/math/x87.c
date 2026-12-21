/* Functions the processor implements exactly. */
#include "libm.h"

double sqrt(double x)
{
    __asm__("sqrtsd %0, %0" : "+x"(x));
    return x;
}
float sqrtf(float x)
{
    __asm__("sqrtss %0, %0" : "+x"(x));
    return x;
}
long double sqrtl(long double x)
{
    __asm__("fsqrt" : "+t"(x));
    return x;
}
double fabs(double x) { return asdouble(asuint64(x) & -1ull >> 1); }
float fabsf(float x) { return asfloat(asuint(x) & 0x7fffffff); }
long double fabsl(long double x)
{
    __asm__("fabs" : "+t"(x));
    return x;
}
long double rintl(long double x)
{
    __asm__("frndint" : "+t"(x));
    return x;
}
long long llrintl(long double x)
{
    long long r;
    __asm__("fistpll %0" : "=m"(r) : "t"(x) : "st");
    return r;
}
long lrintl(long double x)
{
#ifdef __LP64__
    return llrintl(x);
#else
    long r;
    __asm__("fistpl %0" : "=m"(r) : "t"(x) : "st");
    return r;
#endif
}
/* C2 stays set while the reduction is incomplete. */
long double fmodl(long double x, long double y)
{
    unsigned short status;
    do __asm__("fprem; fnstsw %%ax" : "+t"(x), "=a"(status) : "u"(y));
    while (status & 0x400);
    return x;
}
long double remquol(long double x, long double y, int *quo)
{
    unsigned short status;
    int negative = !!__builtin_signbit(x) != !!__builtin_signbit(y);
    do __asm__("fprem1; fnstsw %%ax" : "+t"(x), "=a"(status) : "u"(y));
    while (status & 0x400);
    /* The low bits of the quotient are in C0 (4), C3 (2) and C1 (1). */
    int q = (status >> 8 & 1) << 2 | (status >> 14 & 1) << 1 | (status >> 9 & 1);
    *quo = negative ? -q : q;
    return x;
}
long double remainderl(long double x, long double y)
{
    int quo;
    return remquol(x, y, &quo);
}
