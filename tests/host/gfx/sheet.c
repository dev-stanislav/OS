/* Renders sample sheets as PNG files for looking at: text, shapes, shadows,
 * gradients, blur, icons.  Not a test; see docs/GFX.md.
 *
 *   sheet <output directory> <ui font .ttf> [mono font .ttf] */
#include <gfx/gfx.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void save(gfx_surface *s, const char *dir, const char *name)
{
    char path[512];
    void *png;
    size_t size;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (!gfx_image_encode_png(s, &png, &size)) {
        fprintf(stderr, "cannot encode %s\n", name);
        return;
    }
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(png, 1, size, f);
        fclose(f);
        printf("%s (%dx%d, %zu bytes)\n", path, s->width, s->height, size);
    }
    free(png);
}

static const char *const latin = "The quick brown fox jumps over the lazy dog 0123456789";
static const char *const ukrainian = "Жебракують філософи при ґанку церкви в Гадячі, ще й шатро їхнє п'яне знаємо";

static void text_sheet(const char *dir, gfx_font *ui, gfx_font *mono, bool dark)
{
    gfx_surface *s = gfx_surface_create(900, 760);
    gfx_canvas c;
    gfx_color bg = dark ? GFX_RGB(0x1e, 0x1f, 0x24) : GFX_RGB(0xff, 0xff, 0xff);
    gfx_color fg = dark ? GFX_RGB(0xf2, 0xf2, 0xf4) : GFX_RGB(0x1a, 0x1a, 0x1e);
    static const float sizes[] = {9, 10, 11, 12, 13, 14, 16, 18, 22, 28, 40};
    float y = 24;
    gfx_canvas_init(&c, s);
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 900, 760), bg);
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        gfx_font_metrics m = gfx_font_measure(ui, sizes[i]);
        gfx_draw_text(&c, ui, sizes[i], 16, y, latin, -1, fg);
        y += m.ascent + m.descent + 3;
        gfx_draw_text(&c, ui, sizes[i], 16, y, ukrainian, -1, fg);
        y += m.ascent + m.descent + 7;
    }
    if (mono) {
        gfx_draw_text(&c, mono, 13, 16, y, "static int main(void) { return 0x2A; }  // моноширинний", -1, fg);
        y += 22;
        gfx_draw_text(&c, mono, 11, 16, y, "for (i = 0; i < n; i++) total += a[i] * b[i];   -> => != <=", -1, fg);
        y += 26;
    }
    gfx_draw_text(&c, ui, 13, 16, y, "AVATAR Wolf Type, kerning: To Yo We P. LT // e\xcc\x81 n\xcc\x83 \xd0\xb8\xcc\x86 \xd1\x97", -1,
                  dark ? GFX_RGB(0x8a, 0xb4, 0xff) : GFX_RGB(0x0a, 0x58, 0xd0));
    y += 24;
    gfx_draw_text_box(&c, ui, 13, gfx_rectf_make(16, y, 320, 60),
                      "A paragraph wrapped into a narrow box. Довгий абзац українською мовою, "
                      "який не вміщується в один рядок і тому переноситься.", -1, fg, GFX_ALIGN_LEFT, 0, 3);
    gfx_draw_text_ellipsis(&c, ui, 13, 380, y + 12, 200, "A very long file name that does not fit.txt", -1, fg, true);
    gfx_draw_text_ellipsis(&c, ui, 13, 380, y + 32, 200, "A very long file name that does not fit.txt", -1, fg, false);
    gfx_canvas_finish(&c);
    save(s, dir, dark ? "text-dark.png" : "text-light.png");
    gfx_surface_destroy(s);
}

