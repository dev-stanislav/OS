/* Mutation fuzzing of everything that parses untrusted data: image decoders,
 * inflate, fonts, SVG and path data.  Deterministic, so a failure repeats;
 * the sanitizers do the checking.  Each test also bounds its running time,
 * which catches inputs that make a parser loop. */
#include "test.h"
#include "fixtures.h"

struct seed { const uint8_t *p; size_t n; };

/* One to four random edits: bit flips, special bytes, wide values, cuts,
 * insertions and copies from elsewhere in the file. */
static size_t mutate(const struct seed *seeds, int nseeds, uint8_t *out, size_t cap)
{
    static const uint32_t magic[] = {0, 1, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff, 0x10000,
                                     0x7fffffff, 0x80000000u, 0xffffffffu, 0x3fff, 0x4000};
    const struct seed *s = &seeds[test_random() % (uint32_t)nseeds];
    size_t n = GFX_MIN(s->n, cap);
    memcpy(out, s->p, n);
    for (int edits = test_range(1, 4); edits > 0 && n > 0; edits--) {
        size_t at = test_random() % n;
        uint32_t v = magic[test_random() % GFX_COUNT(magic)];
        switch (test_random() % 9) {
        case 0: out[at] ^= (uint8_t)(1u << (test_random() & 7)); break;
        case 1: out[at] = (uint8_t)test_random(); break;
        case 2: out[at] = (uint8_t)v; break;
        case 3:
            if (at + 2 <= n) out[at] = (uint8_t)(v >> 8), out[at + 1] = (uint8_t)v;
            break;
        case 4:
            if (at + 4 <= n) out[at] = (uint8_t)(v >> 24), out[at + 1] = (uint8_t)(v >> 16), out[at + 2] = (uint8_t)(v >> 8), out[at + 3] = (uint8_t)v;
            break;
        case 5: n = at; break;                                  /* truncate */
        case 6: {                                               /* insert random bytes */
            size_t want = (size_t)test_range(1, 8), k = GFX_MIN(want, cap - n);
            memmove(out + at + k, out + at, n - at);
            for (size_t i = 0; i < k; i++) out[at + i] = (uint8_t)test_random();
            n += k;
            break;
        }
        case 7: {                                               /* copy a piece over another */
            size_t from = test_random() % n, want = (size_t)test_range(1, 32);
            size_t k = GFX_MIN(want, n - GFX_MAX(at, from));
            memmove(out + at, out + from, k);
            break;
        }
        default: {                                              /* delete a piece */
            size_t want = (size_t)test_range(1, 16), k = GFX_MIN(want, n - at);
            memmove(out + at, out + at + k, n - at - k);
            n -= k;
        }
        }
    }
    return n;
}

#define FUZZ_LOOP(iterations, seeds, ...) \
    do { \
        uint64_t start_ = test_time_ms(), slowest_ = 0; \
        int done_ = 0; \
        for (; done_ < (iterations); done_++) { \
            uint64_t t0_ = (done_ & 63) == 0 ? test_time_ms() : 0; \
            /* an exact-size heap block: reads past the end are caught */ \
            size_t cap_ = 70000, n_ = mutate(seeds, GFX_COUNT(seeds), scratch, cap_); \
            uint8_t *data = malloc(n_ ? n_ : 1); \
            size_t size = n_; \
            memcpy(data, scratch, n_); \
            __VA_ARGS__; \
            free(data); \
            if ((done_ & 63) == 0) slowest_ = GFX_MAX(slowest_, test_time_ms() - t0_); \
            if (test_time_ms() - start_ > 20000) break; \
        } \
        if (done_ < (iterations)) test_fail(__FILE__, __LINE__, "only %d of %d iterations in 20 s", done_, (iterations)); \
        if (slowest_ > 2000) test_fail(__FILE__, __LINE__, "one input took %llu ms", (unsigned long long)slowest_); \
        if (test_verbose) printf("     %d inputs in %llu ms\n", done_, (unsigned long long)(test_time_ms() - start_)); \
    } while (0)

static uint8_t scratch[70100];

