/* Linear and radial gradients.
 *
 * Colours come from a table of premultiplied 8.8 fixed point values.  The
 * fraction is resolved with an ordered dither, so a gradient that changes by a
 * few levels over hundreds of pixels shows no bands, while flat parts and the
 * exact stop colours are untouched (floor(v + d) with 0 <= d < 1). */
#include "internal.h"

/* 16 x 16 Bayer matrix, every value 0..255 once. */
const uint8_t gfx_dither[16][16] = {
    {  0, 128,  32, 160,   8, 136,  40, 168,   2, 130,  34, 162,  10, 138,  42, 170},
    {192,  64, 224,  96, 200,  72, 232, 104, 194,  66, 226,  98, 202,  74, 234, 106},
    { 48, 176,  16, 144,  56, 184,  24, 152,  50, 178,  18, 146,  58, 186,  26, 154},
    {240, 112, 208,  80, 248, 120, 216,  88, 242, 114, 210,  82, 250, 122, 218,  90},
    { 12, 140,  44, 172,   4, 132,  36, 164,  14, 142,  46, 174,   6, 134,  38, 166},
    {204,  76, 236, 108, 196,  68, 228, 100, 206,  78, 238, 110, 198,  70, 230, 102},
    { 60, 188,  28, 156,  52, 180,  20, 148,  62, 190,  30, 158,  54, 182,  22, 150},
    {252, 124, 220,  92, 244, 116, 212,  84, 254, 126, 222,  94, 246, 118, 214,  86},
    {  3, 131,  35, 163,  11, 139,  43, 171,   1, 129,  33, 161,   9, 137,  41, 169},
    {195,  67, 227,  99, 203,  75, 235, 107, 193,  65, 225,  97, 201,  73, 233, 105},
    { 51, 179,  19, 147,  59, 187,  27, 155,  49, 177,  17, 145,  57, 185,  25, 153},
    {243, 115, 211,  83, 251, 123, 219,  91, 241, 113, 209,  81, 249, 121, 217,  89},
    { 15, 143,  47, 175,   7, 135,  39, 167,  13, 141,  45, 173,   5, 133,  37, 165},
    {207,  79, 239, 111, 199,  71, 231, 103, 205,  77, 237, 109, 197,  69, 229, 101},
    { 63, 191,  31, 159,  55, 183,  23, 151,  61, 189,  29, 157,  53, 181,  21, 149},
    {255, 127, 223,  95, 247, 119, 215,  87, 253, 125, 221,  93, 245, 117, 213,  85},
};

static inline float stop_offset(const gfx_stop *s, float floor)
{
    float o = s->offset;
    return o >= floor ? (o <= 1 ? o : 1) : floor;       /* monotonic; NaN -> floor */
}

void gfx_gradient_stops(struct gfx_gradient *g, const gfx_stop *stops, int n)
{
    g->opaque = true;
    for (int i = 0; i < n; i++)
        if (stops[i].color >> 24 != 255) g->opaque = false;
    int k = 0;
    float first = stop_offset(&stops[0], 0), lo = first;
    float hi = n > 1 ? stop_offset(&stops[1], lo) : lo;
    uint32_t a = gfx_premultiply(stops[0].color);
    uint32_t b = n > 1 ? gfx_premultiply(stops[1].color) : a;
    for (int i = 0; i < GFX_GRADIENT_SIZE; i++) {
        float t = (float)i / (GFX_GRADIENT_SIZE - 1);
        while (k + 1 < n && hi <= t) {
            k++;
            lo = hi;
            a = b;
            if (k + 1 < n) {
                hi = stop_offset(&stops[k + 1], lo);
                b = gfx_premultiply(stops[k + 1].color);
            }
        }
        int w = 0;
        if (k + 1 < n && t > lo && hi > lo) w = gfx_iround((t - lo) / (hi - lo) * 256.0f);
        for (int ch = 0; ch < 4; ch++) {
            int ca = (int)(a >> (8 * ch) & 255), cb = (int)(b >> (8 * ch) & 255);
            g->table[i][ch] = (uint16_t)(ca * 256 + (cb - ca) * w);
        }
    }
}

bool gfx_gradient_linear(struct gfx_gradient *g, const gfx_matrix *m, gfx_point from, gfx_point to)
{
    gfx_matrix inv;
    float dx = to.x - from.x, dy = to.y - from.y, len2 = dx * dx + dy * dy;
    if (!(len2 > 1e-12f) || !gfx_finite(len2) || !gfx_matrix_invert(m, &inv)) return false;
    memset(&g->inv, 0, sizeof(g->inv));
    g->inv.a = (dx * inv.a + dy * inv.b) / len2;
    g->inv.c = (dx * inv.c + dy * inv.d) / len2;
    g->inv.e = (dx * (inv.e - from.x) + dy * (inv.f - from.y)) / len2;
    g->radial = false;
    g->spread = GFX_SPREAD_PAD;
    g->fx = 0;
    return gfx_finite(g->inv.a + g->inv.c + g->inv.e);
}

