/* Benchmark of the libgfx hot paths.  Not a test: build it optimised,
 *
 *   make -C tests/host/gfx bench
 *
 * Every case runs for about a fifth of a second; the best of three rounds is
 * reported.  "Mpx/s" is megapixels of destination per second.  The numbers in
 * docs/GFX.md come from this program. */
#include "test.h"
#include <time.h>

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static double budget = 0.2;

#define BENCH(name, pixels, ...) \
    do { \
        double best = 1e9; \
        for (int round_ = 0; round_ < 3; round_++) { \
            double t0 = now(), t1; \
            int n_ = 0; \
            do { \
                __VA_ARGS__; \
                n_++; \
            } while ((t1 = now()) - t0 < budget); \
            if ((t1 - t0) / n_ < best) best = (t1 - t0) / n_; \
        } \
        report(name, best, (double)(pixels)); \
    } while (0)

static void report(const char *name, double seconds, double pixels)
{
    if (pixels > 0)
        printf("%-44s %10.3f ms %9.1f Mpx/s\n", name, seconds * 1e3, pixels / seconds / 1e6);
    else printf("%-44s %10.3f ms\n", name, seconds * 1e3);
}

static const char paragraph[] =
    "The quick brown fox jumps over the lazy dog. Pack my box with five dozen liquor jugs. "
    "\xd0\xa9\xd0\xb0\xd1\x81\xd0\xbb\xd0\xb8\xd0\xb2\xd0\xb8\xd0\xb9 \xd1\x97\xd0\xb6\xd0\xb0\xd0\xba "
    "\xd0\xb7'\xd1\x97\xd0\xb2 \xd0\xb1\xd1\x83\xd0\xbb\xd0\xba\xd1\x83. 0123456789";

static const char icon_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
    "<defs><linearGradient id='a' x1='0' y1='0' x2='0' y2='1'>"
    "<stop offset='0' stop-color='#5ac8fa'/><stop offset='1' stop-color='#0a66e8'/></linearGradient></defs>"
    "<rect x='4' y='4' width='56' height='56' rx='14' fill='url(#a)'/>"
    "<g fill='none' stroke='#fff' stroke-width='4' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M18 34l10 10 18-22'/></g><circle cx='46' cy='18' r='6' fill='#fff' opacity='0.6'/></svg>";

