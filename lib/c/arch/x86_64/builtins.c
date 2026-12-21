/* Compiler support for x86_64: division of __int128. */
#include <stdint.h>

typedef unsigned __int128 u128;
typedef __int128 s128;
typedef uint64_t u64;

u128 __udivmodti4(u128 n, u128 d, u128 *rem);
u128 __udivti3(u128 n, u128 d);
u128 __umodti3(u128 n, u128 d);
s128 __divti3(s128 n, s128 d);
s128 __modti3(s128 n, s128 d);

static inline u64 divide(u64 hi, u64 lo, u64 d, u64 *rem)
{
    u64 q;
    __asm__("divq %4" : "=a"(q), "=d"(*rem) : "a"(lo), "d"(hi), "rm"(d) : "cc");
    return q;
}

/* The same method as for 64 bits on i686 (arch/i386/builtins.c). */
u128 __udivmodti4(u128 n, u128 d, u128 *rem)
{
    u64 hi = (u64)(n >> 64), lo = (u64)n, r;
    if (!(d >> 64)) {
        u64 q_hi = 0;
        if (hi >= (u64)d) q_hi = divide(0, hi, (u64)d, &hi);
        u64 q_lo = divide(hi, lo, (u64)d, &r);
        *rem = r;
        return (u128)q_hi << 64 | q_lo;
    }
    if (d > n) {
        *rem = n;
        return 0;
    }
    unsigned shift = (unsigned)__builtin_clzll((u64)(d >> 64));
    u128 half = n >> 1;
    u64 q = divide((u64)(half >> 64), (u64)half, (u64)((d << shift) >> 64), &r);
    q = (u64)(((u128)q << shift) >> 63);
    if (q) q--;
    u128 left = n - (u128)q * d;
    if (left >= d) q++, left -= d;
    *rem = left;
    return q;
}
u128 __udivti3(u128 n, u128 d)
{
    u128 r;
    return __udivmodti4(n, d, &r);
}
u128 __umodti3(u128 n, u128 d)
{
    u128 r;
    __udivmodti4(n, d, &r);
    return r;
}
s128 __divti3(s128 n, s128 d)
{
    u128 r, q = __udivmodti4(n < 0 ? 0 - (u128)n : (u128)n, d < 0 ? 0 - (u128)d : (u128)d, &r);
    return (n < 0) != (d < 0) ? (s128)(0 - q) : (s128)q;
}
s128 __modti3(s128 n, s128 d)
{
    u128 r;
    __udivmodti4(n < 0 ? 0 - (u128)n : (u128)n, d < 0 ? 0 - (u128)d : (u128)d, &r);
    return n < 0 ? (s128)(0 - r) : (s128)r;
}
