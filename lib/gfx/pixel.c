/* Rows of premultiplied pixels: fill, copy and "over" with constant alpha,
 * coverage bytes or both.  Every routine exists in portable C (two channels
 * per 32-bit multiply) and in SSE2; both give identical results, x / 255 is
 * rounded exactly. */
#include "internal.h"

static inline uint32_t scale_px(uint32_t p, unsigned a)
{
    uint32_t rb = (p & 0x00ff00ff) * a + 0x00800080;
    uint32_t ag = ((p >> 8) & 0x00ff00ff) * a + 0x00800080;
    rb = ((rb + ((rb >> 8) & 0x00ff00ff)) >> 8) & 0x00ff00ff;
    ag = (ag + ((ag >> 8) & 0x00ff00ff)) & 0xff00ff00;
    return rb | ag;
}
static inline uint32_t over_px(uint32_t d, uint32_t s)
{
    return s + scale_px(d, 255 - (s >> 24));
}
uint32_t gfx_px_scale(uint32_t premul, int alpha) { return scale_px(premul, (unsigned)alpha); }

#ifdef GFX_SSE2
#define div255_16 gfx_div255_epi16
#define spread_alpha gfx_spread_alpha
/* d * (255 - alpha(s)) / 255 + s for four pixels. */
static inline __m128i over4(__m128i d, __m128i s)
{
    const __m128i zero = _mm_setzero_si128(), full = _mm_set1_epi16(255);
    __m128i ialo = _mm_sub_epi16(full, spread_alpha(_mm_unpacklo_epi8(s, zero)));
    __m128i iahi = _mm_sub_epi16(full, spread_alpha(_mm_unpackhi_epi8(s, zero)));
    __m128i lo = div255_16(_mm_mullo_epi16(_mm_unpacklo_epi8(d, zero), ialo));
    __m128i hi = div255_16(_mm_mullo_epi16(_mm_unpackhi_epi8(d, zero), iahi));
    return _mm_adds_epu8(s, _mm_packus_epi16(lo, hi));
}
/* Four pixels scaled by four factors (16-bit lanes 0..3 of f). */
static inline __m128i scale4(__m128i p, __m128i f)
{
    const __m128i zero = _mm_setzero_si128();
    f = _mm_unpacklo_epi16(f, f);
    __m128i flo = _mm_unpacklo_epi32(f, f), fhi = _mm_unpackhi_epi32(f, f);
    __m128i lo = div255_16(_mm_mullo_epi16(_mm_unpacklo_epi8(p, zero), flo));
    __m128i hi = div255_16(_mm_mullo_epi16(_mm_unpackhi_epi8(p, zero), fhi));
    return _mm_packus_epi16(lo, hi);
}
static inline __m128i load_cov4(const uint8_t *cov)
{
    uint32_t v;
    memcpy(&v, cov, 4);
    return _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)v), _mm_setzero_si128());
}
static inline bool all_opaque(__m128i s)
{
    return (_mm_movemask_epi8(_mm_cmpeq_epi8(s, _mm_set1_epi8(-1))) & 0x8888) == 0x8888;
}
static inline bool all_zero(__m128i s)
{
    return _mm_movemask_epi8(_mm_cmpeq_epi8(s, _mm_setzero_si128())) == 0xffff;
}
#endif

void gfx_row_fill(uint32_t *d, int n, uint32_t px)
{
#ifdef GFX_SSE2
    if (n >= 16) {
        __m128i v = _mm_set1_epi32((int)px);
        while ((uintptr_t)d & 15) *d++ = px, n--;
        for (; n >= 16; n -= 16, d += 16) {
            _mm_store_si128((__m128i *)d, v);
            _mm_store_si128((__m128i *)d + 1, v);
            _mm_store_si128((__m128i *)d + 2, v);
            _mm_store_si128((__m128i *)d + 3, v);
        }
        for (; n >= 4; n -= 4, d += 4) _mm_store_si128((__m128i *)d, v);
    }
#endif
    while (n-- > 0) *d++ = px;
}

void gfx_row_copy_opaque(uint32_t *d, const uint32_t *s, int n)
{
#ifdef GFX_SSE2
    const __m128i a = _mm_set1_epi32((int)0xff000000u);
    for (; n >= 4; n -= 4, d += 4, s += 4)
        _mm_storeu_si128((__m128i *)d, _mm_or_si128(_mm_loadu_si128((const __m128i *)s), a));
#endif
    for (; n > 0; n--) *d++ = *s++ | 0xff000000u;
}

void gfx_row_over(uint32_t *d, const uint32_t *s, int n)
{
#ifdef GFX_SSE2
    for (; n >= 4; n -= 4, d += 4, s += 4) {
        __m128i sv = _mm_loadu_si128((const __m128i *)s);
        if (all_zero(sv)) continue;
        if (!all_opaque(sv)) sv = over4(_mm_loadu_si128((__m128i *)d), sv);
        _mm_storeu_si128((__m128i *)d, sv);
    }
#endif
    for (; n > 0; n--, d++, s++) {
        uint32_t p = *s;
        if (p >> 24 == 255) *d = p;
        else if (p) *d = over_px(*d, p);
    }
}

void gfx_row_over_alpha(uint32_t *d, const uint32_t *s, int n, int alpha)
{
    if (alpha >= 255) { gfx_row_over(d, s, n); return; }
    if (alpha <= 0) return;
#ifdef GFX_SSE2
    const __m128i f = _mm_set1_epi16((short)alpha);
    for (; n >= 4; n -= 4, d += 4, s += 4) {
        __m128i sv = _mm_loadu_si128((const __m128i *)s);
        if (all_zero(sv)) continue;
        sv = over4(_mm_loadu_si128((__m128i *)d), scale4(sv, f));
        _mm_storeu_si128((__m128i *)d, sv);
    }
#endif
    for (; n > 0; n--, d++, s++)
        if (*s) *d = over_px(*d, scale_px(*s, (unsigned)alpha));
}

