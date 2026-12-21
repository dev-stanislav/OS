/* Bulk memory functions.  SSE2 is part of the baseline of both architectures. */
#include <emmintrin.h>
#include <string.h>
#include "libc.h"

typedef uint64_t __attribute__((__may_alias__, __aligned__(1))) u64u;
typedef uint32_t __attribute__((__may_alias__, __aligned__(1))) u32u;
typedef uint16_t __attribute__((__may_alias__, __aligned__(1))) u16u;

#define LOAD(p) _mm_loadu_si128((const __m128i *)(p))
#define STORE(p, v) _mm_storeu_si128((__m128i *)(p), v)
#define STOREA(p, v) _mm_store_si128((__m128i *)(p), v)

/* Handles overlap: short blocks are loaded completely before anything is
 * stored, long ones are copied in the safe direction. */
void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (n <= 16) {
        if (n >= 8) {
            uint64_t a = *(const u64u *)s, b = *(const u64u *)(s + n - 8);
            *(u64u *)d = a, *(u64u *)(d + n - 8) = b;
        } else if (n >= 4) {
            uint32_t a = *(const u32u *)s, b = *(const u32u *)(s + n - 4);
            *(u32u *)d = a, *(u32u *)(d + n - 4) = b;
        } else if (n >= 2) {
            uint16_t a = *(const u16u *)s, b = *(const u16u *)(s + n - 2);
            *(u16u *)d = a, *(u16u *)(d + n - 2) = b;
        } else if (n) {
            *d = *s;
        }
        return dst;
    }
    if (n <= 32) {
        __m128i a = LOAD(s), b = LOAD(s + n - 16);
        STORE(d, a);
        STORE(d + n - 16, b);
        return dst;
    }
    if (n <= 64) {
        __m128i a = LOAD(s), b = LOAD(s + 16), c = LOAD(s + n - 32), e = LOAD(s + n - 16);
        STORE(d, a);
        STORE(d + 16, b);
        STORE(d + n - 32, c);
        STORE(d + n - 16, e);
        return dst;
    }
    if ((uintptr_t)d - (uintptr_t)s >= n) {     /* forwards */
        __m128i head = LOAD(s), tail = LOAD(s + n - 16);
        unsigned char *end = d + n - 16;
        size_t skip = 16 - ((uintptr_t)d & 15);
        unsigned char *p = d + skip;
        s += skip;
        for (; p + 64 <= end; p += 64, s += 64) {
            __m128i a = LOAD(s), b = LOAD(s + 16), c = LOAD(s + 32), e = LOAD(s + 48);
            if (p == d + skip) STORE(d, head);
            STOREA(p, a);
            STOREA(p + 16, b);
            STOREA(p + 32, c);
            STOREA(p + 48, e);
        }
        if (p == d + skip) {
            __m128i a = LOAD(s);
            STORE(d, head);
            STOREA(p, a);
            p += 16, s += 16;
        }
        for (; p < end; p += 16, s += 16) STOREA(p, LOAD(s));
        STORE(end, tail);
        return dst;
    }
    if (d == s) return dst;
    /* Backwards. */
    __m128i head = LOAD(s), tail = LOAD(s + n - 16);
    size_t left = n - ((uintptr_t)(d + n) & 15);
    int first = 1;
    while (left >= 64) {
        __m128i a = LOAD(s + left - 16), b = LOAD(s + left - 32), c = LOAD(s + left - 48),
                e = LOAD(s + left - 64);
        if (first) STORE(d + n - 16, tail), first = 0;
        STOREA(d + left - 16, a);
        STOREA(d + left - 32, b);
        STOREA(d + left - 48, c);
        STOREA(d + left - 64, e);
        left -= 64;
    }
    while (left >= 16) {
        __m128i a = LOAD(s + left - 16);
        if (first) STORE(d + n - 16, tail), first = 0;
        STOREA(d + left - 16, a);
        left -= 16;
    }
    STORE(d, head);
    return dst;
}
void *memcpy(void *restrict, const void *restrict, size_t) alias_of(memmove);
void *mempcpy(void *restrict dst, const void *restrict src, size_t n)
{
    return (char *)memmove(dst, src, n) + n;
}

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = dst;
    if (n < 16) {
        uint64_t v = 0x0101010101010101u * (unsigned char)c;
        if (n >= 8) *(u64u *)d = v, *(u64u *)(d + n - 8) = v;
        else if (n >= 4) *(u32u *)d = (uint32_t)v, *(u32u *)(d + n - 4) = (uint32_t)v;
        else if (n >= 2) *(u16u *)d = (uint16_t)v, *(u16u *)(d + n - 2) = (uint16_t)v;
        else if (n) *d = (unsigned char)c;
        return dst;
    }
    __m128i v = _mm_set1_epi8((char)c);
    unsigned char *end = d + n - 16;
    STORE(d, v);
    d += 16 - ((uintptr_t)d & 15);
    for (; d + 48 <= end; d += 64) {
        STOREA(d, v);
        STOREA(d + 16, v);
        STOREA(d + 32, v);
        STOREA(d + 48, v);
    }
    for (; d < end; d += 16) STOREA(d, v);
    STORE(end, v);
    return dst;
}
void bzero(void *p, size_t n) { memset(p, 0, n); }
void explicit_bzero(void *p, size_t n)
{
    memset(p, 0, n);
    __asm__ volatile("" : : "r"(p) : "memory");         /* not a dead store */
}

