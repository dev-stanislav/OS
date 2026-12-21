/* The canvas: transform, clip and opacity state, compositing of spans and the
 * shape drawing calls. */
#include "internal.h"

/* --- matrices ---------------------------------------------------------------- */
gfx_matrix gfx_matrix_multiply(const gfx_matrix *a, const gfx_matrix *b)
{
    gfx_matrix m = {b->a * a->a + b->c * a->b, b->b * a->a + b->d * a->b,
                    b->a * a->c + b->c * a->d, b->b * a->c + b->d * a->d,
                    b->a * a->e + b->c * a->f + b->e, b->b * a->e + b->d * a->f + b->f};
    return m;
}

bool gfx_matrix_invert(const gfx_matrix *m, gfx_matrix *out)
{
    double det = (double)m->a * m->d - (double)m->b * m->c;
    if (!(det > 1e-12 || det < -1e-12) || !gfx_finite((float)det)) return false;
    double inv = 1.0 / det;
    out->a = (float)(m->d * inv);
    out->b = (float)(-m->b * inv);
    out->c = (float)(-m->c * inv);
    out->d = (float)(m->a * inv);
    out->e = (float)(((double)m->c * m->f - (double)m->d * m->e) * inv);
    out->f = (float)(((double)m->b * m->e - (double)m->a * m->f) * inv);
    return gfx_finite(out->a + out->b + out->c + out->d + out->e + out->f);
}

/* Integer rectangle that contains the transformed rectangle. */
gfx_rect gfx_device_bounds(const gfx_matrix *m, gfx_rectf r)
{
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < 4; i++) {
        float ux = r.x + (i & 1 ? r.w : 0), uy = r.y + (i & 2 ? r.h : 0);
        float x = m->a * ux + m->c * uy + m->e, y = m->b * ux + m->d * uy + m->f;
        if (!gfx_finite(x) || !gfx_finite(y)) return gfx_rect_make(0, 0, 0, 0);
        x0 = GFX_MIN(x0, x), x1 = GFX_MAX(x1, x);
        y0 = GFX_MIN(y0, y), y1 = GFX_MAX(y1, y);
    }
    x0 = GFX_MAX(x0, -1e6f), y0 = GFX_MAX(y0, -1e6f);
    x1 = GFX_MIN(x1, 1e6f), y1 = GFX_MIN(y1, 1e6f);
    if (x1 < x0 || y1 < y0) return gfx_rect_make(0, 0, 0, 0);
    int ix = gfx_ifloor(x0), iy = gfx_ifloor(y0);
    return gfx_rect_make(ix, iy, gfx_iceil(x1) - ix + 1, gfx_iceil(y1) - iy + 1);
}

/* --- state --------------------------------------------------------------------- */
static void mask_release(struct gfx_mask *m)
{
    if (m && --m->refs == 0) free(m);
}

void gfx_canvas_init(gfx_canvas *c, gfx_surface *target)
{
    static const gfx_matrix identity = {1, 0, 0, 1, 0, 0};
    c->target = target;
    c->depth = 0;
    c->state[0].matrix = identity;
    c->state[0].opacity = 1;
    c->state[0].mask = NULL;
    c->state[0].clip = target && target->pixels
        ? gfx_rect_make(0, 0, target->width, target->height) : gfx_rect_make(0, 0, 0, 0);
}

void gfx_canvas_finish(gfx_canvas *c)
{
    int top = GFX_MIN(c->depth, GFX_STATE_MAX - 1);
    for (int i = 0; i <= top; i++) {
        mask_release(c->state[i].mask);
        c->state[i].mask = NULL;
    }
    c->depth = 0;
}

void gfx_save(gfx_canvas *c)
{
    if (c->depth + 1 < GFX_STATE_MAX) {
        c->state[c->depth + 1] = c->state[c->depth];
        if (c->state[c->depth].mask) c->state[c->depth].mask->refs++;
    }
    c->depth++;
}

void gfx_restore(gfx_canvas *c)
{
    if (c->depth <= 0) return;
    if (c->depth < GFX_STATE_MAX) {
        mask_release(c->state[c->depth].mask);
        c->state[c->depth].mask = NULL;
    }
    c->depth--;
}

void gfx_translate(gfx_canvas *c, float x, float y)
{
    gfx_matrix *m = &gfx_top(c)->matrix;
    m->e += m->a * x + m->c * y;
    m->f += m->b * x + m->d * y;
}