int main(int argc, char **argv)
{
    enum { W = 1920, H = 1080 };
    if (argc > 1) budget = atof(argv[1]);
    gfx_surface *screen = gfx_surface_create(W, H), *other = gfx_surface_create(W, H);
    gfx_surface *photo = gfx_surface_create(4000, 3000), *small = gfx_surface_create(640, 360);
    gfx_canvas c;
    gfx_rect full = {0, 0, W, H};
    if (!screen || !other || !photo || !small) return 1;
    screen->opaque = true;
    for (int i = 0; i < W * H; i++) {
        uint32_t v = (uint32_t)i * 2654435761u;
        other->pixels[i] = gfx_premultiply((v >> 8 & 0xffffff) | (v & 0x80 ? 0xff000000u : (v & 0x7f) << 25));
    }
    for (int i = 0; i < 4000 * 3000; i++) photo->pixels[i] = 0xff000000u | ((uint32_t)i * 2246822519u >> 8);
    for (int i = 0; i < 640 * 360; i++) small->pixels[i] = 0xff000000u | ((uint32_t)i * 2246822519u >> 8);
    photo->opaque = small->opaque = true;
    gfx_canvas_init(&c, screen);

    printf("libgfx benchmark, %s, %d x %d target\n",
#ifdef GFX_SSE2
           "SSE2",
#else
           "portable C",
#endif
           W, H);
    printf("-- pixels\n");
    BENCH("clear (solid fill)", W * H, gfx_clear(screen, full, 0xff204060));
    BENCH("copy", W * H, gfx_copy(screen, 0, 0, other, full));
    BENCH("over, mixed alpha", W * H, gfx_over(screen, 0, 0, other, full, 255));
    BENCH("over, mixed alpha, at 50 %", W * H, gfx_over(screen, 0, 0, other, full, 128));
    BENCH("fill_rect opaque", W * H, gfx_fill_rect(&c, gfx_rectf_make(0, 0, W, H), 0xff336699));
    BENCH("fill_rect translucent", W * H, gfx_fill_rect(&c, gfx_rectf_make(0, 0, W, H), 0x80336699));
    BENCH("fill_rect fractional edges", W * H, gfx_fill_rect(&c, gfx_rectf_make(0.5f, 0.5f, W - 1, H - 1), 0x80336699));

    printf("-- gradients\n");
    gfx_path *all = gfx_path_create();
    gfx_path_rect(all, gfx_rectf_make(0, 0, W, H));
    gfx_paint lin = gfx_paint_linear(0, 0, 0xff3d5a80, W, H, 0xff293f5e);
    gfx_paint lina = gfx_paint_linear(0, 0, 0xc03d5a80, 0, H, 0x00293f5e);
    gfx_paint rad = gfx_paint_radial(W / 2, H / 2, 900, 0xffffc88a, 0xff203040);
    BENCH("linear gradient, opaque", W * H, gfx_fill_path(&c, all, &lin, GFX_NONZERO));
    BENCH("linear gradient, translucent", W * H, gfx_fill_path(&c, all, &lina, GFX_NONZERO));
    BENCH("radial gradient", W * H, gfx_fill_path(&c, all, &rad, GFX_NONZERO));

    printf("-- blur, scaling\n");
    BENCH("blur 1920x1080, radius 40", W * H, gfx_blur(screen, full, 40));
    BENCH("blur 800x600, radius 24", 800 * 600, gfx_blur(screen, gfx_rect_make(100, 100, 800, 600), 24));
    BENCH("adjust saturation 1920x1080", W * H, gfx_adjust(screen, full, 1.6f, 0.04f));
    BENCH("scale 4000x3000 -> 1920x1080 (area)", W * H, gfx_scale(screen, full, photo, gfx_rect_make(0, 0, 4000, 3000)));
    BENCH("scale 640x360 -> 1920x1080 (bilinear)", W * H, gfx_scale(screen, full, small, gfx_rect_make(0, 0, 640, 360)));
    BENCH("draw_image 640x360 -> 1920x1080 bilinear", W * H,
          gfx_draw_image(&c, small, NULL, gfx_rectf_make(0, 0, W, H), GFX_BILINEAR));
    BENCH("draw_image 1:1 with alpha", W * H, gfx_draw_image(&c, other, NULL, gfx_rectf_make(0, 0, W, H), GFX_NEAREST));
    gfx_save(&c);
    gfx_translate(&c, W / 2, H / 2);
    gfx_rotate(&c, 0.2f);
    BENCH("draw_image 640x360 rotated", 640 * 360,
          gfx_draw_image(&c, small, NULL, gfx_rectf_make(-320, -180, 640, 360), GFX_BILINEAR));
    gfx_restore(&c);

    printf("-- shapes\n");
    gfx_path *star = gfx_path_create(), *smooth = gfx_path_create();
    gfx_path_svg(star, "M300 90l62 174h186l-150 114 57 181-155-109-155 109 57-181-150-114h186z");
    gfx_path_smooth_rrect(smooth, gfx_rectf_make(100, 100, 800, 600), 14);
    gfx_paint ink = gfx_paint_color(0xff2563eb);
    BENCH("fill_rrect 400x300 r12", 400 * 300, gfx_fill_rrect(&c, gfx_rectf_make(100, 100, 400, 300), 12, 0xfffafafb));
    BENCH("fill_rrect 28x28 r7 (button)", 0, gfx_fill_rrect(&c, gfx_rectf_make(100, 100, 84, 28), 7, 0xfffafafb));
    BENCH("stroke_rrect 400x300 r12 w1", 0, gfx_stroke_rrect(&c, gfx_rectf_make(100.5f, 100.5f, 399, 299), 12, 1, 0x40000000));
    BENCH("fill_circle r6", 0, gfx_fill_circle(&c, 200, 200, 6, 0xffff5f57));
    BENCH("fill_circle r200", 125664, gfx_fill_circle(&c, 400, 400, 200, 0xffff5f57));
    BENCH("fill_path star 500 px", 0, gfx_fill_path(&c, star, &ink, GFX_NONZERO));
    BENCH("stroke_path star w6 round", 0, gfx_stroke_path(&c, star, &ink, 6, GFX_CAP_ROUND, GFX_JOIN_ROUND));
    BENCH("line diagonal 1000 px w1.5", 0, gfx_line(&c, 10, 10, 900, 500, 1.5f, 0xff000000));
    BENCH("clip smooth rrect 800x600 + fill", 800 * 600, {
        gfx_save(&c);
        gfx_clip_path(&c, smooth);
        gfx_fill_rect(&c, gfx_rectf_make(100, 100, 800, 600), 0xfffbfbfc);
        gfx_restore(&c);
    });
    BENCH("shadow 800x600 blur 48 (cached)", 0, gfx_shadow(&c, gfx_rectf_make(300, 200, 800, 600), 12, 48, 0x5a000000, false));
    BENCH("shadow 84x28 blur 3 (cached)", 0, gfx_shadow(&c, gfx_rectf_make(300, 200, 84, 28), 7, 3, 0x32000000, false));

    printf("-- text\n");
    gfx_font *f = test_real_font(0);
    size_t fsize = 0;
    if (!f) f = gfx_font_from_memory(test_font_data(&fsize, true), fsize);
    int chars = 0;
    for (int off = 0; gfx_utf8_next(paragraph, -1, &off);) chars++;
    BENCH("draw_text 13 px, cached, per glyph", 0, {
        for (int i = 0; i < 20; i++) gfx_draw_text(&c, f, 13, 20, 30 + i * 18.0f, paragraph, -1, 0xff1a1a1e);
    });
    printf("    = %d glyphs per call\n", chars * 20);
    BENCH("text_width 13 px", 0, {
        for (int i = 0; i < 20; i++) gfx_text_width(f, 13, paragraph, -1);
    });
    gfx_glyph_cache_limit(0);
    BENCH("draw_text 13 px, cache disabled", 0, gfx_draw_text(&c, f, 13, 20, 30, paragraph, -1, 0xff1a1a1e));
    BENCH("draw_text 40 px, cache disabled", 0, gfx_draw_text(&c, f, 40, 20, 80, paragraph, 44, 0xff1a1a1e));
    gfx_glyph_cache_limit(2u << 20);
    gfx_text_line lines[32];
    BENCH("text_wrap paragraph at 300 px", 0, gfx_text_wrap(f, 13, paragraph, -1, 300, lines, 32));

    printf("-- vector icons\n");
    gfx_svg *icon = gfx_svg_parse(icon_svg, sizeof(icon_svg) - 1);
    BENCH("svg parse (icon)", 0, gfx_svg_destroy(gfx_svg_parse(icon_svg, sizeof(icon_svg) - 1)));
    BENCH("svg draw 64x64", 0, gfx_svg_draw(&c, icon, gfx_rectf_make(100, 100, 64, 64), 0));
    BENCH("svg draw 256x256", 0, gfx_svg_draw(&c, icon, gfx_rectf_make(100, 100, 256, 256), 0));

    printf("-- codecs (a 1920x1080 desktop-like picture)\n");
    /* something like a screen: gradient, windows, text */
    gfx_fill_path(&c, all, &lin, GFX_NONZERO);
    for (int i = 0; i < 6; i++) {
        gfx_shadow(&c, gfx_rectf_make(80 + i * 250.0f, 90 + i * 60.0f, 520, 380), 12, 40, 0x60000000, false);
        gfx_fill_rrect(&c, gfx_rectf_make(80 + i * 250.0f, 80 + i * 60.0f, 520, 380), 12, 0xfffbfbfc);
        for (int l = 0; l < 14; l++)
            gfx_draw_text(&c, f, 13, 100 + i * 250.0f, 120 + i * 60.0f + l * 20.0f, paragraph, 60, 0xff1a1a1e);
    }
    void *png = NULL, *jpg = NULL, *z = NULL;
    size_t png_size = 0, jpg_size = 0, zsize = 0;
    BENCH("PNG encode", W * H, {
        free(png);
        gfx_image_encode_png(screen, &png, &png_size);
    });
    printf("    = %zu bytes\n", png_size);
    BENCH("PNG decode", W * H, gfx_surface_destroy(gfx_image_decode(png, png_size)));
    BENCH("JPEG encode, quality 85", W * H, {
        free(jpg);
        gfx_image_encode_jpeg(screen, 85, &jpg, &jpg_size);
    });
    printf("    = %zu bytes\n", jpg_size);
    BENCH("JPEG decode (4:2:0)", W * H, gfx_surface_destroy(gfx_image_decode(jpg, jpg_size)));
    size_t raw = (size_t)W * H * 4;
    BENCH("deflate, screen pixels", 0, {
        free(z);
        z = gfx_deflate(screen->pixels, raw, &zsize);
    });
    printf("    = %.1f MB -> %.2f MB\n", raw / 1e6, zsize / 1e6);
    BENCH("inflate", 0, {
        size_t n;
        free(gfx_inflate(z, zsize, raw, &n));
    });
    return 0;
}
