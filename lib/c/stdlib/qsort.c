/* qsort(): introsort.  Quicksort with a median of three (of nine for large
 * arrays), insertion sort for short runs and heapsort when the recursion gets
 * suspiciously deep, so the worst case is O(n log n) without extra memory. */
#include <stdlib.h>
#include <string.h>
#include "libc.h"

typedef int (*compare_fn)(const void *, const void *, void *);
struct job {
    size_t size;
    compare_fn cmp;
    void *ctx;
    enum { WORD4, WORD8, BYTES } kind;
};

static inline void swap(const struct job *j, char *a, char *b)
{
    if (j->kind == WORD8) {
        uint64_t x, y;
        __builtin_memcpy_inline(&x, a, 8), __builtin_memcpy_inline(&y, b, 8);
        __builtin_memcpy_inline(a, &y, 8), __builtin_memcpy_inline(b, &x, 8);
    } else if (j->kind == WORD4) {
        uint32_t x, y;
        __builtin_memcpy_inline(&x, a, 4), __builtin_memcpy_inline(&y, b, 4);
        __builtin_memcpy_inline(a, &y, 4), __builtin_memcpy_inline(b, &x, 4);
    } else {
        char tmp[128];
        for (size_t left = j->size, n; left; left -= n, a += n, b += n) {
            n = left < sizeof(tmp) ? left : sizeof(tmp);
            memcpy(tmp, a, n);
            memmove(a, b, n);
            memcpy(b, tmp, n);
        }
    }
}
#define LESS(a, b) (j->cmp(a, b, j->ctx) < 0)

static void insertion(const struct job *j, char *base, size_t n)
{
    size_t w = j->size;
    char *end = base + n * w;
    for (char *p = base + w; p < end; p += w)
        for (char *q = p; q > base && LESS(q, q - w); q -= w) swap(j, q, q - w);
}

static void heapify(const struct job *j, char *base, size_t root, size_t n)
{
    size_t w = j->size;
    for (size_t child; (child = 2 * root + 1) < n; root = child) {
        if (child + 1 < n && LESS(base + child * w, base + (child + 1) * w)) child++;
        if (!LESS(base + root * w, base + child * w)) return;
        swap(j, base + root * w, base + child * w);
    }
}
static void heapsort(const struct job *j, char *base, size_t n)
{
    for (size_t i = n / 2; i-- > 0;) heapify(j, base, i, n);
    while (n-- > 1) {
        swap(j, base, base + n * j->size);
        heapify(j, base, 0, n);
    }
}

static char *median(const struct job *j, char *a, char *b, char *c)
{
    if (LESS(a, b)) return LESS(b, c) ? b : LESS(a, c) ? c : a;
    return LESS(a, c) ? a : LESS(b, c) ? c : b;
}

static void sort(const struct job *j, char *base, size_t n, unsigned depth)
{
    size_t w = j->size;
    while (n > 12) {
        if (!depth--) {
            heapsort(j, base, n);
            return;
        }
        char *last = base + (n - 1) * w, *mid = base + n / 2 * w, *lo = base, *hi = last;
        if (n > 128) {
            size_t d = n / 8 * w;
            lo = median(j, lo, lo + d, lo + 2 * d);
            mid = median(j, mid - d, mid, mid + d);
            hi = median(j, hi - 2 * d, hi - d, hi);
        }
        swap(j, base, median(j, lo, mid, hi));
        /* Hoare partition around *base.  A comparison function that is not a
         * consistent order must not lead outside the array, hence the bounds. */
        char *p = base, *q = last + w;
        for (;;) {
            do p += w;
            while (p < last && LESS(p, base));
            do q -= w;
            while (q > base && LESS(base, q));
            if (p >= q) break;
            swap(j, p, q);
        }
        swap(j, base, q);
        size_t left = (size_t)(q - base) / w, right = n - left - 1;
        if (left < right) {             /* recurse into the smaller part only */
            sort(j, base, left, depth);
            base = q + w;
            n = right;
        } else {
            sort(j, q + w, right, depth);
            n = left;
        }
    }
    insertion(j, base, n);
}

void qsort_r(void *base, size_t n, size_t size, compare_fn cmp, void *ctx)
{
    if (n < 2 || !size) return;
    struct job j = { size, cmp, ctx, size == 4 ? WORD4 : size == 8 ? WORD8 : BYTES };
    unsigned depth = 0;
    for (size_t i = n; i; i >>= 1) depth += 2;
    sort(&j, base, n, depth);
}
static int plain(const void *a, const void *b, void *ctx)
{
    return (*(int (**)(const void *, const void *))ctx)(a, b);
}
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
    qsort_r(base, n, size, plain, &cmp);
}

void *bsearch(const void *key, const void *base, size_t n, size_t size,
              int (*cmp)(const void *, const void *))
{
    const char *p = base;
    while (n) {
        const char *mid = p + n / 2 * size;
        int c = cmp(key, mid);
        if (!c) return (void *)mid;
        if (c > 0) p = mid + size, n -= n / 2 + 1;
        else n /= 2;
    }
    return 0;
}