void gfx_row_over_cov(uint32_t *d, const uint32_t *s, const uint8_t *cov, int n, int alpha)
{
    if (alpha <= 0) return;
#ifdef GFX_SSE2
    const __m128i av = _mm_set1_epi16((short)alpha);
    for (; n >= 4; n -= 4, d += 4, s += 4, cov += 4) {
        uint32_t c4;
        memcpy(&c4, cov, 4);
        if (!c4) continue;
        __m128i sv = _mm_loadu_si128((const __m128i *)s);
        if (c4 != 0xffffffffu || alpha < 255) {
            __m128i f = load_cov4(cov);
            if (alpha < 255) f = div255_16(_mm_mullo_epi16(f, av));
            sv = scale4(sv, f);
        } else if (all_opaque(sv)) {
            _mm_storeu_si128((__m128i *)d, sv);
            continue;
        }
        _mm_storeu_si128((__m128i *)d, over4(_mm_loadu_si128((__m128i *)d), sv));
    }
#endif
    for (; n > 0; n--, d++, s++, cov++) {
        unsigned a = *cov;
        if (!a) continue;
        if (alpha < 255) a = gfx_div255(a * (unsigned)alpha);
        *d = over_px(*d, a == 255 ? *s : scale_px(*s, a));
    }
}

void gfx_row_solid(uint32_t *d, int n, uint32_t premul)
{
    unsigned ia = 255 - (premul >> 24);
    if (!ia) { gfx_row_fill(d, n, premul); return; }
    if (!premul) return;
#ifdef GFX_SSE2
    const __m128i zero = _mm_setzero_si128(), iav = _mm_set1_epi16((short)ia);
    const __m128i sv = _mm_set1_epi32((int)premul);
    for (; n >= 4; n -= 4, d += 4) {
        __m128i dv = _mm_loadu_si128((__m128i *)d);
        __m128i lo = div255_16(_mm_mullo_epi16(_mm_unpacklo_epi8(dv, zero), iav));
        __m128i hi = div255_16(_mm_mullo_epi16(_mm_unpackhi_epi8(dv, zero), iav));
        _mm_storeu_si128((__m128i *)d, _mm_adds_epu8(sv, _mm_packus_epi16(lo, hi)));
    }
#endif
    for (; n > 0; n--, d++) *d = premul + scale_px(*d, ia);
}

void gfx_row_solid_cov(uint32_t *d, const uint8_t *cov, int n, uint32_t premul)
{
    bool opaque = premul >> 24 == 255;
    if (!premul) return;
#ifdef GFX_SSE2
    const __m128i sv = _mm_set1_epi32((int)premul);
    for (; n >= 4; n -= 4, d += 4, cov += 4) {
        uint32_t c4;
        memcpy(&c4, cov, 4);
        if (!c4) continue;
        if (c4 == 0xffffffffu) {
            if (opaque) _mm_storeu_si128((__m128i *)d, sv);
            else _mm_storeu_si128((__m128i *)d, over4(_mm_loadu_si128((__m128i *)d), sv));
            continue;
        }
        __m128i s = scale4(sv, load_cov4(cov));
        _mm_storeu_si128((__m128i *)d, over4(_mm_loadu_si128((__m128i *)d), s));
    }
#endif
    for (; n > 0; n--, d++, cov++) {
        unsigned a = *cov;
        if (a == 255) *d = opaque ? premul : over_px(*d, premul);
        else if (a) *d = over_px(*d, scale_px(premul, a));
    }
}

void gfx_cov_mul(uint8_t *out, const uint8_t *a, const uint8_t *b, int n)
{
#ifdef GFX_SSE2
    const __m128i zero = _mm_setzero_si128();
    for (; n >= 16; n -= 16, out += 16, a += 16, b += 16) {
        __m128i av = _mm_loadu_si128((const __m128i *)a), bv = _mm_loadu_si128((const __m128i *)b);
        __m128i lo = _mm_mullo_epi16(_mm_unpacklo_epi8(av, zero), _mm_unpacklo_epi8(bv, zero));
        __m128i hi = _mm_mullo_epi16(_mm_unpackhi_epi8(av, zero), _mm_unpackhi_epi8(bv, zero));
        _mm_storeu_si128((__m128i *)out, _mm_packus_epi16(div255_16(lo), div255_16(hi)));
    }
#endif
    for (; n > 0; n--) *out++ = (uint8_t)gfx_div255((unsigned)*a++ * *b++);
}

void gfx_cov_scale(uint8_t *out, const uint8_t *a, int n, int alpha)
{
    if (alpha >= 255) {
        if (out != a) memmove(out, a, (size_t)n);
        return;
    }
#ifdef GFX_SSE2
    const __m128i zero = _mm_setzero_si128(), f = _mm_set1_epi16((short)alpha);
    for (; n >= 16; n -= 16, out += 16, a += 16) {
        __m128i av = _mm_loadu_si128((const __m128i *)a);
        __m128i lo = div255_16(_mm_mullo_epi16(_mm_unpacklo_epi8(av, zero), f));
        __m128i hi = div255_16(_mm_mullo_epi16(_mm_unpackhi_epi8(av, zero), f));
        _mm_storeu_si128((__m128i *)out, _mm_packus_epi16(lo, hi));
    }
#endif
    for (; n > 0; n--) *out++ = (uint8_t)gfx_div255((unsigned)*a++ * (unsigned)alpha);
}