void gfx_scale_by(gfx_canvas *c, float sx, float sy)
{
    gfx_matrix *m = &gfx_top(c)->matrix;
    m->a *= sx, m->b *= sx;
    m->c *= sy, m->d *= sy;
}

void gfx_rotate(gfx_canvas *c, float radians)
{
    gfx_matrix *m = &gfx_top(c)->matrix, o = *m;
    float cs = cosf(radians), sn = sinf(radians);
    m->a = o.a * cs + o.c * sn;
    m->b = o.b * cs + o.d * sn;
    m->c = o.c * cs - o.a * sn;
    m->d = o.d * cs - o.b * sn;
}

void gfx_set_opacity(gfx_canvas *c, float opacity)
{
    struct gfx_state *s = gfx_top(c);
    s->opacity *= opacity >= 0 ? (opacity <= 1 ? opacity : 1) : 0;      /* NaN: 0 */
}

gfx_rect gfx_clip_bounds(const gfx_canvas *c) { return gfx_top(c)->clip; }

/* --- compositing ----------------------------------------------------------------- */
void gfx_blit_span(void *blit, int y, int x, int n, const uint8_t *cov, int alpha)
{
    struct gfx_blit *b = blit;
    const struct gfx_source *s = &b->src;
    uint32_t *d = b->dst->pixels + (size_t)y * (size_t)b->dst->stride + x;
    uint8_t tmp[256];
    uint32_t px[256];

    if (!b->mask && !s->shade) {
        uint32_t color = alpha < 255 ? gfx_px_scale(s->color, alpha) : s->color;
        if (cov) gfx_row_solid_cov(d, cov, n, color);
        else gfx_row_solid(d, n, color);
        return;
    }
    for (int off = 0; off < n; off += 256) {
        int m = GFX_MIN(256, n - off);
        const uint8_t *cv = cov ? cov + off : NULL;
        if (b->mask) {
            const uint8_t *mrow = b->mask->data + (size_t)(y - b->mask->r.y) * (size_t)b->mask->r.w
                                  + (x + off - b->mask->r.x);
            if (cv) {
                gfx_cov_mul(tmp, cv, mrow, m);
                cv = tmp;
            } else cv = mrow;
        }
        if (!s->shade) {
            uint32_t color = alpha < 255 ? gfx_px_scale(s->color, alpha) : s->color;
            if (cv) gfx_row_solid_cov(d + off, cv, m, color);
            else gfx_row_solid(d + off, m, color);
            continue;
        }
        int ga = alpha < 255 ? (int)gfx_div255((unsigned)(s->alpha * alpha)) : s->alpha;
        const uint32_t *pixels = px;
        if (!cv && ga == 255 && s->opaque) {
            s->shade(s->ctx, x + off, y, m, d + off);   /* straight into the target */
            continue;
        }
        if (s->row) pixels = s->row(s->ctx, x + off, y);
        else s->shade(s->ctx, x + off, y, m, px);
        if (cv) gfx_row_over_cov(d + off, pixels, cv, m, ga);
        else gfx_row_over_alpha(d + off, pixels, m, ga);
    }
}

void gfx_blit_clipped(struct gfx_blit *b, gfx_rect clip, int y, int x, int n,
                      const uint8_t *cov, int alpha)
{
    if (y < clip.y || y >= clip.y + clip.h || alpha <= 0) return;
    int x0 = GFX_MAX(x, clip.x), x1 = GFX_MIN(x + n, clip.x + clip.w);
    if (x1 > x0) gfx_blit_span(b, y, x0, x1 - x0, cov ? cov + (x0 - x) : NULL, alpha);
}

static int opacity_alpha(const gfx_canvas *c)
{
    float o = gfx_top(c)->opacity;
    return o >= 1 ? 255 : o > 0 ? gfx_iround(o * 255.0f) : 0;
}

/* Solid colour source with the canvas opacity; false if nothing would show. */
bool gfx_blit_init(struct gfx_blit *b, const gfx_canvas *c, gfx_color color)
{
    const struct gfx_state *s = gfx_top(c);
    int a = opacity_alpha(c);
    memset(b, 0, sizeof(*b));
    b->dst = c->target;
    b->mask = s->mask;
    b->src.color = gfx_px_scale(gfx_premultiply(color), a);
    b->src.alpha = 255;
    return b->src.color >> 24 != 0 && !gfx_rect_empty(s->clip);
}

