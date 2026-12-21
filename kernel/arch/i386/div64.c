/* 64-bit division for i686: the compiler calls these instead of libgcc. */
#include <kernel/types.h>

u64 __udivmoddi4(u64 n, u64 d, u64 *rem);
u64 __udivdi3(u64 n, u64 d);
u64 __umoddi3(u64 n, u64 d);
s64 __divdi3(s64 n, s64 d);
s64 __moddi3(s64 n, s64 d);
s64 __divmoddi4(s64 n, s64 d, s64 *rem);

static inline u32 div_64_32(u32 hi, u32 lo, u32 d, u32 *rem)
{
    u32 q;
    __asm__("divl %4" : "=a"(q), "=d"(*rem) : "a"(lo), "d"(hi), "rm"(d) : "cc");
    return q;
}

u64 __udivmoddi4(u64 n, u64 d, u64 *rem)
{
    u32 n_hi = (u32)(n >> 32), n_lo = (u32)n, r;
    if ((d >> 32) == 0) {
        u32 d32 = (u32)d;                       /* 0 raises #DE as expected */
        u32 q_hi = 0;
        if (n_hi >= d32) q_hi = div_64_32(0, n_hi, d32, &n_hi);
        u32 q_lo = div_64_32(n_hi, n_lo, d32, &r);
        if (rem) *rem = r;
        return ((u64)q_hi << 32) | q_lo;
    }
    if (d > n) {
        if (rem) *rem = n;
        return 0;
    }
    /* Divisor >= 2^32: the quotient fits 32 bits.  Estimate from the top bits
     * and correct at most once (Hacker's Delight, divlu). */
    unsigned shift = (unsigned)__builtin_clz((u32)(d >> 32));
    u32 d1 = (u32)((d << shift) >> 32);
    u64 n1 = n >> 1;
    u32 q = div_64_32((u32)(n1 >> 32), (u32)n1, d1, &r);
    q = (u32)(((u64)q << shift) >> 31);
    if (q) q--;
    u64 remainder = n - (u64)q * d;
    if (remainder >= d) q++, remainder -= d;
    if (rem) *rem = remainder;
    return q;
}
u64 __udivdi3(u64 n, u64 d) { return __udivmoddi4(n, d, NULL); }
u64 __umoddi3(u64 n, u64 d)
{
    u64 rem;
    __udivmoddi4(n, d, &rem);
    return rem;
}
s64 __divmoddi4(s64 n, s64 d, s64 *rem)
{
    u64 r, q = __udivmoddi4(n < 0 ? 0 - (u64)n : (u64)n, d < 0 ? 0 - (u64)d : (u64)d, &r);
    if (rem) *rem = n < 0 ? (s64)(0 - r) : (s64)r;
    return (n < 0) != (d < 0) ? (s64)(0 - q) : (s64)q;
}
s64 __divdi3(s64 n, s64 d) { return __divmoddi4(n, d, NULL); }
s64 __moddi3(s64 n, s64 d)
{
    s64 rem;
    __divmoddi4(n, d, &rem);
    return rem;
}
