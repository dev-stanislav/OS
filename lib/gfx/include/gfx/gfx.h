/* libgfx: software rendering for MiniOS.
 *
 * Portable C with SSE2 fast paths and no system dependencies except malloc and
 * reading files, so the same code is tested natively.
 *
 * Conventions
 *  - Pixels are 32-bit 0xAARRGGBB in memory order B,G,R,A with PREMULTIPLIED
 *    alpha.  A surface marked `opaque` ignores the alpha byte.
 *  - gfx_color values in the API are NOT premultiplied: 0xAARRGGBB.
 *  - Coordinates are floats in user space; y grows downwards.  Pixel (0,0)
 *    covers the square 0..1 x 0..1.  Integer rectangles are exact.
 *  - A canvas draws into one surface with a transform, a clip stack and an
 *    opacity.  It is a plain struct; no allocation unless a path needs it.
 *  - Drawing never fails visibly: out of memory skips the operation. */
#ifndef GFX_GFX_H
#define GFX_GFX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t gfx_color;
#define GFX_RGB(r, g, b) (0xff000000u | (uint32_t)(r) << 16 | (uint32_t)(g) << 8 | (uint32_t)(b))
#define GFX_RGBA(r, g, b, a) ((uint32_t)(a) << 24 | (uint32_t)(r) << 16 | (uint32_t)(g) << 8 | (uint32_t)(b))
#define GFX_TRANSPARENT 0u

gfx_color gfx_mix(gfx_color a, gfx_color b, float t);          /* t=0: a, t=1: b */
gfx_color gfx_with_alpha(gfx_color c, float alpha);            /* multiplies alpha */
uint32_t gfx_premultiply(gfx_color c);
gfx_color gfx_unpremultiply(uint32_t pixel);

typedef struct { int x, y, w, h; } gfx_rect;
typedef struct { float x, y, w, h; } gfx_rectf;
typedef struct { float x, y; } gfx_point;

static inline gfx_rect gfx_rect_make(int x, int y, int w, int h) { gfx_rect r = {x, y, w, h}; return r; }
static inline gfx_rectf gfx_rectf_make(float x, float y, float w, float h) { gfx_rectf r = {x, y, w, h}; return r; }
static inline bool gfx_rect_empty(gfx_rect r) { return r.w <= 0 || r.h <= 0; }
gfx_rect gfx_rect_intersect(gfx_rect a, gfx_rect b);
gfx_rect gfx_rect_union(gfx_rect a, gfx_rect b);                /* bounding box */
bool gfx_rect_contains(gfx_rect r, int x, int y);

/* A small set of disjoint rectangles (damage, visible regions). */
#define GFX_REGION_MAX 32
typedef struct { int count; gfx_rect rects[GFX_REGION_MAX]; } gfx_region;
void gfx_region_clear(gfx_region *r);
void gfx_region_add(gfx_region *r, gfx_rect rect);              /* merges when full */
void gfx_region_subtract(gfx_region *r, gfx_rect rect);
void gfx_region_intersect(gfx_region *r, gfx_rect rect);
bool gfx_region_empty(const gfx_region *r);
gfx_rect gfx_region_bounds(const gfx_region *r);

/* --- Surfaces ------------------------------------------------------------- */
typedef struct gfx_surface {
    uint32_t *pixels;
    int width, height;
    int stride;                 /* in pixels */
    bool opaque;
    bool owned;                 /* pixels were allocated by gfx */
} gfx_surface;

gfx_surface *gfx_surface_create(int width, int height);         /* transparent; NULL */
void gfx_surface_destroy(gfx_surface *s);
/* Use existing memory (shared memory, frame buffer). */
gfx_surface gfx_surface_wrap(uint32_t *pixels, int width, int height, int stride, bool opaque);

