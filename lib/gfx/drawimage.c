/* Drawing images through the canvas: a sampler turns device pixels back into
 * image coordinates, the rectangle or path code supplies the coverage.  So
 * rotated images get antialiased edges and clips, masks and opacity work as
 * for any other fill. */
#include "internal.h"

static inline uint32_t lerp_px(uint32_t a, uint32_t b, unsigned f)     /* f: 0..256 */
{
    uint32_t rb = ((a & 0x00ff00ff) * (256 - f) + (b & 0x00ff00ff) * f + 0x00800080) >> 8 & 0x00ff00ff;
    uint32_t ag = ((a >> 8 & 0x00ff00ff) * (256 - f) + (b >> 8 & 0x00ff00ff) * f + 0x00800080) & 0xff00ff00;
    return rb | ag;
}

static inline uint32_t texel(const struct gfx_sampler *s, int u, int v)
{
    const gfx_surface *im = s->image;
    u = GFX_CLAMP(u, s->from.x, s->from.x + s->from.w - 1);
    v = GFX_CLAMP(v, s->from.y, s->from.y + s->from.h - 1);
    uint32_t p = im->pixels[(size_t)v * (size_t)im->stride + u];
    return im->opaque ? p | 0xff000000u : p;
}

static inline uint32_t sample(const struct gfx_sampler *s, int32_t u, int32_t v)   /* 16.16 */
{
    uint32_t p;
    if (s->filter == GFX_NEAREST) p = texel(s, u >> 16, v >> 16);
    else {
        u -= 32768;
        v -= 32768;
        int iu = u >> 16, iv = v >> 16;
        unsigned fu = (unsigned)(u >> 8) & 255, fv = (unsigned)(v >> 8) & 255;
        p = lerp_px(lerp_px(texel(s, iu, iv), texel(s, iu + 1, iv), fu),
                    lerp_px(texel(s, iu, iv + 1), texel(s, iu + 1, iv + 1), fu), fv);
    }
    return s->stencil ? gfx_px_scale(s->tint, (int)(p >> 24)) : p;
}

/* Bilinear sample whose four texels are known to lie inside the image. */
static inline uint32_t sample_inside(const struct gfx_sampler *s, int32_t u, int32_t v)
{
    const gfx_surface *im = s->image;
    u -= 32768;
    v -= 32768;
    const uint32_t *r0 = im->pixels + (size_t)(v >> 16) * (size_t)im->stride + (u >> 16);
    const uint32_t *r1 = r0 + im->stride;
    unsigned fu = (unsigned)(u >> 8) & 255, fv = (unsigned)(v >> 8) & 255;
#ifdef GFX_SSE2
    const __m128i zero = _mm_setzero_si128(), half = _mm_set1_epi16(128);
    __m128i wx = _mm_unpacklo_epi64(_mm_set1_epi16((short)(256 - fu)), _mm_set1_epi16((short)fu));
    __m128i t = _mm_mullo_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)r0), zero), wx);
    __m128i b = _mm_mullo_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)r1), zero), wx);
    t = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(t, _mm_srli_si128(t, 8)), half), 8);
    b = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(b, _mm_srli_si128(b, 8)), half), 8);
    t = _mm_add_epi16(_mm_mullo_epi16(t, _mm_set1_epi16((short)(256 - fv))), _mm_mullo_epi16(b, _mm_set1_epi16((short)fv)));
    t = _mm_srli_epi16(_mm_add_epi16(t, half), 8);
    uint32_t p = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(t, t));
#else
    uint32_t p = lerp_px(lerp_px(r0[0], r0[1], fu), lerp_px(r1[0], r1[1], fu), fv);
#endif
    if (im->opaque) p |= 0xff000000u;
    return s->stencil ? gfx_px_scale(s->tint, (int)(p >> 24)) : p;
}

/* The pixels i of a run for which start + i * step stays within lo..hi. */
static void range_inside(int32_t start, int32_t step, int32_t lo, int32_t hi, int n, int *from, int *to)
{
    int a = 0, b = n;
    if (step == 0) {
        if (start < lo || start > hi) b = 0;
    } else {
        /* doubles for the estimate, integers for the proof */
        double first = ((double)(step > 0 ? lo : hi) - start) / step;
        double last = ((double)(step > 0 ? hi : lo) - start) / step;
        a = first > 0 ? (first < n ? (int)first + 1 : n) : 0;
        b = last < n ? (last > 0 ? (int)last : 0) : n;
        while (a > 0 && (int64_t)start + (int64_t)(a - 1) * step >= lo && (int64_t)start + (int64_t)(a - 1) * step <= hi) a--;
        while (a < b && ((int64_t)start + (int64_t)a * step < lo || (int64_t)start + (int64_t)a * step > hi)) a++;
        while (b > a && ((int64_t)start + (int64_t)(b - 1) * step < lo || (int64_t)start + (int64_t)(b - 1) * step > hi)) b--;
    }
    *from = GFX_MAX(*from, a);
    *to = GFX_MIN(*to, b);
}