static bool blit_source(struct gfx_blit *b, const gfx_canvas *c, const struct gfx_source *src)
{
    const struct gfx_state *s = gfx_top(c);
    b->dst = c->target;
    b->mask = s->mask;
    b->src = *src;
    if (gfx_rect_empty(s->clip)) return false;
    return src->shade ? src->alpha > 0 : src->color >> 24 != 0;
}

void gfx_fill_path_source(gfx_canvas *c, const gfx_path *p, const gfx_matrix *m,
                          const struct gfx_source *src, gfx_fill_rule rule)
{
    struct gfx_blit b;
    if (!p || p->failed || !blit_source(&b, c, src)) return;
    gfx_rect clip = gfx_rect_intersect(gfx_top(c)->clip, gfx_device_bounds(m, gfx_path_bounds(p)));
    gfx_rasterize(p, m, clip, rule, gfx_blit_span, &b);
}

/* --- rectangles ------------------------------------------------------------------- */
static inline bool on_grid(float v) { return fabsf(v - (float)gfx_iround(v)) < 1.0f / 512; }

/* Coverage of pixel i by the interval a..b. */
static inline int cover_1d(int i, float a, float b)
{
    float v = GFX_MIN(b, (float)(i + 1)) - GFX_MAX(a, (float)i);
    return v >= 1 ? 255 : v > 0 ? gfx_iround(v * 255.0f) : 0;
}

/* Device rectangle with fractional borders: partial rows and columns get
 * constant coverage, no path needed. */
static void rect_aa(struct gfx_blit *b, gfx_rect clip, float x0, float y0, float x1, float y1)
{
    float cx0 = (float)clip.x, cy0 = (float)clip.y;
    float cx1 = (float)(clip.x + clip.w), cy1 = (float)(clip.y + clip.h);
    if (!(x1 > cx0 && x0 < cx1 && y1 > cy0 && y0 < cy1)) return;
    /* outside the clip the exact position no longer matters */
    x0 = GFX_MAX(x0, cx0 - 2), y0 = GFX_MAX(y0, cy0 - 2);
    x1 = GFX_MIN(x1, cx1 + 2), y1 = GFX_MIN(y1, cy1 + 2);
    int ix0 = gfx_ifloor(x0), ix1 = gfx_iceil(x1), iy0 = gfx_ifloor(y0), iy1 = gfx_iceil(y1);
    int left = cover_1d(ix0, x0, x1), right = cover_1d(ix1 - 1, x0, x1);
    for (int y = GFX_MAX(iy0, clip.y); y < iy1 && y < clip.y + clip.h; y++) {
        int wy = cover_1d(y, y0, y1);
        if (!wy) continue;
        gfx_blit_clipped(b, clip, y, ix0, 1, NULL, (int)gfx_div255((unsigned)(left * wy)));
        if (ix1 - ix0 > 2) gfx_blit_clipped(b, clip, y, ix0 + 1, ix1 - ix0 - 2, NULL, wy);
        if (ix1 - ix0 > 1)
            gfx_blit_clipped(b, clip, y, ix1 - 1, 1, NULL, (int)gfx_div255((unsigned)(right * wy)));
    }
}

void gfx_fill_rect_source(gfx_canvas *c, gfx_rectf r, const struct gfx_source *src)
{
    const struct gfx_state *s = gfx_top(c);
    const gfx_matrix *m = &s->matrix;
    struct gfx_blit b;
    if (!(r.w > 0) || !(r.h > 0) || !blit_source(&b, c, src)) return;
    if (m->b == 0 && m->c == 0) {
        float x0 = m->a * r.x + m->e, x1 = m->a * (r.x + r.w) + m->e;
        float y0 = m->d * r.y + m->f, y1 = m->d * (r.y + r.h) + m->f;
        if (x0 > x1) { float t = x0; x0 = x1; x1 = t; }
        if (y0 > y1) { float t = y0; y0 = y1; y1 = t; }
        if (!(x0 > -1e9f && x1 < 1e9f && y0 > -1e9f && y1 < 1e9f)) return;
        if (!on_grid(x0) || !on_grid(x1) || !on_grid(y0) || !on_grid(y1)) {
            rect_aa(&b, s->clip, x0, y0, x1, y1);
            return;
        }
        /* The common case: whole pixels, straight to the row routines. */
        float cx1 = (float)(s->clip.x + s->clip.w), cy1 = (float)(s->clip.y + s->clip.h);
        int ix0 = gfx_iround(GFX_MAX(x0, (float)s->clip.x)), ix1 = gfx_iround(GFX_MIN(x1, cx1));
        int iy0 = gfx_iround(GFX_MAX(y0, (float)s->clip.y)), iy1 = gfx_iround(GFX_MIN(y1, cy1));
        for (int y = iy0; y < iy1 && ix1 > ix0; y++) gfx_blit_span(&b, y, ix0, ix1 - ix0, NULL, 255);
        return;
    }
    GFX_STACK_PATH(path, 6, 5);
    gfx_path_rect(&path, r);
    gfx_fill_path_source(c, &path, m, src, GFX_NONZERO);
}