/* Fast paths, clipped to both surfaces, no transform. */
void gfx_copy(gfx_surface *dst, int dx, int dy, const gfx_surface *src, gfx_rect from);
void gfx_over(gfx_surface *dst, int dx, int dy, const gfx_surface *src, gfx_rect from, uint8_t alpha);
void gfx_clear(gfx_surface *dst, gfx_rect rect, uint32_t premultiplied);
/* Gaussian-like blur (three box passes) of a rectangle, in place. */
void gfx_blur(gfx_surface *s, gfx_rect rect, int radius);
/* saturation 1 = unchanged; brightness is added (-1..1). */
void gfx_adjust(gfx_surface *s, gfx_rect rect, float saturation, float brightness);
/* High quality scaling (area average down, bilinear up). */
void gfx_scale(gfx_surface *dst, gfx_rect to, const gfx_surface *src, gfx_rect from);

/* --- Paths ------------------------------------------------------------------ */
typedef struct gfx_path gfx_path;
gfx_path *gfx_path_create(void);
void gfx_path_destroy(gfx_path *p);
void gfx_path_reset(gfx_path *p);
void gfx_path_move(gfx_path *p, float x, float y);
void gfx_path_line(gfx_path *p, float x, float y);
void gfx_path_quad(gfx_path *p, float cx, float cy, float x, float y);
void gfx_path_cubic(gfx_path *p, float ax, float ay, float bx, float by, float x, float y);
/* Angles in radians, clockwise on screen from the positive x axis. */
void gfx_path_arc(gfx_path *p, float cx, float cy, float r, float a0, float a1);
void gfx_path_close(gfx_path *p);
void gfx_path_rect(gfx_path *p, gfx_rectf r);
void gfx_path_rrect(gfx_path *p, gfx_rectf r, float radius);
/* Corners with continuous curvature ("squircle"), used for icons, windows. */
void gfx_path_smooth_rrect(gfx_path *p, gfx_rectf r, float radius);
void gfx_path_ellipse(gfx_path *p, gfx_rectf bounds);
bool gfx_path_svg(gfx_path *p, const char *d);          /* SVG path data */
gfx_rectf gfx_path_bounds(const gfx_path *p);

/* --- Paint -------------------------------------------------------------------- */
typedef struct { float offset; gfx_color color; } gfx_stop;
typedef enum { GFX_PAINT_COLOR, GFX_PAINT_LINEAR, GFX_PAINT_RADIAL } gfx_paint_kind;
typedef struct {
    gfx_paint_kind kind;
    gfx_color color;
    gfx_point from, to;         /* linear: start, end; radial: centre, edge */
    int nstops;
    gfx_stop stops[8];
} gfx_paint;
gfx_paint gfx_paint_color(gfx_color c);
gfx_paint gfx_paint_linear(float x0, float y0, gfx_color c0, float x1, float y1, gfx_color c1);
gfx_paint gfx_paint_radial(float cx, float cy, float radius, gfx_color inner, gfx_color outer);

/* --- Canvas --------------------------------------------------------------------- */
#define GFX_STATE_MAX 24
typedef struct { float a, b, c, d, e, f; } gfx_matrix;  /* x' = a*x + c*y + e */
struct gfx_state {
    gfx_matrix matrix;
    gfx_rect clip;              /* device pixels */
    float opacity;
    struct gfx_mask *mask;      /* antialiased clip, or NULL */
};
typedef struct gfx_canvas {
    gfx_surface *target;
    int depth;
    struct gfx_state state[GFX_STATE_MAX];
} gfx_canvas;

void gfx_canvas_init(gfx_canvas *c, gfx_surface *target);
void gfx_canvas_finish(gfx_canvas *c);                  /* releases clip masks */
void gfx_save(gfx_canvas *c);
void gfx_restore(gfx_canvas *c);
void gfx_translate(gfx_canvas *c, float x, float y);
void gfx_scale_by(gfx_canvas *c, float sx, float sy);
void gfx_rotate(gfx_canvas *c, float radians);
void gfx_set_opacity(gfx_canvas *c, float opacity);     /* multiplies */
void gfx_clip_rect(gfx_canvas *c, gfx_rectf r);
void gfx_clip_rrect(gfx_canvas *c, gfx_rectf r, float radius);
void gfx_clip_path(gfx_canvas *c, const gfx_path *p);
gfx_rect gfx_clip_bounds(const gfx_canvas *c);          /* device pixels */