static void button(gfx_canvas *c, gfx_font *ui, float x, float y, float w, const char *label,
                   bool primary)
{
    gfx_path *p = gfx_path_create();
    gfx_rectf r = gfx_rectf_make(x, y, w, 28);
    gfx_paint paint = primary
        ? gfx_paint_linear(0, y, GFX_RGB(0x3b, 0x8c, 0xff), 0, y + 28, GFX_RGB(0x15, 0x6a, 0xe8))
        : gfx_paint_linear(0, y, GFX_RGB(0xff, 0xff, 0xff), 0, y + 28, GFX_RGB(0xf1, 0xf1, 0xf3));
    gfx_shadow(c, gfx_rectf_make(x, y + 1, w, 28), 7, 3, GFX_RGBA(0, 0, 0, 50), false);
    gfx_path_rrect(p, r, 7);
    gfx_fill_path(c, p, &paint, GFX_NONZERO);
    gfx_stroke_rrect(c, gfx_rectf_make(x + 0.5f, y + 0.5f, w - 1, 27), 6.5f, 1,
                     primary ? GFX_RGBA(0, 0, 0, 40) : GFX_RGBA(0, 0, 0, 46));
    float tw = gfx_text_width(ui, 13, label, -1);
    gfx_draw_text(c, ui, 13, x + (w - tw) / 2, y + 18.5f, label, -1,
                  primary ? GFX_RGB(255, 255, 255) : GFX_RGB(0x1a, 0x1a, 0x1e));
    gfx_path_destroy(p);
}

static void window(gfx_canvas *c, gfx_font *ui, float x, float y, float w, float h, const char *title)
{
    gfx_rectf r = gfx_rectf_make(x, y, w, h);
    gfx_path *p = gfx_path_create();
    gfx_shadow(c, gfx_rectf_make(x, y + 12, w, h), 12, 48, GFX_RGBA(0, 0, 0, 90), false);
    gfx_shadow(c, gfx_rectf_make(x, y + 1, w, h), 12, 3, GFX_RGBA(0, 0, 0, 60), false);
    gfx_path_smooth_rrect(p, r, 12);
    gfx_save(c);
    gfx_clip_path(c, p);
    gfx_fill_rect(c, r, GFX_RGB(0xfb, 0xfb, 0xfc));
    gfx_fill_rect(c, gfx_rectf_make(x, y, w, 38), GFX_RGB(0xec, 0xec, 0xef));
    gfx_fill_rect(c, gfx_rectf_make(x, y + 38, w, 1), GFX_RGBA(0, 0, 0, 30));
    gfx_restore(c);
    gfx_fill_circle(c, x + 20, y + 19, 6, GFX_RGB(0xff, 0x5f, 0x57));
    gfx_fill_circle(c, x + 40, y + 19, 6, GFX_RGB(0xfe, 0xbc, 0x2e));
    gfx_fill_circle(c, x + 60, y + 19, 6, GFX_RGB(0x28, 0xc8, 0x40));
    float tw = gfx_text_width(ui, 13, title, -1);
    gfx_draw_text(c, ui, 13, x + (w - tw) / 2, y + 24, title, -1, GFX_RGB(0x3a, 0x3a, 0x40));
    button(c, ui, x + w - 196, y + h - 44, 84, "Скасувати", false);
    button(c, ui, x + w - 100, y + h - 44, 84, "Зберегти", true);
    gfx_draw_text_box(c, ui, 13, gfx_rectf_make(x + 20, y + 56, w - 40, h - 110),
                      "Windows have squircle corners, a wide ambient shadow and a tight contact "
                      "shadow. Вікна мають згладжені кути та м'яку тінь.", -1, GFX_RGB(0x33, 0x33, 0x3a),
                      GFX_ALIGN_LEFT, 20, 0);
    gfx_path_destroy(p);
}

static const char icon_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
    "<defs><linearGradient id='a' x1='0' y1='0' x2='0' y2='1'>"
    "<stop offset='0' stop-color='#5ac8fa'/><stop offset='1' stop-color='#0a66e8'/></linearGradient>"
    "<radialGradient id='b' cx='0.5' cy='0.35' r='0.6'><stop offset='0' stop-color='#fff' stop-opacity='0.9'/>"
    "<stop offset='1' stop-color='#fff' stop-opacity='0'/></radialGradient></defs>"
    "<rect x='4' y='4' width='56' height='56' rx='14' fill='url(#a)'/>"
    "<circle cx='32' cy='30' r='22' fill='url(#b)' opacity='0.5'/>"
    "<g fill='none' stroke='#fff' stroke-width='4' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M18 34l10 10 18-22'/></g>"
    "<path d='M14 50a18 6 0 0 0 36 0' fill='none' stroke='#fff' stroke-opacity='0.5' stroke-width='2'/>"
    "</svg>";

