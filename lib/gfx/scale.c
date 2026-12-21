/* Separable resampling: exact area average when shrinking, bilinear when
 * enlarging.  Weights are 14-bit fixed point and sum to exactly 1 per pixel,
 * so flat areas stay flat. */
#include "internal.h"

#define WBITS 14

struct axis {
    int n, taps;
    int *first;                 /* first source index per output pixel */
    int16_t *w;                 /* n * taps weights */
};

static void axis_free(struct axis *a)
{
    free(a->first);
    free(a->w);
}

/* Output pixels out0..out0+n of a destination span `dn` wide that shows the
 * source span src0..src0+sn; indices are clamped to that span. */
static bool axis_build(struct axis *a, int src0, int sn, int dn, int out0, int n)
{
    double scale = (double)sn / (double)dn;
    bool shrink = scale > 1.0;
    a->n = n;
    a->taps = shrink ? (int)scale + 2 : 2;
    a->first = malloc((size_t)n * sizeof(int));
    a->w = malloc((size_t)n * (size_t)a->taps * sizeof(int16_t));
    if (!a->first || !a->w) return false;
    for (int j = 0; j < n; j++) {
        int16_t *w = a->w + (size_t)j * (size_t)a->taps;
        int first, total = 0, best = 0;
        memset(w, 0, (size_t)a->taps * sizeof(int16_t));
        if (shrink) {
            double lo = (out0 + j) * scale, hi = lo + scale;
            first = (int)lo;
            for (int k = 0; k < a->taps; k++) {
                double from = GFX_MAX(lo, (double)(first + k));
                double to = GFX_MIN(hi, (double)(first + k + 1));
                if (to > from) w[k] = (int16_t)((to - from) / scale * (1 << WBITS) + 0.5);
            }
        } else {
            double centre = (out0 + j + 0.5) * scale - 0.5;
            first = (int)centre - (centre < 0);
            int f = (int)((centre - first) * (1 << WBITS) + 0.5);
            w[0] = (int16_t)((1 << WBITS) - f);
            w[1] = (int16_t)f;
        }
        for (int k = 0; k < a->taps; k++) {
            total += w[k];
            if (w[k] > w[best]) best = k;
        }
        w[best] = (int16_t)(w[best] + (1 << WBITS) - total);
        /* Fold taps that fall outside the source span onto its edge. */
        while (first < 0) {
            w[1] = (int16_t)(w[1] + w[0]);
            memmove(w, w + 1, (size_t)(a->taps - 1) * sizeof(int16_t));
            w[a->taps - 1] = 0;
            first++;
            if (a->taps == 1) break;
        }
        for (int k = a->taps - 1; k > 0 && first + k > sn - 1; k--) {
            w[k - 1] = (int16_t)(w[k - 1] + w[k]);
            w[k] = 0;
        }
        if (first > sn - 1) first = sn - 1;
        a->first[j] = src0 + first;
    }
    return true;
}

/* acc[4 * x + channel] += w * pixel */
static void accumulate(int32_t *acc, const uint32_t *row, int n, int w)
{
    int x = 0;
#ifdef GFX_SSE2
    const __m128i zero = _mm_setzero_si128(), wv = _mm_set1_epi32(w & 0xffff);
    for (; x < n; x++) {
        __m128i p = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)row[x]), zero);
        __m128i a = _mm_loadu_si128((__m128i *)(acc + x * 4));
        a = _mm_add_epi32(a, _mm_madd_epi16(_mm_unpacklo_epi16(p, zero), wv));
        _mm_storeu_si128((__m128i *)(acc + x * 4), a);
    }
#endif
    for (; x < n; x++)
        for (int k = 0; k < 4; k++) acc[x * 4 + k] += (int32_t)(row[x] >> (8 * k) & 255) * w;
}

static inline uint32_t resolve(const int32_t *acc)
{
#ifdef GFX_SSE2
    __m128i v = _mm_loadu_si128((const __m128i *)acc);
    v = _mm_srai_epi32(_mm_add_epi32(v, _mm_set1_epi32(1 << (WBITS - 1))), WBITS);
    v = _mm_packs_epi32(v, v);
    return (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(v, v));
#else
    uint32_t out = 0;
    for (int k = 0; k < 4; k++) {
        int v = (acc[k] + (1 << (WBITS - 1))) >> WBITS;
        out |= (uint32_t)GFX_CLAMP(v, 0, 255) << (8 * k);
    }
    return out;
#endif
}