void gfx_fill_rect(gfx_canvas *c, gfx_rectf r, gfx_color color);
void gfx_fill_rrect(gfx_canvas *c, gfx_rectf r, float radius, gfx_color color);
void gfx_stroke_rrect(gfx_canvas *c, gfx_rectf r, float radius, float width, gfx_color color);
void gfx_fill_circle(gfx_canvas *c, float cx, float cy, float r, gfx_color color);
void gfx_line(gfx_canvas *c, float x0, float y0, float x1, float y1, float width, gfx_color color);
typedef enum { GFX_NONZERO, GFX_EVENODD } gfx_fill_rule;
void gfx_fill_path(gfx_canvas *c, const gfx_path *p, const gfx_paint *paint, gfx_fill_rule rule);
typedef enum { GFX_CAP_BUTT, GFX_CAP_ROUND, GFX_CAP_SQUARE } gfx_cap;
typedef enum { GFX_JOIN_MITER, GFX_JOIN_ROUND, GFX_JOIN_BEVEL } gfx_join;
void gfx_stroke_path(gfx_canvas *c, const gfx_path *p, const gfx_paint *paint,
                     float width, gfx_cap cap, gfx_join join);
/* Soft shadow of a rounded rectangle; `hollow` leaves the inside untouched
 * (for translucent windows).  Cached, so drawing it every frame is cheap. */
void gfx_shadow(gfx_canvas *c, gfx_rectf r, float radius, float blur, gfx_color color, bool hollow);

typedef enum { GFX_NEAREST, GFX_BILINEAR, GFX_SMOOTH } gfx_filter;
/* from == NULL: the whole image. */
void gfx_draw_image(gfx_canvas *c, const gfx_surface *image, const gfx_rectf *from,
                    gfx_rectf to, gfx_filter filter);
/* Use the image's alpha as a stencil. */
void gfx_draw_mask(gfx_canvas *c, const gfx_surface *image, gfx_rectf to, gfx_color color);

/* --- Images ------------------------------------------------------------------------ */
/* PNG, JPEG, BMP, GIF (first frame), QOI by content.  NULL on error; the
 * reason is in gfx_image_error().  Limits: 16384 per side, 64 megapixels. */
gfx_surface *gfx_image_decode(const void *data, size_t size);
gfx_surface *gfx_image_load(const char *path);
const char *gfx_image_error(void);
bool gfx_image_info(const void *data, size_t size, int *width, int *height, const char **format);
/* Animated GIF: frames composed to full size, delay in ms. */
typedef struct { gfx_surface *surface; int delay_ms; } gfx_frame;
int gfx_gif_frames(const void *data, size_t size, gfx_frame **frames);      /* count or -1 */
/* Encoders allocate *out with malloc. */
bool gfx_image_encode_png(const gfx_surface *s, void **out, size_t *size);
bool gfx_image_encode_bmp(const gfx_surface *s, void **out, size_t *size);
bool gfx_image_encode_jpeg(const gfx_surface *s, int quality, void **out, size_t *size);
/* DEFLATE, also used by the archive manager and the package tools. */
void *gfx_inflate(const void *data, size_t size, size_t max_output, size_t *out_size);
/* Known non-zero output size. Allocate once and reject short/long streams. */
void *gfx_inflate_exact(const void *data, size_t size, size_t output_size);
void *gfx_deflate(const void *data, size_t size, size_t *out_size);

