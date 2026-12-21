/* Soft shadows of rounded rectangles.
 *
 * The blurred shape only varies near its border, so one small mask per
 * (radius, blur, hollow) is cached and drawn as nine slices: corners as they
 * are, edges and centre stretched from one row or column.  Positions are
 * snapped to whole pixels, which is invisible on something this soft.
 * The cache is process-wide and not locked: draw from one thread. */
#include "internal.h"

#define SHADOW_SLOTS 8
#define SHADOW_MAX_TILE 1024

struct tile {
    int radius_q, blur_q;       /* quarter pixels */
    bool hollow;
    int size, edge, corner;     /* tile size, blur reach, corner block */
    uint8_t *data;
    unsigned used;
};
static struct tile cache[SHADOW_SLOTS];
static unsigned clock_now;

struct alpha_target { uint8_t *data; int w; };
static void alpha_span(void *ctx, int y, int x, int n, const uint8_t *cov, int alpha)
{
    struct alpha_target *t = ctx;
    uint8_t *d = t->data + (size_t)y * (size_t)t->w + x;
    if (cov) memcpy(d, cov, (size_t)n);
    else memset(d, alpha, (size_t)n);
}

/* How far three box passes spread a pixel. */
static int blur_reach(float sigma)
{
    int boxes[3];
    gfx_blur_boxes(sigma, boxes);
    return boxes[0] / 2 + boxes[1] / 2 + boxes[2] / 2;
}

/* Blurred rounded rectangle of w x h inside a (w + 2 edge) x (h + 2 edge) mask. */
static uint8_t *render(int w, int h, float radius, float sigma, int edge, bool hollow)
{
    int tw = w + 2 * edge, th = h + 2 * edge;
    size_t bytes = (size_t)tw * (size_t)th;
    uint8_t *data = malloc(bytes), *shape = hollow ? malloc(bytes) : NULL;
    struct alpha_target target = {data, tw};
    if (!data || (hollow && !shape)) {
        free(data);
        free(shape);
        return NULL;
    }
    memset(data, 0, bytes);
    GFX_STACK_PATH(path, 12, 20);
    gfx_path_rrect(&path, gfx_rectf_make((float)edge, (float)edge, (float)w, (float)h), radius);
    gfx_rasterize(&path, NULL, gfx_rect_make(0, 0, tw, th), GFX_NONZERO, alpha_span, &target);
    if (shape) memcpy(shape, data, bytes);
    gfx_blur_alpha(data, tw, th, sigma);
    if (shape) {
        for (size_t i = 0; i < bytes; i++)
            data[i] = (uint8_t)gfx_div255((unsigned)data[i] * (255u - shape[i]));
        free(shape);
    }
    return data;
}

static struct tile *lookup(int radius_q, int blur_q, bool hollow)
{
    struct tile *t = &cache[0];
    for (int i = 0; i < SHADOW_SLOTS; i++) {
        struct tile *c = &cache[i];
        if (c->data && c->radius_q == radius_q && c->blur_q == blur_q && c->hollow == hollow) {
            c->used = ++clock_now;
            return c;
        }
        if (!c->data || (t->data && c->used < t->used)) t = c;
    }
    float radius = (float)radius_q * 0.25f, sigma = (float)blur_q * 0.125f;
    int edge = blur_reach(sigma), corner = gfx_iceil(radius) + edge;
    int size = 2 * (edge + corner) + 1;
    if (size > SHADOW_MAX_TILE) return NULL;
    uint8_t *data = render(size - 2 * edge, size - 2 * edge, radius, sigma, edge, hollow);
    if (!data) return NULL;
    free(t->data);
    t->data = data;
    t->radius_q = radius_q;
    t->blur_q = blur_q;
    t->hollow = hollow;
    t->size = size;
    t->edge = edge;
    t->corner = corner;
    t->used = ++clock_now;
    return t;
}