static void decode_all(const uint8_t *data, size_t size)
{
    gfx_frame *frames = NULL;
    int w, h;
    const char *fmt;
    gfx_surface *s = gfx_image_decode(data, size);
    if (s) {
        /* touch the result: sizes and pixel memory must be consistent */
        volatile uint32_t sum = 0;
        for (int y = 0; y < s->height; y += 1 + s->height / 16)
            sum += s->pixels[(size_t)y * (size_t)s->stride + (size_t)(s->width - 1)];
        (void)sum;
    }
    gfx_surface_destroy(s);
    gfx_image_info(data, size, &w, &h, &fmt);
    if (size > 3 && data[0] == 'G') {
        int n = gfx_gif_frames(data, size, &frames);
        for (int i = 0; i < n; i++) gfx_surface_destroy(frames[i].surface);
        free(frames);
    }
}

TEST(fuzz_png)
{
    static const struct seed seeds[] = {{fx_png_rgba, sizeof(fx_png_rgba)}, {fx_png_pal2_adam7, sizeof(fx_png_pal2_adam7)},
                                        {fx_png_ga16, sizeof(fx_png_ga16)}};
    FUZZ_LOOP(80000, seeds, decode_all(data, size));
}

TEST(fuzz_jpeg)
{
    static const struct seed seeds[] = {
        {fx_jpeg_444, sizeof(fx_jpeg_444)}, {fx_jpeg_422, sizeof(fx_jpeg_422)}, {fx_jpeg_420, sizeof(fx_jpeg_420)},
        {fx_jpeg_grey, sizeof(fx_jpeg_grey)}, {fx_jpeg_progressive, sizeof(fx_jpeg_progressive)},
        {fx_jpeg_restart, sizeof(fx_jpeg_restart)}, {fx_jpeg_prog_restart, sizeof(fx_jpeg_prog_restart)},
        {fx_jpeg_orient6, sizeof(fx_jpeg_orient6)}, {fx_jpeg_cmyk, sizeof(fx_jpeg_cmyk)}};
    FUZZ_LOOP(40000, seeds, decode_all(data, size));
}

TEST(fuzz_gif)
{
    static const struct seed seeds[] = {{fx_gif, sizeof(fx_gif)}};
    FUZZ_LOOP(60000, seeds, decode_all(data, size));
}

TEST(fuzz_bmp_qoi)
{
    /* seeds made with our own encoders, plus a hand-written QOI */
    static uint8_t qoi[64];
    static struct seed seeds[4];
    gfx_surface *s = gfx_surface_create(9, 7);
    void *bmp24 = NULL, *bmp32 = NULL;
    size_t n24 = 0, n32 = 0;
    for (int i = 0; i < 63; i++) s->pixels[i] = 0xff000000u | (uint32_t)(i * 0x030507);
    gfx_image_encode_bmp(s, &bmp24, &n24);
    s->pixels[5] = 0x40102030;
    gfx_image_encode_bmp(s, &bmp32, &n32);
    static const uint8_t qhead[] = {'q', 'o', 'i', 'f', 0, 0, 0, 6, 0, 0, 0, 5, 4, 0, 0xfe, 1, 2, 3, 0xc5, 0x6a,
                                    0xff, 9, 8, 7, 6, 0xa8, 0x5a, 0x12, 0xcf, 0xcf, 0, 0, 0, 0, 0, 0, 0, 1};
    memcpy(qoi, qhead, sizeof(qhead));
    seeds[0] = (struct seed){bmp24, n24};
    seeds[1] = (struct seed){bmp32, n32};
    seeds[2] = (struct seed){qoi, sizeof(qhead)};
    seeds[3] = (struct seed){qoi, sizeof(qhead)};
    FUZZ_LOOP(80000, seeds, decode_all(data, size));
    free(bmp24);
    free(bmp32);
    gfx_surface_destroy(s);
}

TEST(fuzz_inflate)
{
    static const struct seed seeds[] = {{fx_deflate_dynamic, sizeof(fx_deflate_dynamic)},
                                        {fx_deflate_fixed, sizeof(fx_deflate_fixed)},
                                        {fx_deflate_stored, sizeof(fx_deflate_stored)}, {fx_zlib, sizeof(fx_zlib)}};
    FUZZ_LOOP(80000, seeds, {
        size_t n = 0;
        uint8_t *out = gfx_inflate(data, size, 1 << 20, &n);
        if (out && n) {
            volatile uint8_t last = out[n - 1];
            (void)last;
        }
        free(out);
        free(gfx_zlib_inflate(data, size, 1 << 16, &n));
    });
}

