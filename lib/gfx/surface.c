/* Colours, rectangles, regions, surfaces and the unclipped fast paths. */
#include "internal.h"

/* --- colours ---------------------------------------------------------------- */
uint32_t gfx_premultiply(gfx_color c)
{
    unsigned a = c >> 24;
    if (a == 255) return c;
    return (gfx_px_scale(c, (int)a) & 0x00ffffffu) | a << 24;
}

gfx_color gfx_unpremultiply(uint32_t p)
{
    unsigned a = p >> 24;
    if (a == 255) return p;
    if (!a) return 0;
    unsigned r = ((p >> 16 & 255) * 255 + a / 2) / a, g = ((p >> 8 & 255) * 255 + a / 2) / a;
    unsigned b = ((p & 255) * 255 + a / 2) / a;
    return a << 24 | GFX_MIN(r, 255u) << 16 | GFX_MIN(g, 255u) << 8 | GFX_MIN(b, 255u);
}

gfx_color gfx_with_alpha(gfx_color c, float alpha)
{
    float a = (float)(c >> 24) * alpha;
    int ia = gfx_finite(a) ? gfx_iround(GFX_CLAMP(a, 0.0f, 255.0f)) : 0;
    return (c & 0x00ffffffu) | (uint32_t)ia << 24;
}

/* Interpolates premultiplied values, so that fading to GFX_TRANSPARENT keeps
 * the hue instead of going through grey. */
gfx_color gfx_mix(gfx_color a, gfx_color b, float t)
{
    if (!(t > 0)) return a;
    if (t >= 1) return b;
    uint32_t pa = gfx_premultiply(a), pb = gfx_premultiply(b), out = 0;
    int w = gfx_iround(t * 256.0f);
    for (int shift = 0; shift < 32; shift += 8) {
        int ca = (int)(pa >> shift & 255), cb = (int)(pb >> shift & 255);
        out |= (uint32_t)(ca + (((cb - ca) * w + 128) >> 8)) << shift;
    }
    return gfx_unpremultiply(out);
}

/* --- rectangles and regions --------------------------------------------------- */
gfx_rect gfx_rect_intersect(gfx_rect a, gfx_rect b)
{
    int x0 = GFX_MAX(a.x, b.x), y0 = GFX_MAX(a.y, b.y);
    /* 64-bit sums: x + w may overflow for rectangles made from garbage. */
    int64_t x1 = GFX_MIN((int64_t)a.x + a.w, (int64_t)b.x + b.w);
    int64_t y1 = GFX_MIN((int64_t)a.y + a.h, (int64_t)b.y + b.h);
    if (a.w <= 0 || a.h <= 0 || b.w <= 0 || b.h <= 0 || x1 <= x0 || y1 <= y0)
        return gfx_rect_make(0, 0, 0, 0);
    return gfx_rect_make(x0, y0, (int)(x1 - x0), (int)(y1 - y0));
}

gfx_rect gfx_rect_union(gfx_rect a, gfx_rect b)
{
    if (gfx_rect_empty(a)) return gfx_rect_empty(b) ? gfx_rect_make(0, 0, 0, 0) : b;
    if (gfx_rect_empty(b)) return a;
    int x0 = GFX_MIN(a.x, b.x), y0 = GFX_MIN(a.y, b.y);
    int x1 = GFX_MAX(a.x + a.w, b.x + b.w), y1 = GFX_MAX(a.y + a.h, b.y + b.h);
    return gfx_rect_make(x0, y0, x1 - x0, y1 - y0);
}

bool gfx_rect_contains(gfx_rect r, int x, int y)
{
    return x >= r.x && y >= r.y && x - r.x < r.w && y - r.y < r.h;
}

void gfx_region_clear(gfx_region *r) { r->count = 0; }
bool gfx_region_empty(const gfx_region *r) { return r->count == 0; }

gfx_rect gfx_region_bounds(const gfx_region *r)
{
    gfx_rect b = {0, 0, 0, 0};
    for (int i = 0; i < r->count; i++) b = gfx_rect_union(b, r->rects[i]);
    return b;
}