static void shapes_sheet(const char *dir, gfx_font *ui)
{
    gfx_surface *s = gfx_surface_create(900, 700);
    gfx_canvas c;
    gfx_canvas_init(&c, s);
    /* wallpaper-like gradient: only a few levels over the whole height */
    gfx_path *all = gfx_path_create();
    gfx_path_rect(all, gfx_rectf_make(0, 0, 900, 700));
    gfx_paint wall = gfx_paint_linear(0, 0, GFX_RGB(0x3d, 0x5a, 0x80), 900, 700, GFX_RGB(0x29, 0x3f, 0x5e));
    gfx_fill_path(&c, all, &wall, GFX_NONZERO);
    gfx_paint glow = gfx_paint_radial(680, 120, 420, GFX_RGBA(0xff, 0xc8, 0x8a, 150), GFX_RGBA(0xff, 0xc8, 0x8a, 0));
    gfx_fill_path(&c, all, &glow, GFX_NONZERO);
    gfx_path_destroy(all);

    window(&c, ui, 40, 40, 420, 240, "Документ — Luma");

    /* translucent panel: blur what is behind, then tint */
    gfx_rect panel = gfx_rect_make(500, 60, 340, 180);
    gfx_path *pp = gfx_path_create();
    gfx_path_smooth_rrect(pp, gfx_rectf_make(500, 60, 340, 180), 18);
    gfx_shadow(&c, gfx_rectf_make(500, 70, 340, 180), 18, 40, GFX_RGBA(0, 0, 0, 80), true);
    gfx_surface *back = gfx_surface_create(panel.w, panel.h);
    gfx_copy(back, 0, 0, s, panel);
    gfx_blur(back, gfx_rect_make(0, 0, panel.w, panel.h), 24);
    gfx_adjust(back, gfx_rect_make(0, 0, panel.w, panel.h), 1.6f, 0.04f);
    gfx_save(&c);
    gfx_clip_path(&c, pp);
    gfx_draw_image(&c, back, NULL, gfx_rectf_make(500, 60, 340, 180), GFX_NEAREST);
    gfx_fill_rect(&c, gfx_rectf_make(500, 60, 340, 180), GFX_RGBA(255, 255, 255, 60));
    gfx_restore(&c);
    gfx_paint edge = gfx_paint_color(GFX_RGBA(255, 255, 255, 90));
    gfx_stroke_path(&c, pp, &edge, 1, GFX_CAP_BUTT, GFX_JOIN_ROUND);
    gfx_draw_text(&c, ui, 15, 524, 98, "Translucent panel", -1, GFX_RGB(255, 255, 255));
    gfx_draw_text(&c, ui, 12, 524, 120, "blur 24, saturation 1.6, hollow shadow", -1, GFX_RGBA(255, 255, 255, 200));
    gfx_surface_destroy(back);
    gfx_path_destroy(pp);

    /* strokes: caps, joins, thin lines */
    gfx_fill_rrect(&c, gfx_rectf_make(40, 320, 420, 340), 14, GFX_RGB(0xfa, 0xfa, 0xfb));
    static const gfx_cap caps[] = {GFX_CAP_BUTT, GFX_CAP_ROUND, GFX_CAP_SQUARE};
    static const gfx_join joins[] = {GFX_JOIN_MITER, GFX_JOIN_ROUND, GFX_JOIN_BEVEL};
    for (int i = 0; i < 3; i++) {
        gfx_path *p = gfx_path_create();
        gfx_paint ink = gfx_paint_color(GFX_RGB(0x25, 0x63, 0xeb));
        gfx_path_move(p, 70 + i * 130.0f, 400);
        gfx_path_line(p, 110 + i * 130.0f, 345);
        gfx_path_line(p, 150 + i * 130.0f, 400);
        gfx_stroke_path(&c, p, &ink, 14, caps[i], joins[i]);
        gfx_paint thin = gfx_paint_color(GFX_RGB(255, 255, 255));
        gfx_stroke_path(&c, p, &thin, 1, GFX_CAP_BUTT, GFX_JOIN_MITER);
        gfx_path_destroy(p);
    }
    for (int i = 0; i < 12; i++) {
        float a = (float)i * 3.14159265f / 12;
        gfx_line(&c, 130 + cosf(a) * 60, 500 + sinf(a) * 60, 130 - cosf(a) * 60, 500 - sinf(a) * 60,
                 0.5f + (float)i * 0.25f, GFX_RGB(0x1a, 0x1a, 0x1e));
    }
    gfx_path *curve = gfx_path_create();
    gfx_path_svg(curve, "M230 560 C 260 420, 330 620, 360 470 S 430 440 440 560");
    gfx_paint grad = gfx_paint_linear(230, 0, GFX_RGB(0xf9, 0x73, 0x16), 440, 0, GFX_RGB(0xdb, 0x27, 0x77));
    gfx_stroke_path(&c, curve, &grad, 6, GFX_CAP_ROUND, GFX_JOIN_ROUND);
    gfx_path_destroy(curve);
    gfx_path *star = gfx_path_create();
    gfx_path_svg(star, "M300 590l12 34h36l-29 22 11 35-30-21-30 21 11-35-29-22h36z");
    gfx_paint gold = gfx_paint_linear(0, 590, GFX_RGB(0xfd, 0xe0, 0x47), 0, 680, GFX_RGB(0xf5, 0x9e, 0x0b));
    gfx_fill_path(&c, star, &gold, GFX_NONZERO);
    gfx_paint brown = gfx_paint_color(GFX_RGB(0xb4, 0x53, 0x09));
    gfx_stroke_path(&c, star, &brown, 1.5f, GFX_CAP_BUTT, GFX_JOIN_ROUND);
    gfx_path_destroy(star);
    for (int i = 0; i < 6; i++)
        gfx_stroke_rrect(&c, gfx_rectf_make(60.5f + i * 22.0f, 590.5f, 16, 40), 4, 0.5f + i * 0.5f,
                         GFX_RGB(0x16, 0xa3, 0x4a));
    gfx_draw_text(&c, ui, 11, 60, 652, "caps, joins, hairlines, curves", -1, GFX_RGB(0x66, 0x66, 0x70));

    /* icons at several sizes, rotated drawing, clipped image */
    gfx_svg *icon = gfx_svg_parse(icon_svg, sizeof(icon_svg) - 1);
    gfx_fill_rrect(&c, gfx_rectf_make(500, 320, 340, 340), 14, GFX_RGBA(255, 255, 255, 235));
    if (icon) {
        static const float isz[] = {16, 24, 32, 48, 64, 96};
        float x = 520;
        for (int i = 0; i < 6; i++) {
            gfx_svg_draw(&c, icon, gfx_rectf_make(x, 440 - isz[i], isz[i], isz[i]), 0);
            x += isz[i] + 10;
        }
        gfx_save(&c);
        gfx_translate(&c, 600, 560);
        gfx_rotate(&c, -0.35f);
        gfx_svg_draw(&c, icon, gfx_rectf_make(-48, -48, 96, 96), 0);
        gfx_draw_text(&c, ui, 14, -40, 70, "rotated text", -1, GFX_RGB(0x1a, 0x1a, 0x1e));
        gfx_restore(&c);
        gfx_svg_destroy(icon);
    }
    /* image scaling: the sheet itself, shrunk smoothly into a rounded clip */
    gfx_surface *copy = gfx_surface_create(420, 240);
    gfx_copy(copy, 0, 0, s, gfx_rect_make(40, 40, 420, 240));
    gfx_save(&c);
    gfx_clip_rrect(&c, gfx_rectf_make(700, 500, 126, 72), 10);
    gfx_draw_image(&c, copy, NULL, gfx_rectf_make(700, 500, 126, 72), GFX_SMOOTH);
    gfx_restore(&c);
    gfx_stroke_rrect(&c, gfx_rectf_make(700.5f, 500.5f, 125, 71), 9.5f, 1, GFX_RGBA(0, 0, 0, 60));
    gfx_surface_destroy(copy);
    gfx_canvas_finish(&c);
    save(s, dir, "shapes.png");
    gfx_surface_destroy(s);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: sheet <output directory> <ui font> [mono font]\n");
        return 2;
    }
    gfx_font *ui = gfx_font_load(argv[2]), *mono = argc > 3 ? gfx_font_load(argv[3]) : NULL;
    if (!ui) {
        fprintf(stderr, "cannot load %s\n", argv[2]);
        return 1;
    }
    text_sheet(argv[1], ui, mono, false);
    text_sheet(argv[1], ui, mono, true);
    shapes_sheet(argv[1], ui);
    gfx_font_release(ui);
    gfx_font_release(mono);
    return 0;
}