static void use_font(const uint8_t *data, size_t size, gfx_canvas *c)
{
    static const char text[] = "AVo cB-x.\xd0\x96\xcc\x81\xf0\x9f\x98\x80\xe2\x80\xa6 Zq\tA";
    gfx_font *f = gfx_font_from_memory(data, size);
    if (!f) return;
    gfx_font_measure(f, 13);
    gfx_text_width(f, 13, text, -1);
    gfx_draw_text(c, f, 11, 2, 20, text, -1, 0xff000000);
    gfx_draw_text(c, f, 37.5f, 1.3f, 50, text, 9, 0xffffffff);
    gfx_text_line lines[4];
    gfx_text_wrap(f, 12, text, -1, 40, lines, 4);
    gfx_text_index_at(f, 12, text, -1, 30);
    gfx_draw_text_ellipsis(c, f, 12, 0, 60, 50, text, -1, 0xff000000, true);
    for (uint32_t g = 0; g < 16; g++) {
        float box[4];
        gfx_font_glyph_box(f, g, box);
        gfx_font_kerning(f, g, (g * 7 + 1) & 15);
    }
    gfx_save(c);
    gfx_rotate(c, 0.3f);
    gfx_draw_text(c, f, 20, 10, 10, "AoB", -1, 0xff000000);
    gfx_restore(c);
    gfx_font_release(f);
}

TEST(fuzz_font)
{
    size_t a, b;
    const uint8_t *fa = test_font_data(&a, false), *fb = test_font_data(&b, true);
    struct seed seeds[2] = {{fa, a}, {fb, b}};
    gfx_canvas c;
    gfx_surface *s = gfx_surface_create(96, 64);
    gfx_canvas_init(&c, s);
    FUZZ_LOOP(25000, seeds, use_font(data, size, &c));
    gfx_canvas_finish(&c);
    gfx_surface_destroy(s);
}

/* The same with a real font, whose tables are far richer; fewer rounds
 * because each one parses GPOS and rasterises real outlines. */