bool gfx_gradient_radial(struct gfx_gradient *g, const gfx_matrix *m, gfx_point centre,
                         float radius, gfx_point focus)
{
    gfx_matrix inv;
    if (!(radius > 1e-6f) || !gfx_finite(radius) || !gfx_matrix_invert(m, &inv)) return false;
    float k = 1 / radius, fx = (focus.x - centre.x) * k, fy = (focus.y - centre.y) * k;
    float flen = gfx_sqrt(fx * fx + fy * fy), cs = 1, sn = 0;
    /* unit circle space, turned so that the focus lies on the positive x axis */
    if (flen > 1e-4f && gfx_finite(flen)) cs = fx / flen, sn = fy / flen;
    else flen = 0;
    float a = inv.a * k, b = inv.b * k, c = inv.c * k, d = inv.d * k;
    float e = (inv.e - centre.x) * k, f = (inv.f - centre.y) * k;
    g->inv.a = a * cs + b * sn, g->inv.b = b * cs - a * sn;
    g->inv.c = c * cs + d * sn, g->inv.d = d * cs - c * sn;
    g->inv.e = e * cs + f * sn, g->inv.f = f * cs - e * sn;
    g->radial = true;
    g->spread = GFX_SPREAD_PAD;
    g->fx = GFX_MIN(flen, 0.99f);
    return gfx_finite(g->inv.a + g->inv.b + g->inv.c + g->inv.d + g->inv.e + g->inv.f);
}

static inline int spread_index(const struct gfx_gradient *g, float t)
{
    if (!(t > 0)) return 0;                             /* also NaN */
    if (g->spread != GFX_SPREAD_PAD && t < 1e6f) {
        float whole = (float)(int)t;
        float f = t - whole;
        t = g->spread == GFX_SPREAD_REFLECT && ((int)whole & 1) ? 1 - f : f;
    }
    return t >= 1 ? GFX_GRADIENT_SIZE - 1 : (int)(t * (GFX_GRADIENT_SIZE - 1) + 0.5f);
}

static inline uint32_t resolve(const uint16_t *e, unsigned d)
{
#ifdef GFX_SSE2
    __m128i v = _mm_loadl_epi64((const __m128i *)e);
    v = _mm_srli_epi16(_mm_add_epi16(v, _mm_shufflelo_epi16(_mm_cvtsi32_si128((int)d), 0)), 8);
    return (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(v, v));
#else
    return (e[0] + d) >> 8 | ((e[1] + d) >> 8) << 8 | ((e[2] + d) >> 8) << 16
         | ((e[3] + d) >> 8) << 24;
#endif
}

void gfx_gradient_shade(const void *gradient, int x, int y, int n, uint32_t *out)
{
    const struct gfx_gradient *g = gradient;
    const uint8_t *dither = gfx_dither[y & 15];
    float px = (float)x + 0.5f, py = (float)y + 0.5f;

    if (g->radial) {
        float ux = g->inv.a * px + g->inv.c * py + g->inv.e;
        float uy = g->inv.b * px + g->inv.d * py + g->inv.f;
        float fx = g->fx, k = 1 / (1 - fx * fx);
        for (int i = 0; i < n; i++, ux += g->inv.a, uy += g->inv.b) {
            float t;
            if (fx == 0) t = gfx_sqrt(ux * ux + uy * uy);
            else {
                float dx = ux - fx, df = dx * fx;
                t = (df + gfx_sqrt(df * df + (1 - fx * fx) * (dx * dx + uy * uy))) * k;
            }
            out[i] = resolve(g->table[spread_index(g, t)], dither[(x + i) & 15]);
        }
        return;
    }
    /* Linear: the table index advances by a constant, in 16.16 fixed point.
     * Rows are at most a few hundred pixels per call, so the float setup error
     * does not accumulate visibly. */
    double scale = (double)(GFX_GRADIENT_SIZE - 1) * 65536.0;
    double t0 = ((double)g->inv.a * px + (double)g->inv.c * py + g->inv.e) * scale + 32768.0;
    double dt = (double)g->inv.a * scale, t1 = t0 + dt * (n - 1);
    if (g->spread != GFX_SPREAD_PAD || !(t0 > -2e9 && t0 < 2e9 && t1 > -2e9 && t1 < 2e9
                                         && dt > -2e9 && dt < 2e9)) {
        float t = g->inv.a * px + g->inv.c * py + g->inv.e;
        for (int i = 0; i < n; i++, t += g->inv.a)
            out[i] = resolve(g->table[spread_index(g, t)], dither[(x + i) & 15]);
        return;
    }
    int32_t ti = (int32_t)t0, step = (int32_t)dt;
    /* A vertical gradient has one colour table entry per scan line.
     * Preserve the exact ordered dither, including the clip's x phase. */
    if (!step && n > 16) {
        int idx = GFX_MIN(GFX_MAX(ti >> 16, 0), GFX_GRADIENT_SIZE - 1);
        const uint16_t *entry = g->table[idx];
        for (int i = 0; i < 16; i++)
            out[i] = resolve(entry, dither[(x + i) & 15]);
        for (int used = 16; used < n;) {
            int count = GFX_MIN(used, n - used);
            memcpy(out + used, out, (size_t)count * sizeof(*out));
            used += count;
        }
        return;
    }
    for (int i = 0; i < n; i++, ti = (int32_t)((uint32_t)ti + (uint32_t)step)) {
        int idx = ti >> 16;
        idx = idx < 0 ? 0 : idx > GFX_GRADIENT_SIZE - 1 ? GFX_GRADIENT_SIZE - 1 : idx;
        out[i] = resolve(g->table[idx], dither[(x + i) & 15]);
    }
}
