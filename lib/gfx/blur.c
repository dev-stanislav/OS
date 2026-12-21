/* Box blurs with running sums: three passes per axis approximate a Gaussian
 * and cost the same for every radius.  A sum never exceeds 255 * box, and the
 * division is a 32-bit multiplication by 2^24 / box (255 * 2^24 < 2^32). */
#include "internal.h"

void gfx_blur_boxes(float sigma, int boxes[3])
{
    boxes[0] = boxes[1] = boxes[2] = 1;
    if (!(sigma > 0.3f)) return;
    if (sigma > 2000.0f) sigma = 2000.0f;
    float ideal = sqrtf(4.0f * sigma * sigma + 1.0f);
    int lo = (int)ideal;
    if (!(lo & 1)) lo--;
    /* m passes of width lo and 3 - m of lo + 2 give the wanted variance. */
    float mf = (12.0f * sigma * sigma - 3.0f * (float)(lo * lo) - 12.0f * (float)lo - 9.0f)
               / (-4.0f * (float)lo - 4.0f);
    int m = gfx_iround(mf);
    for (int i = 0; i < 3; i++) boxes[i] = i < m ? lo : lo + 2;
}

static inline uint32_t recip_of(int box) { return (uint32_t)(((1u << 24) + (unsigned)box / 2) / (unsigned)box); }

#ifdef GFX_SSE2
static inline __m128i widen(uint32_t px)
{
    const __m128i zero = _mm_setzero_si128();
    return _mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)px), zero), zero);
}
static inline uint32_t narrow(__m128i sum, __m128i recip)
{
    __m128i v = _mm_srli_epi32(_mm_add_epi32(gfx_mullo_epi32(sum, recip), _mm_set1_epi32(1 << 23)), 24);
    v = _mm_packs_epi32(v, v);
    return (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(v, v));
}
#else
static inline uint32_t narrow_c(const uint32_t sum[4], uint32_t recip)
{
    return ((sum[0] * recip + (1u << 23)) >> 24) | ((sum[1] * recip + (1u << 23)) >> 24) << 8
         | ((sum[2] * recip + (1u << 23)) >> 24) << 16 | ((sum[3] * recip + (1u << 23)) >> 24) << 24;
}
#endif

/* One box pass over a row; src and dst must not overlap.  Edges repeat. */
static void box_row(const uint32_t *src, uint32_t *dst, int n, int r, uint32_t recip)
{
#ifdef GFX_SSE2
    const __m128i rv = _mm_set1_epi32((int)recip);
    __m128i sum = gfx_mullo_epi32(widen(src[0]), _mm_set1_epi32(r + 1));
    for (int i = 1; i <= r; i++) sum = _mm_add_epi32(sum, widen(src[GFX_MIN(i, n - 1)]));
    int x = 0;
    /* left edge, middle without clamping, right edge */
    for (; x < n && x - r < 0; x++) {
        dst[x] = narrow(sum, rv);
        sum = _mm_add_epi32(sum, _mm_sub_epi32(widen(src[GFX_MIN(x + r + 1, n - 1)]), widen(src[0])));
    }
    for (; x + r + 1 < n; x++) {
        dst[x] = narrow(sum, rv);
        sum = _mm_add_epi32(sum, _mm_sub_epi32(widen(src[x + r + 1]), widen(src[x - r])));
    }
    for (; x < n; x++) {
        dst[x] = narrow(sum, rv);
        sum = _mm_add_epi32(sum, _mm_sub_epi32(widen(src[n - 1]), widen(src[GFX_MAX(x - r, 0)])));
    }
#else
    uint32_t sum[4];
    for (int k = 0; k < 4; k++) sum[k] = (src[0] >> (8 * k) & 255) * (uint32_t)(r + 1);
    for (int i = 1; i <= r; i++) {
        uint32_t p = src[GFX_MIN(i, n - 1)];
        for (int k = 0; k < 4; k++) sum[k] += p >> (8 * k) & 255;
    }
    for (int x = 0; x < n; x++) {
        dst[x] = narrow_c(sum, recip);
        uint32_t in = src[GFX_MIN(x + r + 1, n - 1)], out = src[GFX_MAX(x - r, 0)];
        for (int k = 0; k < 4; k++) sum[k] += (in >> (8 * k) & 255) - (out >> (8 * k) & 255);
    }
#endif
}

/* One vertical box pass over a block: column sums advance row by row, which
 * keeps memory access sequential. */
