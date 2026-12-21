/* libgfx internals shared between the source files. */
#ifndef GFX_INTERNAL_H
#define GFX_INTERNAL_H

#include <gfx/gfx.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SSE2__) && !defined(GFX_NO_SIMD)
#include <emmintrin.h>
#define GFX_SSE2 1
#endif

#define GFX_MIN(a, b) ((a) < (b) ? (a) : (b))
#define GFX_MAX(a, b) ((a) > (b) ? (a) : (b))
#define GFX_CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define GFX_PI 3.14159265358979323846f
#define GFX_COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* Exact x / 255 with rounding for 0 <= x <= 255 * 255. */
static inline unsigned gfx_div255(unsigned x)
{
    x += 128;
    return (x + (x >> 8)) >> 8;
}
/* floorf() and friends without relying on libm for the hot paths. */
static inline int gfx_ifloor(float v)
{
    int i = (int)v;
    return i - (v < (float)i);
}
static inline int gfx_iceil(float v)
{
    int i = (int)v;
    return i + (v > (float)i);
}
static inline int gfx_iround(float v) { return gfx_ifloor(v + 0.5f); }
static inline bool gfx_finite(float v) { return v > -1e30f && v < 1e30f; }

#ifdef GFX_SSE2
static inline __m128i gfx_div255_epi16(__m128i x)
{
    x = _mm_add_epi16(x, _mm_set1_epi16(128));
    return _mm_srli_epi16(_mm_add_epi16(x, _mm_srli_epi16(x, 8)), 8);
}
/* The alpha lane of each of two unpacked pixels copied to its four lanes. */
static inline __m128i gfx_spread_alpha(__m128i px16)
{
    return _mm_shufflehi_epi16(_mm_shufflelo_epi16(px16, 0xff), 0xff);
}
/* Low 32 bits of a * b per lane (SSE2 has no pmulld). */
static inline __m128i gfx_mullo_epi32(__m128i a, __m128i b)
{
    __m128i even = _mm_mul_epu32(a, b);
    __m128i odd = _mm_mul_epu32(_mm_srli_si128(a, 4), _mm_srli_si128(b, 4));
    return _mm_unpacklo_epi32(_mm_shuffle_epi32(even, 0x08), _mm_shuffle_epi32(odd, 0x08));
}
#endif

/* --- pixel rows (pixel.c): premultiplied "over" in every flavour ------------ */
void gfx_row_fill(uint32_t *d, int n, uint32_t px);
void gfx_row_copy_opaque(uint32_t *d, const uint32_t *s, int n);   /* forces alpha */
void gfx_row_over(uint32_t *d, const uint32_t *s, int n);
void gfx_row_over_alpha(uint32_t *d, const uint32_t *s, int n, int alpha);
void gfx_row_over_cov(uint32_t *d, const uint32_t *s, const uint8_t *cov, int n, int alpha);
void gfx_row_solid(uint32_t *d, int n, uint32_t premul);
void gfx_row_solid_cov(uint32_t *d, const uint8_t *cov, int n, uint32_t premul);
void gfx_cov_mul(uint8_t *out, const uint8_t *a, const uint8_t *b, int n);
void gfx_cov_scale(uint8_t *out, const uint8_t *a, int n, int alpha);
uint32_t gfx_px_scale(uint32_t premul, int alpha);                 /* all channels */

/* --- paths (path.c) --------------------------------------------------------- */
enum { GFX_CMD_MOVE, GFX_CMD_LINE, GFX_CMD_QUAD, GFX_CMD_CUBIC, GFX_CMD_CLOSE };
struct gfx_path {
    uint8_t *cmds;
    float *pts;                 /* x,y pairs */
    int ncmds, cmd_cap, npts, pts_cap;      /* npts counts floats */
    bool fixed;                 /* storage belongs to the caller, cannot grow */
    bool failed;                /* out of memory or NaN: the path is unusable */
    float sx, sy, x, y;         /* subpath start and current point */
    bool open;                  /* a subpath has been started */
};
/* A path on the stack for small shapes, so common calls never allocate. */
#define GFX_STACK_PATH(name, ncmd, npt) \
    uint8_t name##_cmds[ncmd]; float name##_pts[(npt) * 2]; \
    struct gfx_path name = { name##_cmds, name##_pts, 0, ncmd, 0, (npt) * 2, true, \
                             false, 0, 0, 0, 0, false }