void gfx_sampler_shade(const void *sampler, int x, int y, int n, uint32_t *out)
{
    const struct gfx_sampler *s = sampler;
    double px = x + 0.5, py = y + 0.5;
    double u = s->inv.a * px + s->inv.c * py + s->inv.e, v = s->inv.b * px + s->inv.d * py + s->inv.f;
    double du = s->inv.a, dv = s->inv.b, u1 = u + du * (n - 1), v1 = v + dv * (n - 1);
    const double lim = 30000.0;
    if (u > -lim && u < lim && v > -lim && v < lim && u1 > -lim && u1 < lim && v1 > -lim && v1 < lim) {
        int32_t ui = (int32_t)(u * 65536.0), vi = (int32_t)(v * 65536.0);
        int32_t dui = (int32_t)(du * 65536.0), dvi = (int32_t)(dv * 65536.0);
        int i = 0;
        /* Unscaled, unrotated nearest sampling inside the image is a copy. */
        if (dui == 65536 && dvi == 0 && !s->stencil && !s->image->opaque
            && (s->filter == GFX_NEAREST || (!((ui - 32768) & 0xff00) && !((vi - 32768) & 0xff00)))) {
            int iu = (s->filter == GFX_NEAREST ? ui : ui - 32768) >> 16;
            int iv = (s->filter == GFX_NEAREST ? vi : vi - 32768) >> 16;
            if (iu >= s->from.x && iu + n <= s->from.x + s->from.w && iv >= s->from.y
                && iv < s->from.y + s->from.h) {
                memcpy(out, s->image->pixels + (size_t)iv * (size_t)s->image->stride + iu,
                       (size_t)n * 4);
                return;
            }
        }
        if (s->filter != GFX_NEAREST && s->from.w > 1 && s->from.h > 1) {
            /* the middle of the run needs no clamping at the image borders */
            int from = 0, to = n;
            range_inside(ui, dui, (s->from.x << 16) + 32768, ((s->from.x + s->from.w - 1) << 16) + 32767, n, &from, &to);
            range_inside(vi, dvi, (s->from.y << 16) + 32768, ((s->from.y + s->from.h - 1) << 16) + 32767, n, &from, &to);
            for (; i < from && i < n; i++, ui += dui, vi += dvi) out[i] = sample(s, ui, vi);
            for (; i < to; i++, ui += dui, vi += dvi) out[i] = sample_inside(s, ui, vi);
        }
        for (; i < n; i++, ui += dui, vi += dvi) out[i] = sample(s, ui, vi);
        return;
    }
    /* Far outside the fixed point range: clamp each coordinate on its own. */
    for (int i = 0; i < n; i++, u += du, v += dv) {
        double cu = u > -lim ? (u < lim ? u : lim) : -lim, cv = v > -lim ? (v < lim ? v : lim) : -lim;
        out[i] = sample(s, (int32_t)(cu * 65536.0), (int32_t)(cv * 65536.0));
    }
}

/* Whole pixels of an image row, for blits that need no resampling. */
struct blit_rows { const gfx_surface *image; int dx, dy; };
static const uint32_t *direct_row(const void *ctx, int x, int y)
{
    const struct blit_rows *r = ctx;
    return r->image->pixels + (size_t)(y - r->dy) * (size_t)r->image->stride + (x - r->dx);
}
static void direct_shade(const void *ctx, int x, int y, int n, uint32_t *out)
{
    memcpy(out, direct_row(ctx, x, y), (size_t)n * 4);
}

static void opaque_shade(const void *ctx, int x, int y, int n, uint32_t *out)
{
    gfx_row_copy_opaque(out, direct_row(ctx, x, y), n);
}

static bool whole(float v) { return fabsf(v - (float)gfx_iround(v)) < 1.0f / 512; }