static struct gfx_source solid_source(const gfx_canvas *c, gfx_color color)
{
    struct gfx_source s;
    memset(&s, 0, sizeof(s));
    s.color = gfx_px_scale(gfx_premultiply(color), opacity_alpha(c));
    s.alpha = 255;
    return s;
}

void gfx_fill_rect(gfx_canvas *c, gfx_rectf r, gfx_color color)
{
    struct gfx_source s = solid_source(c, color);
    gfx_fill_rect_source(c, r, &s);
}

void gfx_fill_rrect(gfx_canvas *c, gfx_rectf r, float radius, gfx_color color)
{
    struct gfx_source s = solid_source(c, color);
    if (!(r.w > 0) || !(r.h > 0)) return;
    if (!(radius > 0)) { gfx_fill_rect_source(c, r, &s); return; }
    GFX_STACK_PATH(path, 12, 20);
    gfx_path_rrect(&path, r, radius);
    gfx_fill_path_source(c, &path, &gfx_top(c)->matrix, &s, GFX_NONZERO);
}

/* A rounded rectangle wound the other way round, for use as a hole. */
static void rrect_hole(gfx_path *p, gfx_rectf r, float radius)
{
    float x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    float rad = GFX_MAX(GFX_MIN(radius, GFX_MIN(r.w, r.h) * 0.5f), 0.0f), k = rad * 0.4477152502f;
    gfx_path_move(p, x0 + rad, y0);
    if (rad > 0) gfx_path_cubic(p, x0 + k, y0, x0, y0 + k, x0, y0 + rad);
    gfx_path_line(p, x0, y1 - rad);
    if (rad > 0) gfx_path_cubic(p, x0, y1 - k, x0 + k, y1, x0 + rad, y1);
    gfx_path_line(p, x1 - rad, y1);
    if (rad > 0) gfx_path_cubic(p, x1 - k, y1, x1, y1 - k, x1, y1 - rad);
    gfx_path_line(p, x1, y0 + rad);
    if (rad > 0) gfx_path_cubic(p, x1, y0 + k, x1 - k, y0, x1 - rad, y0);
    gfx_path_close(p);
}

/* The stroke is centred on the outline of r, like a path stroke: a crisp one
 * pixel border needs r on half pixels.  Drawn as the outer rounded rectangle
 * with the inner one as a hole, which is exact and needs no stroker.  The
 * hole runs the other way round on purpose: coverage is accumulated per
 * pixel, and only opposite edges cancel correctly when both borders of a
 * thin ring fall into the same pixel. */
void gfx_stroke_rrect(gfx_canvas *c, gfx_rectf r, float radius, float width, gfx_color color)
{
    struct gfx_source s = solid_source(c, color);
    float h = width * 0.5f;
    if (!(width > 0) || !(r.w >= 0) || !(r.h >= 0)) return;
    GFX_STACK_PATH(path, 24, 40);
    float rad = GFX_MAX(GFX_MIN(radius, GFX_MIN(r.w, r.h) * 0.5f), 0.0f);
    gfx_path_rrect(&path, gfx_rectf_make(r.x - h, r.y - h, r.w + width, r.h + width),
                   rad > 0 ? rad + h : 0);
    if (r.w > width && r.h > width)
        rrect_hole(&path, gfx_rectf_make(r.x + h, r.y + h, r.w - width, r.h - width), rad - h);
    gfx_fill_path_source(c, &path, &gfx_top(c)->matrix, &s, GFX_NONZERO);
}

void gfx_fill_circle(gfx_canvas *c, float cx, float cy, float r, gfx_color color)
{
    struct gfx_source s = solid_source(c, color);
    if (!(r > 0)) return;
    GFX_STACK_PATH(path, 8, 14);
    gfx_path_ellipse(&path, gfx_rectf_make(cx - r, cy - r, 2 * r, 2 * r));
    gfx_fill_path_source(c, &path, &gfx_top(c)->matrix, &s, GFX_NONZERO);
}