void gfx_shadow(gfx_canvas *c, gfx_rectf r, float radius, float blur, gfx_color color, bool hollow)
{
    const struct gfx_state *st = gfx_top(c);
    const gfx_matrix *m = &st->matrix;
    struct gfx_blit b;
    if (!(r.w > 0) || !(r.h > 0) || !gfx_blit_init(&b, c, color)) return;
    if (!gfx_finite(radius) || !(radius > 0)) radius = 0;
    if (!gfx_finite(blur) || !(blur > 0)) blur = 0;
    float scale = gfx_sqrt(fabsf(m->a * m->d - m->b * m->c));
    if (!(scale > 0) || !gfx_finite(scale)) return;
    /* device rectangle on whole pixels (the bounding box under rotation) */
    float px[4] = {r.x, r.x + r.w, r.x, r.x + r.w}, py[4] = {r.y, r.y, r.y + r.h, r.y + r.h};
    float fx0 = 1e30f, fy0 = 1e30f, fx1 = -1e30f, fy1 = -1e30f;
    for (int i = 0; i < 4; i++) {
        float x = m->a * px[i] + m->c * py[i] + m->e, y = m->b * px[i] + m->d * py[i] + m->f;
        fx0 = GFX_MIN(fx0, x), fx1 = GFX_MAX(fx1, x);
        fy0 = GFX_MIN(fy0, y), fy1 = GFX_MAX(fy1, y);
    }
    if (!(fx0 > -1e6f && fx1 < 1e6f && fy0 > -1e6f && fy1 < 1e6f)) return;
    int x0 = gfx_iround(fx0), y0 = gfx_iround(fy0), x1 = gfx_iround(fx1), y1 = gfx_iround(fy1);
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0) return;
    float rad = GFX_CLAMP(radius * scale, 0.0f, (float)GFX_MIN(w, h) * 0.5f);
    float dblur = GFX_CLAMP(blur * scale, 0.0f, 500.0f);
    int radius_q = gfx_iround(rad * 4), blur_q = gfx_iround(dblur * 4);
    float sigma = (float)blur_q * 0.125f;       /* sigma = blur / 2, as in CSS */
    int edge = blur_reach(sigma);
    gfx_rect clip = gfx_rect_intersect(st->clip, gfx_rect_make(x0 - edge, y0 - edge, w + 2 * edge,
                                                               h + 2 * edge));
    if (gfx_rect_empty(clip)) return;

    struct tile *t = NULL;
    int corner = gfx_iceil((float)radius_q * 0.25f) + edge;
    if (w >= 2 * corner + 1 && h >= 2 * corner + 1) t = lookup(radius_q, blur_q, hollow);
    if (!t) {
        /* Too small for nine slices (or no memory for the cache): render it
         * at its real size, if that is reasonable. */
        if ((int64_t)(w + 2 * edge) * (h + 2 * edge) > (1 << 24)) return;
        uint8_t *data = render(w, h, (float)radius_q * 0.25f, sigma, edge, hollow);
        if (!data) return;
        int tw = w + 2 * edge;
        for (int y = clip.y; y < clip.y + clip.h; y++)
            gfx_blit_clipped(&b, clip, y, x0 - edge, tw, data + (size_t)(y - (y0 - edge)) * (size_t)tw, 255);
        free(data);
        return;
    }
    int block = t->edge + t->corner, mid = block;       /* index of the stretch row/column */
    for (int y = clip.y; y < clip.y + clip.h; y++) {
        int ty = y < y0 + t->corner ? y - (y0 - t->edge)
               : y >= y1 - t->corner ? t->size - (y1 + t->edge - y) : mid;
        const uint8_t *row = t->data + (size_t)ty * (size_t)t->size;
        gfx_blit_clipped(&b, clip, y, x0 - t->edge, block, row, 255);
        if (row[mid]) gfx_blit_clipped(&b, clip, y, x0 + t->corner, w - 2 * t->corner, NULL, row[mid]);
        gfx_blit_clipped(&b, clip, y, x1 - t->corner, block, row + mid + 1, 255);
    }
}