void gfx_path_free_data(gfx_path *p);
/* Walks the path as polylines after applying m (NULL: identity); curves are
 * split so that they stay within `tolerance` of the true curve. */
struct gfx_sink {
    void (*move)(void *ctx, float x, float y);
    void (*line)(void *ctx, float x, float y);
    void (*close)(void *ctx);
    void *ctx;
};
void gfx_path_walk(const gfx_path *p, const gfx_matrix *m, float tolerance,
                   const struct gfx_sink *sink);
/* Outline of the stroke of `p` appended to `out` (fill it with GFX_NONZERO).
 * `scale` is the device scale, used for curve accuracy only. */
void gfx_stroke_outline(const gfx_path *p, gfx_path *out, float width, gfx_cap cap,
                        gfx_join join, float miter_limit, float scale);
/* Path data and numbers from text that is not NUL terminated. */
bool gfx_path_svg_n(gfx_path *p, const char *d, size_t len);
bool gfx_parse_number(const char **s, const char *end, float *out);
void gfx_path_arc_to(gfx_path *p, float rx, float ry, float rotation, bool large, bool sweep,
                     float x, float y);                             /* SVG "A" */

/* --- rasteriser (raster.c) -------------------------------------------------- */
/* A run of pixels in row y: cov == NULL means the constant `alpha`. */
typedef void (*gfx_span_fn)(void *ctx, int y, int x, int n, const uint8_t *cov, int alpha);
/* Exact area coverage of the path inside `clip`; false when out of memory. */
bool gfx_rasterize(const gfx_path *p, const gfx_matrix *m, gfx_rect clip, gfx_fill_rule rule,
                   gfx_span_fn span, void *ctx);

/* --- compositing (canvas.c) ------------------------------------------------- */
struct gfx_mask {
    int refs;
    gfx_rect r;                 /* covered device rectangle */
    uint8_t data[];             /* r.w * r.h coverage */
};
typedef void (*gfx_shade_fn)(const void *ctx, int x, int y, int n, uint32_t *out);
typedef const uint32_t *(*gfx_row_fn)(const void *ctx, int x, int y);
struct gfx_source {
    uint32_t color;             /* premultiplied, opacity applied (shade == NULL) */
    gfx_shade_fn shade;         /* premultiplied pixels for a run */
    gfx_row_fn row;             /* optional: the pixels exist already, no copy */
    const void *ctx;
    int alpha;                  /* 0..255 applied to shaded pixels */
    bool opaque;                /* the shader only produces alpha 255 */
};
struct gfx_blit {
    gfx_surface *dst;
    const struct gfx_mask *mask;
    struct gfx_source src;
};
void gfx_blit_span(void *blit, int y, int x, int n, const uint8_t *cov, int alpha);
bool gfx_blit_init(struct gfx_blit *b, const gfx_canvas *c, gfx_color color);
void gfx_fill_path_source(gfx_canvas *c, const gfx_path *p, const gfx_matrix *m,
                          const struct gfx_source *src, gfx_fill_rule rule);
/* Spans from the rasteriser are inside the clip; this one clips first. */
void gfx_blit_clipped(struct gfx_blit *b, gfx_rect clip, int y, int x, int n,
                      const uint8_t *cov, int alpha);
void gfx_fill_rect_source(gfx_canvas *c, gfx_rectf r, const struct gfx_source *src);
gfx_rect gfx_device_bounds(const gfx_matrix *m, gfx_rectf r);
/* Saves beyond GFX_STATE_MAX share the last slot, so restores stay balanced. */
static inline struct gfx_state *gfx_top(const gfx_canvas *c)
{
    int d = c->depth < GFX_STATE_MAX ? c->depth : GFX_STATE_MAX - 1;
    return (struct gfx_state *)&c->state[d < 0 ? 0 : d];
}
static inline float gfx_sqrt(float v)
{
#ifdef GFX_SSE2
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(v)));
#else
    return sqrtf(v);
#endif
}
bool gfx_matrix_invert(const gfx_matrix *m, gfx_matrix *out);
gfx_matrix gfx_matrix_multiply(const gfx_matrix *a, const gfx_matrix *b);  /* a, then b */
static inline bool gfx_matrix_is_translation(const gfx_matrix *m)
{
    return m->a == 1 && m->b == 0 && m->c == 0 && m->d == 1;
}

/* Gradients (gradient.c).  The table holds premultiplied 8.8 fixed point
 * colours so that the dither has something to work with. */