/* a minus b as up to four rectangles (full-width bands above and below). */
static int rect_subtract(gfx_rect a, gfx_rect b, gfx_rect out[4])
{
    gfx_rect i = gfx_rect_intersect(a, b);
    int n = 0;
    if (gfx_rect_empty(i)) { out[0] = a; return 1; }
    if (i.y > a.y) out[n++] = gfx_rect_make(a.x, a.y, a.w, i.y - a.y);
    if (i.y + i.h < a.y + a.h) out[n++] = gfx_rect_make(a.x, i.y + i.h, a.w, a.y + a.h - i.y - i.h);
    if (i.x > a.x) out[n++] = gfx_rect_make(a.x, i.y, i.x - a.x, i.h);
    if (i.x + i.w < a.x + a.w) out[n++] = gfx_rect_make(i.x + i.w, i.y, a.x + a.w - i.x - i.w, i.h);
    return n;
}

/* Joins rectangles that share a whole edge; keeps damage lists short. */
static void region_coalesce(gfx_region *r)
{
    for (bool again = true; again;) {
        again = false;
        for (int i = 0; i < r->count && !again; i++)
            for (int j = i + 1; j < r->count; j++) {
                gfx_rect a = r->rects[i], b = r->rects[j];
                bool side = a.y == b.y && a.h == b.h && (a.x + a.w == b.x || b.x + b.w == a.x);
                bool stack = a.x == b.x && a.w == b.w && (a.y + a.h == b.y || b.y + b.h == a.y);
                if (!side && !stack) continue;
                r->rects[i] = gfx_rect_union(a, b);
                r->rects[j] = r->rects[--r->count];
                again = true;
                break;
            }
    }
}

void gfx_region_add(gfx_region *r, gfx_rect rect)
{
    gfx_rect pieces[GFX_REGION_MAX * 2], next[GFX_REGION_MAX * 2];
    int n = 1;
    if (gfx_rect_empty(rect)) return;
    pieces[0] = rect;
    /* Only the parts that are not covered yet are new. */
    for (int i = 0; i < r->count && n > 0; i++) {
        int m = 0;
        for (int k = 0; k < n; k++) {
            if (m + 4 > GFX_COUNT(next)) goto merge;
            m += rect_subtract(pieces[k], r->rects[i], next + m);
        }
        memcpy(pieces, next, (size_t)m * sizeof(gfx_rect));
        n = m;
    }
    if (r->count + n > GFX_REGION_MAX) {
        region_coalesce(r);
        if (r->count + n > GFX_REGION_MAX) goto merge;
    }
    for (int k = 0; k < n; k++) r->rects[r->count++] = pieces[k];
    region_coalesce(r);
    return;
merge:
    /* Too fragmented to stay exact: cover everything with one rectangle. */
    r->rects[0] = gfx_rect_union(gfx_region_bounds(r), rect);
    r->count = 1;
}

/* When the result would need more rectangles than fit, the affected rectangle
 * is kept whole: the region may then be larger than the exact difference, which
 * is the safe direction for damage. */
void gfx_region_subtract(gfx_region *r, gfx_rect rect)
{
    gfx_region out;
    out.count = 0;
    for (int i = 0; i < r->count; i++) {
        gfx_rect parts[4];
        int n = rect_subtract(r->rects[i], rect, parts);
        int left = r->count - i - 1;        /* each of the others needs a slot */
        if (out.count + n + left > GFX_REGION_MAX) parts[0] = r->rects[i], n = 1;
        for (int k = 0; k < n; k++) out.rects[out.count++] = parts[k];
    }
    *r = out;
}

void gfx_region_intersect(gfx_region *r, gfx_rect rect)
{
    int n = 0;
    for (int i = 0; i < r->count; i++) {
        gfx_rect x = gfx_rect_intersect(r->rects[i], rect);
        if (!gfx_rect_empty(x)) r->rects[n++] = x;
    }
    r->count = n;
}

/* --- surfaces -------------------------------------------------------------- */
gfx_surface *gfx_surface_create(int width, int height)
{
    if (width <= 0 || height <= 0 || width > 32767 || height > 32767) return NULL;
    size_t bytes = (size_t)width * (size_t)height * 4;
    if (bytes / 4 / (size_t)width != (size_t)height) return NULL;
    gfx_surface *s = malloc(sizeof(*s));
    uint32_t *pixels = malloc(bytes);
    if (!s || !pixels) {
        free(s);
        free(pixels);
        return NULL;
    }
    memset(pixels, 0, bytes);
    s->pixels = pixels;
    s->width = width;
    s->height = height;
    s->stride = width;
    s->opaque = false;
    s->owned = true;
    return s;
}