static void box_columns(const uint32_t *src, int sstride, uint32_t *dst, int dstride, int w,
                        int h, int r, uint32_t recip, uint32_t *sums)
{
#define ROW(y) (src + (size_t)GFX_CLAMP(y, 0, h - 1) * (size_t)sstride)
    for (int x = 0; x < w; x++)
        for (int k = 0; k < 4; k++) sums[x * 4 + k] = (src[x] >> (8 * k) & 255) * (uint32_t)(r + 1);
    for (int i = 1; i <= r; i++) {
        const uint32_t *row = ROW(i);
        for (int x = 0; x < w; x++)
            for (int k = 0; k < 4; k++) sums[x * 4 + k] += row[x] >> (8 * k) & 255;
    }
    for (int y = 0; y < h; y++) {
        const uint32_t *in = ROW(y + r + 1), *out = ROW(y - r);
        uint32_t *d = dst + (size_t)y * (size_t)dstride;
#ifdef GFX_SSE2
        const __m128i rv = _mm_set1_epi32((int)recip);
        for (int x = 0; x < w; x++) {
            __m128i sum = _mm_loadu_si128((__m128i *)(sums + x * 4));
            d[x] = narrow(sum, rv);
            sum = _mm_add_epi32(sum, _mm_sub_epi32(widen(in[x]), widen(out[x])));
            _mm_storeu_si128((__m128i *)(sums + x * 4), sum);
        }
#else
        for (int x = 0; x < w; x++) {
            d[x] = narrow_c(sums + x * 4, recip);
            for (int k = 0; k < 4; k++)
                sums[x * 4 + k] += (in[x] >> (8 * k) & 255) - (out[x] >> (8 * k) & 255);
        }
#endif
    }
#undef ROW
}

void gfx_blur(gfx_surface *s, gfx_rect rect, int radius)
{
    int boxes[3];
    if (!s || !s->pixels || radius <= 0) return;
    rect = gfx_rect_intersect(rect, gfx_rect_make(0, 0, s->width, s->height));
    if (gfx_rect_empty(rect)) return;
    gfx_blur_boxes((float)radius * 0.5f, boxes);
    if (boxes[2] <= 1) return;

    int w = rect.w, h = rect.h;
    uint32_t *base = s->pixels + (size_t)rect.y * (size_t)s->stride + rect.x;
    uint32_t *tmp = malloc((size_t)w * (size_t)h * 4);
    uint32_t *sums = malloc((size_t)w * 16), *line = malloc((size_t)w * 4);
    if (tmp && sums && line) {
        if (s->opaque)
            for (int y = 0; y < h; y++) {
                uint32_t *p = base + (size_t)y * (size_t)s->stride;
                gfx_row_copy_opaque(p, p, w);
            }
        for (int y = 0; y < h; y++) {
            uint32_t *p = base + (size_t)y * (size_t)s->stride, *t = tmp + (size_t)y * (size_t)w;
            box_row(p, t, w, boxes[0] / 2, recip_of(boxes[0]));
            box_row(t, line, w, boxes[1] / 2, recip_of(boxes[1]));
            box_row(line, t, w, boxes[2] / 2, recip_of(boxes[2]));
        }
        box_columns(tmp, w, base, s->stride, w, h, boxes[0] / 2, recip_of(boxes[0]), sums);
        box_columns(base, s->stride, tmp, w, w, h, boxes[1] / 2, recip_of(boxes[1]), sums);
        box_columns(tmp, w, base, s->stride, w, h, boxes[2] / 2, recip_of(boxes[2]), sums);
    }
    free(tmp);
    free(sums);
    free(line);
}

/* The same for one channel; used for shadow masks, which are small and cached. */
static void box_alpha(const uint8_t *src, int sstep, uint8_t *dst, int dstep, int n, int box)
{
    int r = box / 2;
    uint32_t recip = recip_of(box), sum = (uint32_t)src[0] * (uint32_t)(r + 1);
    for (int i = 1; i <= r; i++) sum += src[(size_t)GFX_MIN(i, n - 1) * (size_t)sstep];
    for (int x = 0; x < n; x++) {
        dst[(size_t)x * (size_t)dstep] = (uint8_t)((sum * recip + (1u << 23)) >> 24);
        sum += src[(size_t)GFX_MIN(x + r + 1, n - 1) * (size_t)sstep];
        sum -= src[(size_t)GFX_MAX(x - r, 0) * (size_t)sstep];
    }
}

void gfx_blur_alpha(uint8_t *data, int w, int h, float sigma)
{
    int boxes[3], longest = GFX_MAX(w, h);
    gfx_blur_boxes(sigma, boxes);
    if (boxes[2] <= 1 || w <= 0 || h <= 0) return;
    uint8_t *a = malloc((size_t)longest * 2);
    if (!a) return;
    uint8_t *b = a + longest;
    for (int y = 0; y < h; y++) {
        uint8_t *row = data + (size_t)y * (size_t)w;
        box_alpha(row, 1, a, 1, w, boxes[0]);
        box_alpha(a, 1, b, 1, w, boxes[1]);
        box_alpha(b, 1, row, 1, w, boxes[2]);
    }
    for (int x = 0; x < w; x++) {
        box_alpha(data + x, w, a, 1, h, boxes[0]);
        box_alpha(a, 1, b, 1, h, boxes[1]);
        box_alpha(b, 1, data + x, w, h, boxes[2]);
    }
    free(a);
}