TEST(fuzz_font_real)
{
    gfx_font *probe = test_real_font(0);
    if (!probe) return;
    gfx_font_release(probe);
    static const char *const paths[] = {"assets/dist/Fonts/Inter-Regular.ttf",
                                        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"};
    uint8_t *file = NULL;
    size_t n = 0;
    const char *dir = getenv("GFX_TEST_FONTS");
    char path[600];
    snprintf(path, sizeof(path), "%s/Inter-Regular.ttf", dir ? dir : ".");
    if (!(file = gfx_read_file(path, &n, 64u << 20)))
        for (int i = 0; i < GFX_COUNT(paths) && !file; i++) file = gfx_read_file(paths[i], &n, 64u << 20);
    if (!file) return;
    gfx_canvas c;
    gfx_surface *s = gfx_surface_create(96, 64);
    gfx_canvas_init(&c, s);
    uint64_t start = test_time_ms();
    int rounds = 0;
    uint8_t *copy = malloc(n);
    for (; rounds < 3000 && test_time_ms() - start < 15000; rounds++) {
        memcpy(copy, file, n);
        /* edits concentrated in the table directory and at random places */
        for (int edits = test_range(1, 6); edits > 0; edits--) {
            size_t at = test_random() % 3 == 0 ? test_random() % 400 : test_random() % n;
            copy[at] = test_random() & 1 ? (uint8_t)test_random() : (uint8_t)(copy[at] ^ (1u << (test_random() & 7)));
        }
        size_t len = test_random() % 8 == 0 ? test_random() % n : n;
        uint8_t *exact = malloc(len ? len : 1);
        memcpy(exact, copy, len);
        use_font(exact, len, &c);
        free(exact);
    }
    CHECK(rounds >= 300);
    if (test_verbose) printf("     %d inputs in %llu ms\n", rounds, (unsigned long long)(test_time_ms() - start));
    free(copy);
    free(file);
    gfx_canvas_finish(&c);
    gfx_surface_destroy(s);
}

static const char svg_seed_a[] =
    "<?xml version='1.0'?><svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' "
    "width='24' height='24' viewBox='0 0 24 24'><defs><linearGradient id='a' x1='0' y1='0' x2='0' y2='1'>"
    "<stop offset='0' stop-color='#5ac8fa'/><stop offset='100%' stop-color='rgb(10,102,232)' stop-opacity='.5'/>"
    "</linearGradient><radialGradient id='b' xlink:href='#a' cx='50%' cy='35%' r='0.6' fx='.4' "
    "gradientTransform='rotate(20) scale(1 .8)'/><clipPath id='c'><circle cx='12' cy='12' r='10'/></clipPath>"
    "<g id='s'><rect width='4' height='4' rx='1'/></g></defs>"
    "<g clip-path='url(#c)' opacity='.9'><rect x='1' y='1' width='22' height='22' rx='5' fill='url(#a)'/>"
    "<circle cx='12' cy='11' r='8' fill='url(#b)' style='opacity:0.5;stroke:#fff;stroke-width:1.5'/></g>"
    "<g fill='none' stroke='currentColor' stroke-width='2' stroke-linecap='round' stroke-linejoin='round' "
    "transform='translate(1 1) rotate(-5 12 12)'><path d='M6 13l4 4 8-9M3 3h2v2a2 2 0 1 0 4 0q1-3 2 0t2 0s1 2 3 0z'/>"
    "<polyline points='2,20 8,18 14,21 22,19'/><use xlink:href='#s' x='16' y='2' fill='red'/></g></svg>";

TEST(fuzz_svg)
{
    static const struct seed seeds[] = {{(const uint8_t *)svg_seed_a, sizeof(svg_seed_a) - 1}};
    gfx_canvas c;
    gfx_surface *s = gfx_surface_create(40, 40);
    gfx_canvas_init(&c, s);
    FUZZ_LOOP(12000, seeds, {
        gfx_svg *svg = gfx_svg_parse((const char *)data, size);
        if (svg) {
            float w, h;
            gfx_svg_size(svg, &w, &h);
            gfx_svg_draw(&c, svg, gfx_rectf_make(2, 2, 36, 36), 0xff336699);
            gfx_svg_destroy(svg);
        }
    });
    CHECK_EQ(c.depth, 0);
    gfx_canvas_finish(&c);
    gfx_surface_destroy(s);
}

TEST(fuzz_path_data)
{
    static const char a[] = "M6 13l4 4 8-9M3 3h2v2a2 2 0 1 0 4 0q1-3 2 0t2 0s1 2 3 0zC1 2 3 4 5 6S7,8-9.5.5e1 3A5 4 30 011 2 3";
    static const char b[] = "m10,10 100-50.5 1e2,3E-2 Z L-1-1 H+5 V5 a3,3 0 0,1 6,0 c0 0 1 1 2 2";
    static const struct seed seeds[] = {{(const uint8_t *)a, sizeof(a)}, {(const uint8_t *)b, sizeof(b)}};
    gfx_canvas c;
    gfx_surface *s = gfx_surface_create(40, 40);
    gfx_path *p = gfx_path_create();
    gfx_paint paint = gfx_paint_linear(0, 0, 0xffff0000, 40, 40, 0x800000ff);
    gfx_canvas_init(&c, s);
    FUZZ_LOOP(20000, seeds, {
        if (size) data[size - 1] = 0;                   /* the public call needs a string */
        gfx_path_reset(p);
        gfx_path_svg(p, size ? (const char *)data : "");
        gfx_path_bounds(p);
        gfx_fill_path(&c, p, &paint, done_ & 1 ? GFX_EVENODD : GFX_NONZERO);
        if ((done_ & 7) == 0) gfx_stroke_path(&c, p, &paint, 1.5f, (gfx_cap)(done_ % 3), (gfx_join)(done_ / 3 % 3));
        if ((done_ & 31) == 0) {
            gfx_save(&c);
            gfx_clip_path(&c, p);
            gfx_fill_rect(&c, gfx_rectf_make(0, 0, 40, 40), 0x80ffffff);
            gfx_restore(&c);
        }
    });
    gfx_path_destroy(p);
    gfx_canvas_finish(&c);
    gfx_surface_destroy(s);
}