void gfx_surface_destroy(gfx_surface *s)
{
    if (!s) return;
    if (s->owned) free(s->pixels);
    free(s);
}

gfx_surface gfx_surface_wrap(uint32_t *pixels, int width, int height, int stride, bool opaque)
{
    gfx_surface s = {pixels, width, height, stride, opaque, false};
    if (!pixels || width <= 0 || height <= 0 || stride < width) s.width = s.height = 0;
    return s;
}

/* Clips a blit to both surfaces; false when nothing is left. */
static bool clip_blit(const gfx_surface *dst, int *dx, int *dy, const gfx_surface *src,
                      gfx_rect *from)
{
    if (!dst || !src || !dst->pixels || !src->pixels) return false;
    gfx_rect f = gfx_rect_intersect(*from, gfx_rect_make(0, 0, src->width, src->height));
    if (gfx_rect_empty(f)) return false;
    int64_t x = (int64_t)*dx + f.x - from->x, y = (int64_t)*dy + f.y - from->y;
    if (x < -40000 || x > 40000 || y < -40000 || y > 40000) return false;
    gfx_rect to = gfx_rect_intersect(gfx_rect_make((int)x, (int)y, f.w, f.h),
                                     gfx_rect_make(0, 0, dst->width, dst->height));
    if (gfx_rect_empty(to)) return false;
    f.x += to.x - (int)x;
    f.y += to.y - (int)y;
    f.w = to.w;
    f.h = to.h;
    *dx = to.x;
    *dy = to.y;
    *from = f;
    return true;
}

void gfx_copy(gfx_surface *dst, int dx, int dy, const gfx_surface *src, gfx_rect from)
{
    if (!clip_blit(dst, &dx, &dy, src, &from)) return;
    bool force = src->opaque && !dst->opaque;
    /* Scrolling inside one surface: pick the row order that does not overwrite
     * rows before they are read; memmove handles the overlap inside a row. */
    bool up = dst->pixels == src->pixels && dy > from.y;
    for (int i = 0; i < from.h; i++) {
        int row = up ? from.h - 1 - i : i;
        uint32_t *d = dst->pixels + (size_t)(dy + row) * (size_t)dst->stride + dx;
        const uint32_t *s = src->pixels + (size_t)(from.y + row) * (size_t)src->stride + from.x;
        if (force && d != s) {
            if (dst->pixels == src->pixels) {
                memmove(d, s, (size_t)from.w * 4);
                gfx_row_copy_opaque(d, d, from.w);
            } else gfx_row_copy_opaque(d, s, from.w);
        } else memmove(d, s, (size_t)from.w * 4);
    }
}

void gfx_over(gfx_surface *dst, int dx, int dy, const gfx_surface *src, gfx_rect from,
              uint8_t alpha)
{
    if (!alpha) return;
    if (src && src->opaque && alpha == 255) { gfx_copy(dst, dx, dy, src, from); return; }
    if (!clip_blit(dst, &dx, &dy, src, &from)) return;
    for (int row = 0; row < from.h; row++) {
        uint32_t *d = dst->pixels + (size_t)(dy + row) * (size_t)dst->stride + dx;
        const uint32_t *s = src->pixels + (size_t)(from.y + row) * (size_t)src->stride + from.x;
        if (!src->opaque) {
            gfx_row_over_alpha(d, s, from.w, alpha);
            continue;
        }
        /* The alpha byte of an opaque source is undefined. */
        uint32_t tmp[256];
        for (int x = 0; x < from.w; x += 256) {
            int n = GFX_MIN(256, from.w - x);
            gfx_row_copy_opaque(tmp, s + x, n);
            gfx_row_over_alpha(d + x, tmp, n, alpha);
        }
    }
}