/* --- Fonts and text -------------------------------------------------------------------- */
typedef struct gfx_font gfx_font;       /* one TrueType file, reference counted */
gfx_font *gfx_font_load(const char *path);
gfx_font *gfx_font_from_memory(const void *data, size_t size);  /* data must stay */
void gfx_font_release(gfx_font *f);
/* Characters missing in `f` are taken from the fallback (may be chained). */
void gfx_font_set_fallback(gfx_font *f, gfx_font *fallback);
typedef struct { float ascent, descent, line_gap, x_height, cap_height; } gfx_font_metrics;
gfx_font_metrics gfx_font_measure(const gfx_font *f, float size);       /* all positive */
bool gfx_font_has_glyph(const gfx_font *f, uint32_t codepoint);

/* `len` < 0 means NUL terminated.  Text is UTF-8; invalid bytes show U+FFFD.
 * Kerning is applied; tabs advance to multiples of 8 spaces. */
float gfx_text_width(gfx_font *f, float size, const char *text, int len);
/* Draw with the baseline at y; returns the advance.  Uses a glyph cache with
 * quarter-pixel horizontal positions. */
float gfx_draw_text(gfx_canvas *c, gfx_font *f, float size, float x, float y,
                    const char *text, int len, gfx_color color);
/* Byte offset of the caret position nearest to x (for mouse clicks), and the
 * x position of a byte offset. */
int gfx_text_index_at(gfx_font *f, float size, const char *text, int len, float x);
float gfx_text_x_at(gfx_font *f, float size, const char *text, int len, int index);

typedef enum { GFX_ALIGN_LEFT, GFX_ALIGN_CENTER, GFX_ALIGN_RIGHT } gfx_align;
typedef struct { int start, length; float width; } gfx_text_line;       /* bytes */
/* Break at spaces, hyphens and newlines (words that are too long are split).
 * Returns the number of lines; at most `max` are stored. */
int gfx_text_wrap(gfx_font *f, float size, const char *text, int len, float width,
                  gfx_text_line *lines, int max);
/* Wrapped text in a box, vertically from the top; the last line that fits ends
 * with an ellipsis when text remains.  max_lines 0 = unlimited.  Returns the
 * height used. */
float gfx_draw_text_box(gfx_canvas *c, gfx_font *f, float size, gfx_rectf box, const char *text,
                        int len, gfx_color color, gfx_align align, float line_height, int max_lines);
/* One line, shortened with an ellipsis to `width`; middle keeps both ends. */
float gfx_draw_text_ellipsis(gfx_canvas *c, gfx_font *f, float size, float x, float y, float width,
                             const char *text, int len, gfx_color color, bool middle);
void gfx_glyph_cache_limit(size_t bytes);       /* default 2 MiB */

/* UTF-8 helpers.  Offsets are bytes. */
uint32_t gfx_utf8_next(const char *text, int len, int *offset); /* 0 at the end */
int gfx_utf8_prev(const char *text, int offset);                /* start of the previous character */
int gfx_utf8_encode(uint32_t codepoint, char out[4]);

/* --- Vector icons (a subset of SVG) --------------------------------------------------------- */
/* svg, g, path, rect, circle, ellipse, line, polyline, polygon,
 * linear/radialGradient; fill, stroke, stroke-width/linecap/linejoin, opacity,
 * fill-rule, transform, viewBox, currentColor, simple style="..." attributes. */
typedef struct gfx_svg gfx_svg;
gfx_svg *gfx_svg_parse(const char *data, size_t size);
gfx_svg *gfx_svg_load(const char *path);
void gfx_svg_destroy(gfx_svg *svg);
void gfx_svg_size(const gfx_svg *svg, float *width, float *height);
/* Scales the viewBox into `to`; currentColor becomes `color`. */
void gfx_svg_draw(gfx_canvas *c, const gfx_svg *svg, gfx_rectf to, gfx_color color);

#ifdef __cplusplus
}
#endif
#endif