void gfx_line(gfx_canvas *c, float x0, float y0, float x1, float y1, float width, gfx_color color)
{
    struct gfx_source s = solid_source(c, color);
    float h = width * 0.5f, dx = x1 - x0, dy = y1 - y0;
    if (!(width > 0)) return;
    /* Axis-parallel lines are rectangles and take the fast path. */
    if (dy == 0) {
        gfx_fill_rect_source(c, gfx_rectf_make(GFX_MIN(x0, x1), y0 - h, fabsf(dx), width), &s);
        return;
    }
    if (dx == 0) {
        gfx_fill_rect_source(c, gfx_rectf_make(x0 - h, GFX_MIN(y0, y1), width, fabsf(dy)), &s);
        return;
    }
    float len = gfx_sqrt(dx * dx + dy * dy);
    if (!(len > 0) || !gfx_finite(len)) return;
    float nx = dy / len * h, ny = -dx / len * h;
    GFX_STACK_PATH(path, 6, 5);
    gfx_path_move(&path, x0 + nx, y0 + ny);
    gfx_path_line(&path, x1 + nx, y1 + ny);
    gfx_path_line(&path, x1 - nx, y1 - ny);
    gfx_path_line(&path, x0 - nx, y0 - ny);
    gfx_path_close(&path);
    gfx_fill_path_source(c, &path, &gfx_top(c)->matrix, &s, GFX_NONZERO);
}

/* --- paints ------------------------------------------------------------------------- */
gfx_paint gfx_paint_color(gfx_color color)
{
    gfx_paint p;
    memset(&p, 0, sizeof(p));
    p.kind = GFX_PAINT_COLOR;
    p.color = color;
    return p;
}

gfx_paint gfx_paint_linear(float x0, float y0, gfx_color c0, float x1, float y1, gfx_color c1)
{
    gfx_paint p = gfx_paint_color(c1);
    p.kind = GFX_PAINT_LINEAR;
    p.from.x = x0, p.from.y = y0;
    p.to.x = x1, p.to.y = y1;
    p.nstops = 2;
    p.stops[0].offset = 0, p.stops[0].color = c0;
    p.stops[1].offset = 1, p.stops[1].color = c1;
    return p;
}

gfx_paint gfx_paint_radial(float cx, float cy, float radius, gfx_color inner, gfx_color outer)
{
    gfx_paint p = gfx_paint_linear(cx, cy, inner, cx + radius, cy, outer);
    p.kind = GFX_PAINT_RADIAL;
    return p;
}

/* Fills `src` for a paint; the gradient storage must outlive the drawing. */
static void paint_source(const gfx_canvas *c, const gfx_paint *paint, struct gfx_gradient *g,
                         struct gfx_source *src)
{
    const gfx_matrix *m = &gfx_top(c)->matrix;
    int n = paint->kind == GFX_PAINT_COLOR ? 0 : GFX_CLAMP(paint->nstops, 0, GFX_COUNT(paint->stops));
    bool ok = false;
    if (n >= 2 && paint->kind == GFX_PAINT_LINEAR)
        ok = gfx_gradient_linear(g, m, paint->from, paint->to);
    else if (n >= 2 && paint->kind == GFX_PAINT_RADIAL) {
        float dx = paint->to.x - paint->from.x, dy = paint->to.y - paint->from.y;
        ok = gfx_gradient_radial(g, m, paint->from, gfx_sqrt(dx * dx + dy * dy), paint->from);
    }
    if (!ok) {
        /* no stops: the plain colour; a degenerate gradient: its last stop */
        *src = solid_source(c, n ? paint->stops[n - 1].color : paint->color);
        return;
    }
    gfx_gradient_stops(g, paint->stops, n);
    memset(src, 0, sizeof(*src));
    src->shade = gfx_gradient_shade;
    src->ctx = g;
    src->alpha = opacity_alpha(c);
    src->opaque = g->opaque;
}

void gfx_fill_path(gfx_canvas *c, const gfx_path *p, const gfx_paint *paint, gfx_fill_rule rule)
{
    struct gfx_gradient g;
    struct gfx_source src;
    if (!p || !paint) return;
    paint_source(c, paint, &g, &src);
    gfx_fill_path_source(c, p, &gfx_top(c)->matrix, &src, rule);
}

