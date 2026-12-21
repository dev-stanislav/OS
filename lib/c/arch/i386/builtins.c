/* Compiler support for i686: clang calls these for 64-bit integers.
 *
 * Every program contains them, so they are written to be small and exact.  The
 * division is the one of the kernel (kernel/arch/i386/div64.c). */
#include <stddef.h>
#include <stdint.h>

typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;

u64 __udivmoddi4(u64 n, u64 d, u64 *rem);
u64 __udivdi3(u64 n, u64 d);
u64 __umoddi3(u64 n, u64 d);
s64 __divdi3(s64 n, s64 d);
s64 __moddi3(s64 n, s64 d);
s64 __divmoddi4(s64 n, s64 d, s64 *rem);
u64 __ashldi3(u64 v, int n);
u64 __lshrdi3(u64 v, int n);
s64 __ashrdi3(s64 v, int n);
s64 __muldi3(s64 a, s64 b);
int __popcountsi2(u32 v);
int __popcountdi2(u64 v);
int __clzdi2(u64 v);
int __ctzdi2(u64 v);
int __ffsdi2(u64 v);
u64 __bswapdi2(u64 v);
u64 __fixunsdfdi(double x);
u64 __fixunssfdi(float x);
u64 __fixunsxfdi(long double x);
s64 __fixdfdi(double x);
s64 __fixsfdi(float x);
s64 __fixxfdi(long double x);
double __floatdidf(s64 v);
float __floatdisf(s64 v);
long double __floatdixf(s64 v);
double __floatundidf(u64 v);
float __floatundisf(u64 v);
long double __floatundixf(u64 v);
double __powidf2(double x, int n);
float __powisf2(float x, int n);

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

/* Shifts by 0..63, on halves so that they do not call themselves. */
union halves {
    u64 v;
    struct { u32 lo, hi; };
};
u64 __ashldi3(u64 v, int n)
{
    union halves a = { v }, r;
    if (n & 32) r.lo = 0, r.hi = a.lo << (n & 31);
    else if (n) r.lo = a.lo << n, r.hi = a.hi << n | a.lo >> (32 - n);
    else r = a;
    return r.v;
}
u64 __lshrdi3(u64 v, int n)
{
    union halves a = { v }, r;
    if (n & 32) r.hi = 0, r.lo = a.hi >> (n & 31);
    else if (n) r.hi = a.hi >> n, r.lo = a.lo >> n | a.hi << (32 - n);
    else r = a;
    return r.v;
}
s64 __ashrdi3(s64 v, int n)
{
    union halves a = { (u64)v }, r;
    if (n & 32) r.hi = (u32)((int)a.hi >> 31), r.lo = (u32)((int)a.hi >> (n & 31));
    else if (n) r.hi = (u32)((int)a.hi >> n), r.lo = a.lo >> n | a.hi << (32 - n);
    else r = a;
    return (s64)r.v;
}
s64 __muldi3(s64 a, s64 b)
{
    union halves x = { (u64)a }, y = { (u64)b }, r;
    r.v = (u64)x.lo * y.lo;
    r.hi += x.lo * y.hi + x.hi * y.lo;
    return (s64)r.v;
}

int __popcountsi2(u32 v)
{
    v -= v >> 1 & 0x55555555;
    v = (v & 0x33333333) + (v >> 2 & 0x33333333);
    return (int)(((v + (v >> 4)) & 0x0f0f0f0f) * 0x01010101 >> 24);
}
int __popcountdi2(u64 v) { return __popcountsi2((u32)v) + __popcountsi2((u32)(v >> 32)); }
int __clzdi2(u64 v)
{
    u32 hi = (u32)(v >> 32);
    return hi ? __builtin_clz(hi) : 32 + __builtin_clz((u32)v);
}
int __ctzdi2(u64 v)
{
    return (u32)v ? __builtin_ctz((u32)v) : 32 + __builtin_ctz((u32)(v >> 32));
}
int __ffsdi2(u64 v) { return v ? __ctzdi2(v) + 1 : 0; }
u64 __bswapdi2(u64 v)
{
    return (u64)__builtin_bswap32((u32)v) << 32 | __builtin_bswap32((u32)(v >> 32));
}