#define GFX_GRADIENT_SIZE 512
enum { GFX_SPREAD_PAD, GFX_SPREAD_REPEAT, GFX_SPREAD_REFLECT };
struct gfx_gradient {
    bool radial, opaque;
    int spread;
    gfx_matrix inv;             /* device pixel -> gradient unit space */
    float fx;                   /* radial: focus on the x axis of the unit circle */
    uint16_t table[GFX_GRADIENT_SIZE][4];
};
void gfx_gradient_stops(struct gfx_gradient *g, const gfx_stop *stops, int n);
/* Linear: unit space x runs 0..1 from `from` to `to`.  Radial: unit circle. */
bool gfx_gradient_linear(struct gfx_gradient *g, const gfx_matrix *user_to_device,
                         gfx_point from, gfx_point to);
bool gfx_gradient_radial(struct gfx_gradient *g, const gfx_matrix *user_to_device,
                         gfx_point centre, float radius, gfx_point focus);
void gfx_gradient_shade(const void *gradient, int x, int y, int n, uint32_t *out);
extern const uint8_t gfx_dither[16][16];

/* Image sampling shader (image.c is decoders; this lives in canvas.c). */
struct gfx_sampler {
    const gfx_surface *image;
    gfx_rect from;              /* texels outside are clamped to this */
    gfx_matrix inv;             /* device pixel -> image pixel */
    gfx_filter filter;
    uint32_t tint;              /* premultiplied colour for stencil drawing */
    bool stencil;
};
void gfx_sampler_shade(const void *sampler, int x, int y, int n, uint32_t *out);

/* --- coverage masks used by shadows and glyphs ------------------------------- */
void gfx_blur_alpha(uint8_t *data, int w, int h, float sigma);
/* Box sizes of three passes that approximate a Gaussian of `sigma`. */
void gfx_blur_boxes(float sigma, int boxes[3]);

/* --- image codecs ------------------------------------------------------------ */
struct gfx_reader { const uint8_t *p; size_t size, pos; bool bad; };
extern const char *gfx_error_text;
static inline void *gfx_fail(const char *why) { gfx_error_text = why; return NULL; }
/* A plausible size for a file of `size` bytes whose format can expand at most
 * `ratio` times: keeps hostile headers from allocating gigabytes. */
bool gfx_image_size_ok(int width, int height, size_t size, unsigned ratio);
gfx_surface *gfx_png_decode(const uint8_t *data, size_t size);
gfx_surface *gfx_jpeg_decode(const uint8_t *data, size_t size);
gfx_surface *gfx_bmp_decode(const uint8_t *data, size_t size);
gfx_surface *gfx_qoi_decode(const uint8_t *data, size_t size);
int gfx_gif_decode(const uint8_t *data, size_t size, gfx_frame **frames, int max_frames);
bool gfx_jpeg_info(const uint8_t *data, size_t size, int *w, int *h);
void *gfx_read_file(const char *path, size_t *size, size_t limit);
uint32_t gfx_crc32(uint32_t crc, const void *data, size_t size);
uint32_t gfx_adler32(uint32_t adler, const void *data, size_t size);
/* zlib wrapper around gfx_inflate (used by PNG). */
void *gfx_zlib_inflate(const void *data, size_t size, size_t max_output, size_t *out_size);

/* --- fonts (font.c) ---------------------------------------------------------- */
struct gfx_glyph_bitmap { int left, top, w, h; const uint8_t *data; };
uint32_t gfx_font_glyph(const gfx_font *f, uint32_t codepoint);        /* 0: missing */
float gfx_font_scale(const gfx_font *f, float size);
float gfx_font_advance(const gfx_font *f, uint32_t glyph);             /* font units */
float gfx_font_kerning(gfx_font *f, uint32_t left, uint32_t right);    /* font units */
bool gfx_font_glyph_box(const gfx_font *f, uint32_t glyph, float box[4]); /* font units, y up */
/* Outline in pixels, y down, origin at the pen position. */
bool gfx_font_outline(const gfx_font *f, uint32_t glyph, float scale, float dx, float dy,
                      gfx_path *out);
/* Cached coverage for a pen position with `sub`/4 pixel fraction. */
bool gfx_font_bitmap(gfx_font *f, uint32_t glyph, float size, int sub, int level,
                     struct gfx_glyph_bitmap *out);
/* The font in the fallback chain that has the character. */
gfx_font *gfx_font_resolve(gfx_font *f, uint32_t codepoint, uint32_t *glyph);

#endif