void gfx_stroke_path(gfx_canvas *c, const gfx_path *p, const gfx_paint *paint,
                     float width, gfx_cap cap, gfx_join join)
{
    const gfx_matrix *m = &gfx_top(c)->matrix;
    struct gfx_gradient g;
    struct gfx_source src;
    struct gfx_path outline;
    if (!p || !paint || !(width > 0)) return;
    memset(&outline, 0, sizeof(outline));
    float det = m->a * m->d - m->b * m->c;
    gfx_stroke_outline(p, &outline, width, cap, join, 4, gfx_sqrt(fabsf(det)));
    paint_source(c, paint, &g, &src);
    gfx_fill_path_source(c, &outline, m, &src, GFX_NONZERO);
    gfx_path_free_data(&outline);
}

/* --- clipping -------------------------------------------------------------------------- */
static void mask_span(void *ctx, int y, int x, int n, const uint8_t *cov, int alpha)
{
    struct gfx_mask *m = ctx;
    uint8_t *d = m->data + (size_t)(y - m->r.y) * (size_t)m->r.w + (x - m->r.x);
    if (cov) memcpy(d, cov, (size_t)n);
    else memset(d, alpha, (size_t)n);
}

/* A clip that cannot be built (no memory) clips everything: drawing too much
 * would be the visible failure. */
void gfx_clip_path(gfx_canvas *c, const gfx_path *p)
{
    struct gfx_state *s = gfx_top(c);
    gfx_rect r = {0, 0, 0, 0};
    struct gfx_mask *mask = NULL;
    if (p && !p->failed)
        r = gfx_rect_intersect(s->clip, gfx_device_bounds(&s->matrix, gfx_path_bounds(p)));
    if (!gfx_rect_empty(r)) mask = malloc(sizeof(*mask) + (size_t)r.w * (size_t)r.h);
    if (mask) {
        mask->refs = 1;
        mask->r = r;
        memset(mask->data, 0, (size_t)r.w * (size_t)r.h);
        if (!gfx_rasterize(p, &s->matrix, r, GFX_NONZERO, mask_span, mask)) {
            free(mask);
            mask = NULL;
        }
    }
    if (mask && s->mask)
        for (int y = 0; y < r.h; y++) {
            uint8_t *row = mask->data + (size_t)y * (size_t)r.w;
            gfx_cov_mul(row, row, s->mask->data + (size_t)(r.y + y - s->mask->r.y)
                        * (size_t)s->mask->r.w + (r.x - s->mask->r.x), r.w);
        }
    if (c->depth < GFX_STATE_MAX || !mask) {
        mask_release(s->mask);
        s->mask = mask;
        s->clip = mask ? r : gfx_rect_make(0, 0, 0, 0);
    } else {
        /* Too deep to remember what to restore: at least clip to the box. */
        free(mask);
        s->clip = r;
    }
}

void gfx_clip_rect(gfx_canvas *c, gfx_rectf r)
{
    struct gfx_state *s = gfx_top(c);
    const gfx_matrix *m = &s->matrix;
    if (!(r.w > 0) || !(r.h > 0)) {
        s->clip = gfx_rect_make(0, 0, 0, 0);
        return;
    }
    if (m->b == 0 && m->c == 0) {
        float x0 = m->a * r.x + m->e, x1 = m->a * (r.x + r.w) + m->e;
        float y0 = m->d * r.y + m->f, y1 = m->d * (r.y + r.h) + m->f;
        if (x0 > x1) { float t = x0; x0 = x1; x1 = t; }
        if (y0 > y1) { float t = y0; y0 = y1; y1 = t; }
        /* the range test also keeps NaN away from the integer conversions */
        if (x0 > -1e9f && x1 < 1e9f && y0 > -1e9f && y1 < 1e9f
            && on_grid(x0) && on_grid(x1) && on_grid(y0) && on_grid(y1)) {
            x0 = GFX_MAX(x0, -1e6f), y0 = GFX_MAX(y0, -1e6f);
            x1 = GFX_MIN(x1, 1e6f), y1 = GFX_MIN(y1, 1e6f);
            int ix = gfx_iround(x0), iy = gfx_iround(y0);
            s->clip = gfx_rect_intersect(s->clip, gfx_rect_make(ix, iy, gfx_iround(x1) - ix,
                                                                 gfx_iround(y1) - iy));
            return;
        }
    }
    GFX_STACK_PATH(path, 6, 5);
    gfx_path_rect(&path, r);
    gfx_clip_path(c, &path);
}

void gfx_clip_rrect(gfx_canvas *c, gfx_rectf r, float radius)
{
    if (!(radius > 0)) { gfx_clip_rect(c, r); return; }
    GFX_STACK_PATH(path, 12, 20);
    gfx_path_rrect(&path, r, radius);
    gfx_clip_path(c, &path);
}