static void scale_row(const uint32_t *src, uint32_t *dst, const struct axis *a)
{
    int taps = a->taps;
    for (int j = 0; j < a->n; j++) {
        const int16_t *w = a->w + (size_t)j * (size_t)taps;
        const uint32_t *p = src + a->first[j];
#ifdef GFX_SSE2
        const __m128i zero = _mm_setzero_si128();
        __m128i acc = _mm_set1_epi32(1 << (WBITS - 1));
        for (int k = 0; k < taps; k++) {
            if (!w[k]) continue;                /* may lie outside the source row */
            __m128i px = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)p[k]), zero);
            acc = _mm_add_epi32(acc, _mm_madd_epi16(_mm_unpacklo_epi16(px, zero), _mm_set1_epi32(w[k])));
        }
        acc = _mm_srai_epi32(acc, WBITS);
        acc = _mm_packs_epi32(acc, acc);
        dst[j] = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(acc, acc));
#else
        int32_t acc[4] = {0, 0, 0, 0};
        for (int k = 0; k < taps; k++)
            if (w[k])
                for (int c = 0; c < 4; c++) acc[c] += (int32_t)(p[k] >> (8 * c) & 255) * w[k];
        dst[j] = resolve(acc);
#endif
    }
}

void gfx_scale(gfx_surface *dst, gfx_rect to, const gfx_surface *src, gfx_rect from)
{
    if (!dst || !src || !dst->pixels || !src->pixels) return;
    from = gfx_rect_intersect(from, gfx_rect_make(0, 0, src->width, src->height));
    gfx_rect out = gfx_rect_intersect(to, gfx_rect_make(0, 0, dst->width, dst->height));
    if (gfx_rect_empty(from) || gfx_rect_empty(out) || to.w > 65536 || to.h > 65536) return;
    if (to.w == from.w && to.h == from.h) {
        gfx_copy(dst, out.x, out.y, src,
                 gfx_rect_make(from.x + out.x - to.x, from.y + out.y - to.y, out.w, out.h));
        return;
    }
    struct axis ax = {0, 0, NULL, NULL}, ay = {0, 0, NULL, NULL};
    uint32_t *rows = NULL;
    int32_t *acc = NULL;
    int *row_id = NULL;
    if (!axis_build(&ax, from.x, from.w, to.w, out.x - to.x, out.w)
        || !axis_build(&ay, from.y, from.h, to.h, out.y - to.y, out.h))
        goto done;
    /* Horizontally scaled source rows are kept in a small ring: neighbouring
     * output rows share them when enlarging. */
    int slots = ay.taps + 1;
    rows = malloc((size_t)slots * (size_t)out.w * 4);
    acc = malloc((size_t)out.w * 16);
    row_id = malloc((size_t)slots * sizeof(int));
    if (!rows || !acc || !row_id) goto done;
    for (int i = 0; i < slots; i++) row_id[i] = -1;
    bool force = src->opaque && !dst->opaque;
    for (int j = 0; j < out.h; j++) {
        const int16_t *w = ay.w + (size_t)j * (size_t)ay.taps;
        uint32_t *d = dst->pixels + (size_t)(out.y + j) * (size_t)dst->stride + out.x;
        memset(acc, 0, (size_t)out.w * 16);
        for (int k = 0; k < ay.taps; k++) {
            if (!w[k]) continue;
            int sy = ay.first[j] + k, slot = sy % slots;
            uint32_t *row = rows + (size_t)slot * (size_t)out.w;
            if (row_id[slot] != sy) {
                scale_row(src->pixels + (size_t)sy * (size_t)src->stride, row, &ax);
                row_id[slot] = sy;
            }
            accumulate(acc, row, out.w, w[k]);
        }
        for (int x = 0; x < out.w; x++) d[x] = resolve(acc + x * 4);
        if (force) gfx_row_copy_opaque(d, d, out.w);
    }
done:
    axis_free(&ax);
    axis_free(&ay);
    free(rows);
    free(acc);
    free(row_id);
}