/* Floating point -> integer truncates; out of range is undefined in C, here
 * it saturates like the instructions of other processors. */
u64 __fixunsxfdi(long double x)
{
    union { long double x; struct { u64 m; uint16_t se; } b; } u = { x };
    int e = (u.b.se & 0x7fff) - 16383;
    if (e < 0 || u.b.se & 0x8000) return 0;
    return e > 63 ? ~0ull : u.b.m >> (63 - e);
}
u64 __fixunsdfdi(double x) { return __fixunsxfdi(x); }
u64 __fixunssfdi(float x) { return __fixunsxfdi(x); }
s64 __fixxfdi(long double x)
{
    u64 m = __fixunsxfdi(x < 0 ? -x : x), limit = (u64)INT64_MAX + (x < 0);
    if (m > limit) m = limit;
    return (s64)(x < 0 ? 0 - m : m);
}
s64 __fixdfdi(double x) { return __fixxfdi(x); }
s64 __fixsfdi(float x) { return __fixxfdi(x); }

/* The x87 loads 64-bit integers exactly, so the result is rounded once. */
long double __floatdixf(s64 v)
{
    long double x;
    __asm__("fildll %1" : "=t"(x) : "m"(v));
    return x;
}
long double __floatundixf(u64 v)
{
    long double x = __floatdixf((s64)v);
    return (s64)v < 0 ? x + 0x1p64L : x;
}
double __floatdidf(s64 v) { return (double)__floatdixf(v); }
float __floatdisf(s64 v) { return (float)__floatdixf(v); }
double __floatundidf(u64 v) { return (double)__floatundixf(v); }
float __floatundisf(u64 v) { return (float)__floatundixf(v); }

double __powidf2(double x, int n)
{
    double r = 1;
    for (unsigned k = n < 0 ? 0u - (unsigned)n : (unsigned)n; k; k >>= 1, x *= x)
        if (k & 1) r *= x;
    return n < 0 ? 1 / r : r;
}
float __powisf2(float x, int n) { return (float)__powidf2(x, n); }

/* 64-bit atomics on objects that are only aligned to 4 bytes, as uint64_t
 * members of structures are on i686.  The names are reserved by the compiler,
 * hence the assembler labels. */
#define ATOMIC(ret, name, ...) ret name(__VA_ARGS__) __asm__("__atomic_" #name); \
    ret name(__VA_ARGS__)
static inline int cas(volatile void *p, u64 *expected, u64 desired)
{
    unsigned char ok;
    __asm__ volatile("lock cmpxchg8b %0; setz %2"
                     : "+m"(*(volatile u64 *)p), "+A"(*expected), "=q"(ok)
                     : "b"((u32)desired), "c"((u32)(desired >> 32)) : "memory", "cc");
    return ok;
}
#define UPDATE(p, value) do {                                                  \
        u64 old = *(volatile u64 *)(p);                                        \
        while (!cas(p, &old, value)) { }                                       \
        return old;                                                            \
    } while (0)
ATOMIC(u64, load_8, const volatile void *p, int order)
{
    u64 v = 0;
    (void)order;
    cas((volatile void *)(uintptr_t)p, &v, 0);
    return v;
}
ATOMIC(u64, exchange_8, volatile void *p, u64 v, int order) { (void)order; UPDATE(p, v); }
ATOMIC(void, store_8, volatile void *p, u64 v, int order) { exchange_8(p, v, order); }
ATOMIC(_Bool, compare_exchange_8, volatile void *p, void *expected, u64 desired, int ok, int fail)
{
    (void)ok, (void)fail;
    return (_Bool)cas(p, expected, desired);
}
ATOMIC(u64, fetch_add_8, volatile void *p, u64 v, int order) { (void)order; UPDATE(p, old + v); }
ATOMIC(u64, fetch_sub_8, volatile void *p, u64 v, int order) { (void)order; UPDATE(p, old - v); }
ATOMIC(u64, fetch_and_8, volatile void *p, u64 v, int order) { (void)order; UPDATE(p, old & v); }
ATOMIC(u64, fetch_or_8, volatile void *p, u64 v, int order) { (void)order; UPDATE(p, old | v); }
ATOMIC(u64, fetch_xor_8, volatile void *p, u64 v, int order) { (void)order; UPDATE(p, old ^ v); }