static void draw(gfx_canvas *c, const gfx_surface *image, const gfx_rectf *from, gfx_rectf to,
                 gfx_filter filter, bool stencil, gfx_color color)
{
    const struct gfx_state *st = gfx_top(c);
    struct gfx_source src;
    struct gfx_sampler s;
    if (!image || !image->pixels || image->width <= 0 || image->height <= 0) return;
    gfx_rectf f = from ? *from : gfx_rectf_make(0, 0, (float)image->width, (float)image->height);
    if (!(f.w > 0) || !(f.h > 0) || !(to.w > 0) || !(to.h > 0) || gfx_rect_empty(st->clip)) return;
    if (!gfx_finite(f.x + f.y + f.w + f.h + to.x + to.y + to.w + to.h)) return;
    float o = st->opacity;
    memset(&src, 0, sizeof(src));
    src.alpha = o >= 1 ? 255 : o > 0 ? gfx_iround(o * 255.0f) : 0;

    /* image pixel -> device */
    gfx_matrix local = {to.w / f.w, 0, 0, to.h / f.h, to.x - f.x * to.w / f.w, to.y - f.y * to.h / f.h};
    gfx_matrix dev = gfx_matrix_multiply(&local, &st->matrix);
    if (!gfx_finite(dev.a + dev.b + dev.c + dev.d + dev.e + dev.f)) return;
    gfx_rect bounds = gfx_rect_make(0, 0, image->width, image->height);
    if (fabsf(f.x) > 1e6f || fabsf(f.y) > 1e6f || f.w > 1e6f || f.h > 1e6f) return;
    int fx0 = gfx_ifloor(f.x), fy0 = gfx_ifloor(f.y);
    gfx_rect fi = gfx_rect_intersect(bounds, gfx_rect_make(fx0, fy0, gfx_iceil(f.x + f.w) - fx0,
                                                           gfx_iceil(f.y + f.h) - fy0));
    if (gfx_rect_empty(fi)) return;

    if (!stencil && gfx_matrix_is_translation(&dev) && whole(dev.e) && whole(dev.f)
        && whole(f.x) && whole(f.y) && whole(f.w) && whole(f.h) && fabsf(dev.e) < 1e6f
        && fabsf(dev.f) < 1e6f) {
        /* 1:1 on the pixel grid: rows are used as they are */
        struct blit_rows rows = {image, gfx_iround(dev.e), gfx_iround(dev.f)};
        struct gfx_blit b;
        gfx_rect r = gfx_rect_intersect(st->clip, gfx_rect_make(fi.x + rows.dx, fi.y + rows.dy,
                                                                 fi.w, fi.h));
        if (!src.alpha) return;
        if (image->opaque && !st->mask && src.alpha == 255) {
            gfx_copy(c->target, r.x, r.y, image, gfx_rect_make(r.x - rows.dx, r.y - rows.dy, r.w, r.h));
            return;
        }
        src.shade = image->opaque ? opaque_shade : direct_shade;
        src.row = image->opaque ? NULL : direct_row;    /* opaque: alpha must be forced */
        src.ctx = &rows;
        src.opaque = image->opaque;
        b.dst = c->target;
        b.mask = st->mask;
        b.src = src;
        for (int y = r.y; y < r.y + r.h; y++) gfx_blit_span(&b, y, r.x, r.w, NULL, 255);
        return;
    }

    float sx = gfx_sqrt(dev.a * dev.a + dev.b * dev.b), sy = gfx_sqrt(dev.c * dev.c + dev.d * dev.d);
    if (filter == GFX_SMOOTH && (sx < 0.75f || sy < 0.75f) && sx > 0 && sy > 0) {
        /* Shrinking: average the source area first, then place the result. */
        int tw = sx < 1 ? GFX_MAX(1, gfx_iround((float)fi.w * sx)) : fi.w;
        int th = sy < 1 ? GFX_MAX(1, gfx_iround((float)fi.h * sy)) : fi.h;
        gfx_surface *small = gfx_surface_create(tw, th);
        if (small) {
            gfx_scale(small, gfx_rect_make(0, 0, tw, th), image, fi);
            small->opaque = image->opaque;
            /* the part of `to` that the integer source rectangle covers */
            gfx_rectf t2 = {to.x + ((float)fi.x - f.x) * to.w / f.w, to.y + ((float)fi.y - f.y) * to.h / f.h,
                            (float)fi.w * to.w / f.w, (float)fi.h * to.h / f.h};
            draw(c, small, NULL, t2, GFX_BILINEAR, stencil, color);
            gfx_surface_destroy(small);
            return;
        }
    }
    s.image = image;
    s.from = fi;
    s.filter = filter == GFX_NEAREST ? GFX_NEAREST : GFX_BILINEAR;
    s.stencil = stencil;
    s.tint = gfx_premultiply(color);
    if (!gfx_matrix_invert(&dev, &s.inv)) return;
    src.shade = gfx_sampler_shade;
    src.ctx = &s;
    src.opaque = image->opaque && !stencil;
    gfx_fill_rect_source(c, to, &src);
}

void gfx_draw_image(gfx_canvas *c, const gfx_surface *image, const gfx_rectf *from,
                    gfx_rectf to, gfx_filter filter)
{
    draw(c, image, from, to, filter, false, 0);
}

void gfx_draw_mask(gfx_canvas *c, const gfx_surface *image, gfx_rectf to, gfx_color color)
{
    draw(c, image, NULL, to, GFX_BILINEAR, true, color);
}