void gfx_clear(gfx_surface *dst, gfx_rect rect, uint32_t premultiplied)
{
    if (!dst || !dst->pixels) return;
    rect = gfx_rect_intersect(rect, gfx_rect_make(0, 0, dst->width, dst->height));
    for (int row = 0; row < rect.h; row++)
        gfx_row_fill(dst->pixels + (size_t)(rect.y + row) * (size_t)dst->stride + rect.x, rect.w,
                     premultiplied);
}

/* --- saturation and brightness ------------------------------------------------ */
/* Works on premultiplied pixels: grey = luma, c' = grey + (c - grey) * sat +
 * brightness * alpha, clamped to 0..alpha.  Fixed point, the same in C and SSE2. */
void gfx_adjust(gfx_surface *s, gfx_rect rect, float saturation, float brightness)
{
    if (!s || !s->pixels || !gfx_finite(saturation) || !gfx_finite(brightness)) return;
    rect = gfx_rect_intersect(rect, gfx_rect_make(0, 0, s->width, s->height));
    int sat = gfx_iround(GFX_CLAMP(saturation, 0.0f, 15.0f) * 1024.0f);
    int bright = gfx_iround(GFX_CLAMP(brightness, -1.0f, 1.0f) * 255.0f);
    unsigned babs = (unsigned)(bright < 0 ? -bright : bright);
    if (sat == 1024 && !bright) return;
    for (int row = 0; row < rect.h; row++) {
        uint32_t *p = s->pixels + (size_t)(rect.y + row) * (size_t)s->stride + rect.x;
        int n = rect.w;
#ifdef GFX_SSE2
        const __m128i zero = _mm_setzero_si128(), satv = _mm_set1_epi16((short)sat);
        const __m128i wts = _mm_set_epi16(0, 54, 183, 19, 0, 54, 183, 19);
        const __m128i bv = _mm_set1_epi16((short)babs), amask = _mm_set1_epi32((int)0xff000000u);
        for (; n >= 4; n -= 4, p += 4) {
            __m128i px = _mm_loadu_si128((__m128i *)p), out[2];
            __m128i opaque = s->opaque ? amask : zero;
            px = _mm_or_si128(px, opaque);
            for (int half = 0; half < 2; half++) {
                __m128i c = half ? _mm_unpackhi_epi8(px, zero) : _mm_unpacklo_epi8(px, zero);
                __m128i a = gfx_spread_alpha(c);
                /* luma = (19 b + 183 g + 54 r) >> 8 per pixel, in all lanes */
                __m128i l = _mm_madd_epi16(c, wts);
                l = _mm_add_epi32(l, _mm_srli_epi64(l, 32));
                l = _mm_srli_epi32(_mm_shuffle_epi32(l, 0xa0), 8);
                l = _mm_packs_epi32(l, l);
                l = _mm_unpacklo_epi16(l, l);
                __m128i d = _mm_mulhi_epi16(_mm_slli_epi16(_mm_sub_epi16(c, l), 6), satv);
                __m128i b = gfx_div255_epi16(_mm_mullo_epi16(a, bv));
                d = _mm_add_epi16(d, l);
                d = bright < 0 ? _mm_sub_epi16(d, b) : _mm_add_epi16(d, b);
                out[half] = _mm_min_epi16(_mm_max_epi16(d, zero), a);
            }
            __m128i res = _mm_packus_epi16(out[0], out[1]);
            res = _mm_or_si128(_mm_andnot_si128(amask, res), _mm_and_si128(amask, px));
            _mm_storeu_si128((__m128i *)p, res);
        }
#endif
        for (; n > 0; n--, p++) {
            uint32_t px = s->opaque ? *p | 0xff000000u : *p;
            int a = (int)(px >> 24), c[3] = {(int)(px & 255), (int)(px >> 8 & 255),
                                             (int)(px >> 16 & 255)};
            int l = (19 * c[0] + 183 * c[1] + 54 * c[2]) >> 8;
            int b = (int)gfx_div255((unsigned)a * babs);
            uint32_t out = px & 0xff000000u;
            for (int k = 0; k < 3; k++) {
                int v = l + (((c[k] - l) * 64 * sat) >> 16) + (bright < 0 ? -b : b);
                out |= (uint32_t)GFX_CLAMP(v, 0, a) << (8 * k);
            }
            *p = out;
        }
    }
}