int memcmp(const void *x, const void *y, size_t n)
{
    const unsigned char *a = x, *b = y;
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        unsigned eq = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(LOAD(a + i), LOAD(b + i)));
        if (eq != 0xffff) {
            i += (unsigned)__builtin_ctz(~eq);
            return a[i] - b[i];
        }
    }
    for (; i < n; i++)
        if (a[i] != b[i]) return a[i] - b[i];
    return 0;
}
int bcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
int timingsafe_bcmp(const void *a, const void *b, size_t n)
{
    const volatile unsigned char *x = a, *y = b;
    unsigned diff = 0;
    while (n--) diff |= (unsigned)(*x++ ^ *y++);
    return diff != 0;
}
int timingsafe_memcmp(const void *a, const void *b, size_t n)
{
    const volatile unsigned char *x = a, *y = b;
    int result = 0, done = 0;
    while (n--) {
        int p = *x++, q = *y++;
        int less = (p - q) >> 8, more = (q - p) >> 8;   /* 0 or -1 */
        result |= (less - more) & ~done;
        done |= less | more;
    }
    return result;
}

/* Aligned loads never cross into an unmapped page, but they do read bytes
 * around the object, which AddressSanitizer would report in host tests. */
#define READS_AROUND __attribute__((__no_sanitize__("address")))

READS_AROUND void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = s;
    if (!n) return 0;
    __m128i want = _mm_set1_epi8((char)c);
    size_t off = (uintptr_t)p & 15;
    p -= off;
    unsigned hit = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(*(const __m128i *)p, want)) >> off << off;
    /* `n` counts from the aligned start; saturate for n = SIZE_MAX. */
    n = n > SIZE_MAX - off ? SIZE_MAX : n + off;
    for (;;) {
        if (hit) {
            unsigned i = (unsigned)__builtin_ctz(hit);
            return i < n ? (void *)(p + i) : 0;
        }
        if (n <= 16) return 0;
        n -= 16;
        p += 16;
        hit = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(*(const __m128i *)p, want));
    }
}
void *rawmemchr(const void *s, int c) { return memchr(s, c, SIZE_MAX); }
void *memrchr(const void *s, int c, size_t n)
{
    const unsigned char *p = s;
    while (n--)
        if (p[n] == (unsigned char)c) return (void *)(p + n);
    return 0;
}
void *memccpy(void *restrict dst, const void *restrict src, int c, size_t n)
{
    const void *hit = memchr(src, c, n);
    if (!hit) return memmove(dst, src, n), (void *)0;
    return mempcpy(dst, src, (size_t)((const char *)hit - (const char *)src) + 1);
}

READS_AROUND size_t strlen(const char *s)
{
    const __m128i zero = _mm_setzero_si128();
    size_t off = (uintptr_t)s & 15;
    const char *p = s - off;
    unsigned hit = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(*(const __m128i *)p, zero)) >> off << off;
    while (!hit) {
        p += 16;
        hit = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(*(const __m128i *)p, zero));
    }
    return (size_t)(p + __builtin_ctz(hit) - s);
}
size_t strnlen(const char *s, size_t n)
{
    const char *end = memchr(s, 0, n);
    return end ? (size_t)(end - s) : n;
}
READS_AROUND char *strchrnul(const char *s, int c)
{
    const __m128i zero = _mm_setzero_si128(), want = _mm_set1_epi8((char)c);
    size_t off = (uintptr_t)s & 15;
    const char *p = s - off;
#define HITS(v) (unsigned)_mm_movemask_epi8(_mm_or_si128(_mm_cmpeq_epi8(v, zero), _mm_cmpeq_epi8(v, want)))
    __m128i v = *(const __m128i *)p;
    unsigned hit = HITS(v) >> off << off;
    while (!hit) {
        p += 16;
        v = *(const __m128i *)p;
        hit = HITS(v);
    }
    return (char *)p + __builtin_ctz(hit);
}

/* Two-way string matching (Crochemore & Perrin): linear time, no memory. */
static size_t max_suffix(const unsigned char *x, size_t m, size_t *period, int reverse)
{
    size_t ms = SIZE_MAX, j = 0, k = 1, p = 1;
    while (j + k < m) {
        unsigned char a = x[j + k], b = x[ms + k];
        if (reverse ? b < a : a < b) {
            j += k, k = 1, p = j - ms;
        } else if (a == b) {
            if (k != p) k++;
            else j += p, k = 1;
        } else {
            ms = j++, k = p = 1;
        }
    }
    *period = p;
    return ms;
}
void *memmem(const void *hay, size_t n, const void *needle, size_t m)
{
    const unsigned char *y = hay, *x = needle;
    if (!m) return (void *)hay;
    if (m > n) return 0;
    if (m == 1) return memchr(hay, x[0], n);
    size_t p, q;
    size_t i = max_suffix(x, m, &p, 0), j = max_suffix(x, m, &q, 1);
    size_t ell = i + 1 > j + 1 ? i : j, per = i + 1 > j + 1 ? p : q;
    int periodic = !memcmp(x, x + per, ell + 1);
    size_t memory = 0, pos = 0;
    if (!periodic) per = (ell + 1 > m - ell - 1 ? ell + 1 : m - ell - 1) + 1;
    while (pos + m <= n) {
        size_t k = ell + 1 > memory ? ell + 1 : memory;
        if (!memory) {                  /* fast skip to the first candidate */
            const unsigned char *hit = memchr(y + pos + k, x[k], n - pos - m + 1);
            if (!hit) return 0;
            pos = (size_t)(hit - y) - k;
        }
        while (k < m && x[k] == y[pos + k]) k++;
        if (k < m) {
            pos += k - ell;
            memory = 0;
            continue;
        }
        k = ell + 1;
        while (k > memory && x[k - 1] == y[pos + k - 1]) k--;
        if (k <= memory) return (void *)(y + pos);
        pos += per;
        memory = periodic ? m - per : 0;
    }
    return 0;
}
