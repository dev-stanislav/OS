/* UTF-8, fonts, shaping, glyph rendering and text layout. */
#include "test.h"

static gfx_font *font(bool gpos)
{
    size_t size;
    const uint8_t *data = test_font_data(&size, gpos);
    return gfx_font_from_memory(data, size);
}

static gfx_surface *canvas_new(gfx_canvas *c, int w, int h)
{
    gfx_surface *s = gfx_surface_create(w, h);
    gfx_canvas_init(c, s);
    return s;
}
static void canvas_free(gfx_canvas *c)
{
    gfx_canvas_finish(c);
    gfx_surface_destroy(c->target);
}
static unsigned alpha_at(const gfx_canvas *c, int x, int y) { return px_at(c->target, x, y) >> 24; }
static double area_in(const gfx_surface *s, int x0, int y0, int x1, int y1)
{
    double sum = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) sum += px_at(s, x, y) >> 24;
    return sum / 255;
}

TEST(text_utf8)
{
    static const char text[] = "a\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80z";
    int off = 0;
    CHECK_EQ(gfx_utf8_next(text, -1, &off), 'a');
    CHECK_EQ(gfx_utf8_next(text, -1, &off), 0xe9);
    CHECK_EQ(gfx_utf8_next(text, -1, &off), 0x20ac);
    CHECK_EQ(gfx_utf8_next(text, -1, &off), 0x1f600);
    CHECK_EQ(off, 10);
    CHECK_EQ(gfx_utf8_next(text, -1, &off), 'z');
    CHECK_EQ(gfx_utf8_next(text, -1, &off), 0);
    CHECK_EQ(off, 11);
    off = 0;
    CHECK_EQ(gfx_utf8_next(text, 1, &off), 'a');
    CHECK_EQ(gfx_utf8_next(text, 1, &off), 0);
    off = 1;
    CHECK_EQ(gfx_utf8_next(text, 2, &off), 0xfffd);     /* cut in the middle */
    CHECK_EQ(off, 2);
    CHECK_EQ(gfx_utf8_prev(text, 11), 10);
    CHECK_EQ(gfx_utf8_prev(text, 10), 6);
    CHECK_EQ(gfx_utf8_prev(text, 6), 3);
    CHECK_EQ(gfx_utf8_prev(text, 3), 1);
    CHECK_EQ(gfx_utf8_prev(text, 1), 0);
    CHECK_EQ(gfx_utf8_prev(text, 0), 0);
    /* invalid sequences: one replacement character per bad byte, never stuck */
    static const char *const bad[] = {"\x80", "\xc0\x80", "\xe0\x80\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80",
                                      "\xff", "\xc3", "\xe2\x82", "\xf8\x88\x80\x80\x80"};
    for (int i = 0; i < GFX_COUNT(bad); i++) {
        int n = 0;
        off = 0;
        for (uint32_t c; (c = gfx_utf8_next(bad[i], -1, &off)) != 0; n++) CHECK_EQ(c, 0xfffd);
        CHECK_EQ(off, (int)strlen(bad[i]));
        CHECK(n >= 1);
    }
    char buf[4];
    CHECK_EQ(gfx_utf8_encode('a', buf), 1);
    CHECK_EQ(gfx_utf8_encode(0xe9, buf), 2);
    CHECK(!memcmp(buf, "\xc3\xa9", 2));
    CHECK_EQ(gfx_utf8_encode(0x20ac, buf), 3);
    CHECK(!memcmp(buf, "\xe2\x82\xac", 3));
    CHECK_EQ(gfx_utf8_encode(0x1f600, buf), 4);
    CHECK(!memcmp(buf, "\xf0\x9f\x98\x80", 4));
    CHECK_EQ(gfx_utf8_encode(0xd800, buf), 3);          /* surrogate: U+FFFD */
    CHECK(!memcmp(buf, "\xef\xbf\xbd", 3));
    for (uint32_t cp = 1; cp < 0x110000; cp += 97) {    /* round trip */
        if (cp >= 0xd800 && cp < 0xe000) continue;
        int n = gfx_utf8_encode(cp, buf);
        off = 0;
        CHECK_EQ(gfx_utf8_next(buf, n, &off), cp);
        CHECK_EQ(off, n);
    }
}

TEST(text_font_tables)
{
    for (int gpos = 0; gpos < 2; gpos++) {
        gfx_font *f = font(gpos);
        CHECK(f != NULL);
        if (!f) return;
        gfx_font_metrics m = gfx_font_measure(f, 10);
        CHECK_NEAR(m.ascent, 8, 1e-5);
        CHECK_NEAR(m.descent, 2, 1e-5);
        CHECK_NEAR(m.line_gap, 1, 1e-5);
        CHECK_NEAR(m.x_height, 5, 1e-5);
        CHECK_NEAR(m.cap_height, 7, 1e-5);
        CHECK(gfx_font_has_glyph(f, 'A') && gfx_font_has_glyph(f, 'B') && gfx_font_has_glyph(f, 0x416));
        CHECK(gfx_font_has_glyph(f, 0x1f600));          /* format 12 is preferred */
        CHECK(!gfx_font_has_glyph(f, 'Z') && !gfx_font_has_glyph(f, 0) && !gfx_font_has_glyph(f, 0x10ffff));
        CHECK_EQ(gfx_font_has_glyph(f, 0x2026), gpos);
        CHECK_EQ(gfx_font_glyph(f, 'A'), 1);
        CHECK_EQ(gfx_font_glyph(f, 'B'), 5);
        CHECK_EQ(gfx_font_glyph(f, 0x1f600), 9);
        CHECK_NEAR(gfx_font_advance(f, 1), 600, 0);
        CHECK_NEAR(gfx_font_advance(f, 500), 700, 0);   /* beyond the table: the last entry */
        CHECK_NEAR(gfx_font_kerning(f, 1, 2), -100, 0);
        CHECK_NEAR(gfx_font_kerning(f, 2, 1), -80, 0);
        CHECK_NEAR(gfx_font_kerning(f, 1, 2), -100, 0); /* from the pair cache */
        CHECK_NEAR(gfx_font_kerning(f, 2, 4), gpos ? -40 : 0, 0);
        CHECK_NEAR(gfx_font_kerning(f, 1, 1), 0, 0);
        CHECK_NEAR(gfx_font_kerning(f, 4, 2), 0, 0);
        float box[4];
        CHECK(gfx_font_glyph_box(f, 5, box));
        CHECK(box[0] == 100 && box[1] == 0 && box[2] == 850 && box[3] == 700);
        CHECK(!gfx_font_glyph_box(f, 3, box));
        gfx_font_release(f);
    }
    gfx_font_release(NULL);
    CHECK(!gfx_font_from_memory("garbage", 7));
    CHECK(!gfx_font_from_memory(NULL, 100));
    CHECK(!gfx_font_load("/nonexistent/font.ttf"));
}

/* The cmap format 4 path alone: cut the format 12 subtable out of the directory. */
TEST(text_cmap_format4)
{
    size_t size;
    const uint8_t *data = test_font_data(&size, false);
    uint8_t *copy = malloc(size);
    memcpy(copy, data, size);
    for (size_t i = 12; i < 12 + 9 * 16; i += 16)
        if (!memcmp(copy + i, "cmap", 4)) {
            uint32_t off = (uint32_t)copy[i + 8] << 24 | (uint32_t)copy[i + 9] << 16 | (uint32_t)copy[i + 10] << 8 | copy[i + 11];
            copy[off + 3] = 1;                          /* one encoding record */
        }
    gfx_font *f = gfx_font_from_memory(copy, size);
    CHECK(f != NULL);
    if (f) {
        CHECK_EQ(gfx_font_glyph(f, 'A'), 1);            /* through the glyph id array */
        CHECK_EQ(gfx_font_glyph(f, 'B'), 5);
        CHECK_EQ(gfx_font_glyph(f, 'V'), 2);
        CHECK_EQ(gfx_font_glyph(f, 0x416), 11);
        CHECK_EQ(gfx_font_glyph(f, ' '), 3);
        CHECK_EQ(gfx_font_glyph(f, 'C'), 0);
        CHECK_EQ(gfx_font_glyph(f, 0x1f), 0);
        CHECK_EQ(gfx_font_glyph(f, 0xffff), 0);
        CHECK_EQ(gfx_font_glyph(f, 0x1f600), 0);
        gfx_font_release(f);
    }
    free(copy);
}

TEST(text_glyph_pixels)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 64, 40);
    gfx_font *f = font(false);
    /* A at size 10 is a 4 x 7 pixel block starting one pixel right of the pen */
    float adv = gfx_draw_text(&c, f, 10, 10, 20, "A", -1, 0xffffffff);
    CHECK_NEAR(adv, 6, 1e-5);
    for (int y = 0; y < 40; y++)
        for (int x = 0; x < 64; x++)
            CHECK_EQ(alpha_at(&c, x, y), x >= 11 && x < 15 && y >= 13 && y < 20 ? 255 : 0);
    /* a quarter pixel to the right: the columns at both ends share the block */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 40), 0);
    gfx_draw_text(&c, f, 10, 10.25f, 20, "A", -1, 0xff000000);
    CHECK_EQ(alpha_at(&c, 11, 15), 191);
    CHECK_EQ(alpha_at(&c, 12, 15), 255);
    CHECK_EQ(alpha_at(&c, 15, 15), 64);
    CHECK_NEAR(test_alpha_area(s), 28, 0.02);
    /* positions are rounded to quarter pixels, the baseline to whole pixels */
    gfx_surface *other = gfx_surface_create(64, 40);
    gfx_canvas oc;
    gfx_canvas_init(&oc, other);
    gfx_draw_text(&oc, f, 10, 10.3f, 20.4f, "A", -1, 0xff000000);
    CHECK_EQ(memcmp(s->pixels, other->pixels, 64 * 40 * 4), 0);
    gfx_clear(other, gfx_rect_make(0, 0, 64, 40), 0);
    gfx_draw_text(&oc, f, 10, 10.25f, 20.6f, "A", -1, 0xff000000);
    CHECK_EQ(px_at(other, 12, 20) >> 24, 255);          /* one row lower */
    CHECK_EQ(px_at(other, 12, 13) >> 24, 0);
    gfx_canvas_finish(&oc);
    gfx_surface_destroy(other);
    /* outlines: triangle, quadratic corners, implied points, composite */
    static const struct { const char *text; double area; } shapes[] = {
        {"V", 21.0}, {"o", 25.0}, {"c", 13.3333}, {"B", 28.0 + 7.0}, {"x", 20.0}, {"\xf0\x9f\x98\x80", 64.0}};
    /* curves of a few pixels are two or three chords: within half a percent */
    for (int i = 0; i < GFX_COUNT(shapes); i++) {
        gfx_clear(s, gfx_rect_make(0, 0, 64, 40), 0);
        gfx_draw_text(&c, f, 10, 10, 20, shapes[i].text, -1, 0xff000000);
        CHECK_NEAR(test_alpha_area(s), shapes[i].area, 0.08);
    }
    /* the second component of B: half size, at 650..850 units */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 40), 0);
    gfx_draw_text(&c, f, 20, 10, 30, "B", -1, 0xff000000);
    CHECK_NEAR(area_in(s, 23, 23, 27, 30), 28, 0.01);
    CHECK_EQ(alpha_at(&c, 22, 25), 0);
    CHECK_EQ(alpha_at(&c, 27, 25), 0);
    /* a missing character draws the hollow .notdef box and advances */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 40), 0);
    adv = gfx_draw_text(&c, f, 20, 10, 30, "Z", -1, 0xff000000);
    CHECK_NEAR(adv, 10, 1e-4);
    CHECK(test_alpha_area(s) > 20 && test_alpha_area(s) < 80);
    CHECK_EQ(alpha_at(&c, 15, 23), 0);                  /* hollow */
    CHECK(alpha_at(&c, 12, 23) > 100);                  /* left bar */
    /* clipped drawing only touches the clip */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 40), 0);
    gfx_save(&c);
    gfx_clip_rect(&c, gfx_rectf_make(12, 14, 2, 3));
    gfx_draw_text(&c, f, 10, 10, 20, "AAAA", -1, 0xff000000);
    gfx_restore(&c);
    CHECK_NEAR(test_alpha_area(s), 6, 0.001);
    gfx_draw_text(&c, f, 10, -500, 20, "AAAA", -1, 0xff000000);
    gfx_draw_text(&c, f, 10, 10, 2000, "AAAA", -1, 0xff000000);
    gfx_draw_text(&c, f, 10, 62, 39, "AAAA", -1, 0xff000000);
    gfx_draw_text(&c, f, 10, 1e30f, 1e30f, "A", -1, 0xff000000);
    gfx_draw_text(&c, f, 0, 10, 20, "A", -1, 0xff000000);
    gfx_draw_text(&c, f, NAN, 10, 20, "A", -1, 0xff000000);
    gfx_draw_text(&c, f, 1e9f, 10, 20, "A", -1, 0xff000000);
    gfx_draw_text(&c, NULL, 10, 10, 20, "A", -1, 0xff000000);
    gfx_draw_text(&c, f, 10, 10, 20, NULL, -1, 0xff000000);
    gfx_font_release(f);
    canvas_free(&c);
}

TEST(text_transformed)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 80, 80);
    gfx_font *f = font(false);
    /* scaled: the same as a larger size */
    gfx_save(&c);
    gfx_scale_by(&c, 2, 2);
    gfx_draw_text(&c, f, 10, 5, 10, "A", -1, 0xff000000);
    gfx_restore(&c);
    CHECK_NEAR(test_alpha_area(s), 112, 0.01);
    CHECK_EQ(alpha_at(&c, 12, 6), 255);
    CHECK_EQ(alpha_at(&c, 19, 19), 255);
    CHECK_EQ(alpha_at(&c, 20, 19), 0);
    /* rotated: goes through the path code, same area */
    gfx_clear(s, gfx_rect_make(0, 0, 80, 80), 0);
    gfx_save(&c);
    gfx_translate(&c, 40, 40);
    gfx_rotate(&c, 0.5f);
    gfx_draw_text(&c, f, 20, -10, 10, "AV", -1, 0xff000000);
    gfx_restore(&c);
    CHECK_NEAR(test_alpha_area(s), 112 + 84, 0.3);
    /* large sizes are not cached but look the same */
    gfx_clear(s, gfx_rect_make(0, 0, 80, 80), 0);
    gfx_draw_text(&c, f, 500, -40, 400, "A", -1, 0xff000000);
    CHECK_EQ(alpha_at(&c, 9, 60), 0);
    CHECK_EQ(alpha_at(&c, 10, 60), 255);
    CHECK_EQ(alpha_at(&c, 79, 79), 255);
    CHECK_EQ(alpha_at(&c, 40, 49), 0);
    CHECK_EQ(alpha_at(&c, 40, 50), 255);
    gfx_font_release(f);
    canvas_free(&c);
}

TEST(text_measure)
{
    gfx_font *f = font(false), *g = font(true);
    CHECK_NEAR(gfx_text_width(f, 10, "A", -1), 6, 1e-5);
    CHECK_NEAR(gfx_text_width(f, 10, "AV", -1), 11, 1e-5);            /* kern table */
    CHECK_NEAR(gfx_text_width(g, 10, "AV", -1), 11, 1e-5);            /* GPOS pairs */
    CHECK_NEAR(gfx_text_width(f, 10, "VA", -1), 11.2, 1e-5);
    CHECK_NEAR(gfx_text_width(g, 10, "VA", -1), 11.2, 1e-5);          /* GPOS classes, extension */
    CHECK_NEAR(gfx_text_width(f, 10, "Vo", -1), 12, 1e-5);
    CHECK_NEAR(gfx_text_width(g, 10, "Vo", -1), 11.6, 1e-5);
    CHECK_NEAR(gfx_text_width(f, 10, "A V", -1), 14.5, 1e-5);         /* no pair across the space */
    CHECK_NEAR(gfx_text_width(f, 20, "AVA", -1), 2 * (18 - 1 - 0.8), 1e-4);
    CHECK_NEAR(gfx_text_width(f, 10, "AVAVAV", 2), 11, 1e-5);         /* explicit length */
    CHECK_NEAR(gfx_text_width(f, 10, "", -1), 0, 0);
    CHECK_NEAR(gfx_text_width(f, 10, NULL, -1), 0, 0);
    CHECK_NEAR(gfx_text_width(NULL, 10, "A", -1), 0, 0);
    CHECK_NEAR(gfx_text_width(f, -3, "A", -1), 0, 0);
    /* joiners, marks and control characters take no room and do not break pairs */
    CHECK_NEAR(gfx_text_width(f, 10, "A\xe2\x80\x8dV", -1), 11, 1e-5);
    CHECK_NEAR(gfx_text_width(f, 10, "A\xef\xb8\x8fV\xc2\xad", -1), 11, 1e-5);
    CHECK_NEAR(gfx_text_width(f, 10, "A\xcc\x81V", -1), 11, 1e-5);
    CHECK_NEAR(gfx_text_width(f, 10, "A\nV\r", -1), 11, 1e-5);
    /* tabs: every eight spaces (20 pixels here) */
    CHECK_NEAR(gfx_text_width(f, 10, "\t", -1), 20, 1e-4);
    CHECK_NEAR(gfx_text_width(f, 10, "A\tA", -1), 26, 1e-4);
    CHECK_NEAR(gfx_text_width(f, 10, "AAAA\tA", -1), 46, 1e-4);        /* 24 is past the stop at 20 */
    CHECK_NEAR(gfx_text_width(f, 10, "\t\t", -1), 40, 1e-4);
    /* missing characters: the .notdef advance; invalid UTF-8: one U+FFFD each */
    CHECK_NEAR(gfx_text_width(f, 10, "Z", -1), 5, 1e-5);
    CHECK_NEAR(gfx_text_width(f, 10, "\xff\xfe", -1), 10, 1e-5);
    /* fallback: the second font supplies U+2026, measured with its own metrics */
    CHECK_NEAR(gfx_text_width(f, 10, "\xe2\x80\xa6", -1), 5, 1e-5);
    gfx_font_set_fallback(f, g);
    CHECK(gfx_font_has_glyph(f, 0x2026));
    CHECK_NEAR(gfx_text_width(f, 10, "A\xe2\x80\xa6", -1), 13, 1e-5);
    gfx_font_set_fallback(g, f);                        /* a cycle is refused */
    CHECK(!gfx_font_has_glyph(g, 0x3042));
    gfx_font_set_fallback(f, NULL);
    CHECK(!gfx_font_has_glyph(f, 0x2026));
    gfx_font_set_fallback(f, g);
    gfx_font_release(g);                                /* the chain keeps it alive */
    CHECK_NEAR(gfx_text_width(f, 10, "\xe2\x80\xa6", -1), 7, 1e-5);
    gfx_font_release(f);
}

TEST(text_marks)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 40, 40);
    gfx_font *f = font(false);
    /* the mark (a 1 pixel square) is centred on the base and lifted above it */
    float adv = gfx_draw_text(&c, f, 10, 10, 30, "A\xcc\x81", -1, 0xff000000);
    CHECK_NEAR(adv, 6, 1e-5);
    CHECK_NEAR(test_alpha_area(s), 28 + 1, 0.02);
    CHECK_NEAR(area_in(s, 0, 0, 40, 23), 1, 0.02);      /* above the top of A at 23 */
    CHECK_NEAR(area_in(s, 12, 0, 14, 23), 1, 0.02);     /* over the middle of the advance box */
    /* without a base it is drawn at the pen */
    gfx_clear(s, gfx_rect_make(0, 0, 40, 40), 0);
    gfx_draw_text(&c, f, 10, 10, 30, "\xcc\x81", -1, 0xff000000);
    CHECK_NEAR(area_in(s, 10, 23, 11, 25), 1, 0.02);
    gfx_font_release(f);
    canvas_free(&c);
}

TEST(text_carets)
{
    gfx_font *f = font(false);
    static const char t[] = "AV A";
    CHECK_NEAR(gfx_text_x_at(f, 10, t, -1, 0), 0, 1e-5);
    CHECK_NEAR(gfx_text_x_at(f, 10, t, -1, 1), 5, 1e-5);       /* where the kerned V starts */
    CHECK_NEAR(gfx_text_x_at(f, 10, t, -1, 2), 11, 1e-5);
    CHECK_NEAR(gfx_text_x_at(f, 10, t, -1, 3), 13.5, 1e-5);
    CHECK_NEAR(gfx_text_x_at(f, 10, t, -1, 4), 19.5, 1e-5);
    CHECK_NEAR(gfx_text_x_at(f, 10, t, -1, 99), 19.5, 1e-5);
    CHECK_EQ(gfx_text_index_at(f, 10, t, -1, -5), 0);
    CHECK_EQ(gfx_text_index_at(f, 10, t, -1, 2.4f), 0);
    CHECK_EQ(gfx_text_index_at(f, 10, t, -1, 2.6f), 1);
    CHECK_EQ(gfx_text_index_at(f, 10, t, -1, 7.9f), 1);
    CHECK_EQ(gfx_text_index_at(f, 10, t, -1, 8.1f), 2);
    CHECK_EQ(gfx_text_index_at(f, 10, t, -1, 12.5f), 3);
    CHECK_EQ(gfx_text_index_at(f, 10, t, -1, 16.4f), 3);
    CHECK_EQ(gfx_text_index_at(f, 10, t, -1, 16.6f), 4);
    CHECK_EQ(gfx_text_index_at(f, 10, t, -1, 1000), 4);
    CHECK_EQ(gfx_text_index_at(f, 10, "", -1, 5), 0);
    /* multi-byte characters and marks: carets only at cluster starts */
    static const char u[] = "\xd0\x96" "A\xcc\x81" "A";         /* Ж A+mark A */
    CHECK_EQ(gfx_text_index_at(f, 10, u, -1, 3.4f), 0);
    CHECK_EQ(gfx_text_index_at(f, 10, u, -1, 3.6f), 2);
    CHECK_EQ(gfx_text_index_at(f, 10, u, -1, 9.9f), 2);
    CHECK_EQ(gfx_text_index_at(f, 10, u, -1, 10.1f), 5);
    CHECK_EQ(gfx_text_index_at(f, 10, u, -1, 100), 6);
    CHECK_NEAR(gfx_text_x_at(f, 10, u, -1, 2), 7, 1e-5);
    CHECK_NEAR(gfx_text_x_at(f, 10, u, -1, 3), 13, 1e-5);       /* inside the cluster: its end */
    CHECK_NEAR(gfx_text_x_at(f, 10, u, -1, 5), 13, 1e-5);
    for (int i = 0; i <= 4; i++)                                /* round trip */
        CHECK_EQ(gfx_text_index_at(f, 10, t, -1, gfx_text_x_at(f, 10, t, -1, i) + 0.01f), i);
    gfx_font_release(f);
}

TEST(text_wrap)
{
    gfx_font *f = font(false);
    gfx_text_line l[8];
    int n = gfx_text_wrap(f, 10, "AAAA AAAA AAAA", -1, 55, l, 8);
    CHECK_EQ(n, 2);
    CHECK(l[0].start == 0 && l[0].length == 9 && l[1].start == 10 && l[1].length == 4);
    CHECK_NEAR(l[0].width, 50.5, 1e-4);
    CHECK_NEAR(l[1].width, 24, 1e-4);
    n = gfx_text_wrap(f, 10, "AAAA AAAA AAAA", -1, 1000, l, 8);
    CHECK_EQ(n, 1);
    CHECK_EQ(l[0].length, 14);
    /* a word longer than the line is split */
    n = gfx_text_wrap(f, 10, "AAAAAAAAAA", -1, 25, l, 8);
    CHECK_EQ(n, 3);
    CHECK(l[0].length == 4 && l[1].start == 4 && l[1].length == 4 && l[2].start == 8 && l[2].length == 2);
    /* a break is allowed after a hyphen, which stays on the first line */
    n = gfx_text_wrap(f, 10, "AAA-AAA", -1, 25, l, 8);
    CHECK_EQ(n, 2);
    CHECK(l[0].length == 4 && l[1].start == 4 && l[1].length == 3);
    CHECK_NEAR(l[0].width, 21, 1e-4);
    /* newlines, also empty lines and a final one */
    n = gfx_text_wrap(f, 10, "A\n\nAA", -1, 100, l, 8);
    CHECK_EQ(n, 3);
    CHECK(l[0].length == 1 && l[1].start == 2 && l[1].length == 0 && l[2].start == 3 && l[2].length == 2);
    n = gfx_text_wrap(f, 10, "A\n", -1, 100, l, 8);
    CHECK_EQ(n, 2);
    CHECK(l[1].start == 2 && l[1].length == 0);
    CHECK_EQ(gfx_text_wrap(f, 10, "", -1, 100, l, 8), 0);
    /* Cyrillic: two bytes per letter */
    n = gfx_text_wrap(f, 10, "\xd0\x96\xd0\x96 \xd0\x96\xd0\x96", -1, 20, l, 8);
    CHECK_EQ(n, 2);
    CHECK(l[0].start == 0 && l[0].length == 4 && l[1].start == 5 && l[1].length == 4);
    CHECK_NEAR(l[0].width, 14, 1e-4);
    /* spaces at a break and at the end do not count */
    n = gfx_text_wrap(f, 10, "AA   ", -1, 100, l, 8);
    CHECK_EQ(n, 1);
    CHECK_EQ(l[0].length, 2);
    CHECK_NEAR(l[0].width, 12, 1e-4);
    n = gfx_text_wrap(f, 10, "AAAA    AAAA", -1, 30, l, 8);
    CHECK_EQ(n, 2);
    CHECK(l[0].length == 4 && l[1].start == 8 && l[1].length == 4);
    /* more lines than space: all are counted, only `max` stored; tiny widths end */
    n = gfx_text_wrap(f, 10, "A A A A A A A A A A A A", -1, 7, l, 3);
    CHECK_EQ(n, 12);
    CHECK_EQ(gfx_text_wrap(f, 10, "AAAA", -1, 0, l, 8), 4);
    CHECK_EQ(gfx_text_wrap(f, 10, "AAAA", -1, -5, NULL, 0), 4);
    CHECK_EQ(gfx_text_wrap(f, 10, "AAAA", -1, NAN, l, 8), 4);
    /* every byte ends up in exactly one line or is a dropped space or newline */
    static const char mixed[] = "AV-AV  \xd0\x96\xd0\x96\nAAAA A-A\xcc\x81 A";
    n = gfx_text_wrap(f, 10, mixed, -1, 17, l, 8);
    CHECK(n >= 4 && n <= 8);
    for (int i = 1; i < GFX_MIN(n, 8); i++) {
        CHECK(l[i].start >= l[i - 1].start + l[i - 1].length);
        CHECK(l[i].start + l[i].length <= (int)sizeof(mixed) - 1);
        CHECK(l[i].width <= 17.01f || l[i].length <= 2);
    }
    gfx_font_release(f);
}

TEST(text_ellipsis_and_box)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 100, 60);
    gfx_font *f = font(false);
    /* fits: drawn as it is */
    float w = gfx_draw_text_ellipsis(&c, f, 10, 5, 20, 30, "AAAAA", -1, 0xff000000, false);
    CHECK_NEAR(w, 30, 1e-4);
    CHECK_NEAR(test_alpha_area(s), 5 * 28, 0.01);
    /* too long: four letters and three dots (this font has no U+2026) */
    gfx_clear(s, gfx_rect_make(0, 0, 100, 60), 0);
    w = gfx_draw_text_ellipsis(&c, f, 10, 5, 20, 30, "AAAAAAAAAA", -1, 0xff000000, false);
    CHECK_NEAR(w, 30, 1e-4);
    CHECK_NEAR(test_alpha_area(s), 4 * 28 + 3, 0.05);
    CHECK_NEAR(area_in(s, 29, 0, 35, 60), 3, 0.05);
    /* middle: both ends are kept */
    gfx_clear(s, gfx_rect_make(0, 0, 100, 60), 0);
    w = gfx_draw_text_ellipsis(&c, f, 10, 5, 20, 30, "AAAAAAVVVV", -1, 0xff000000, true);
    CHECK_NEAR(w, 30, 1e-4);
    CHECK_NEAR(test_alpha_area(s), 2 * 28 + 3 + 2 * 21, 0.1);
    /* too narrow even for the dots: nothing */
    gfx_clear(s, gfx_rect_make(0, 0, 100, 60), 0);
    w = gfx_draw_text_ellipsis(&c, f, 10, 5, 20, 4, "AAAAAAAAAA", -1, 0xff000000, false);
    CHECK_NEAR(w, 0, 0);
    CHECK_NEAR(test_alpha_area(s), 0, 0);
    /* a blank before the dots is dropped */
    w = gfx_draw_text_ellipsis(NULL, f, 10, 5, 20, 33, "AAAA AAAAA", -1, 0xff000000, false);
    CHECK_NEAR(w, 0, 0);
    gfx_clear(s, gfx_rect_make(0, 0, 100, 60), 0);
    w = gfx_draw_text_ellipsis(&c, f, 10, 5, 20, 33, "AAAA AAAAA", -1, 0xff000000, false);
    CHECK_NEAR(w, 30, 1e-4);
    /* with the other font the real ellipsis character is used */
    gfx_font *g = font(true);
    gfx_clear(s, gfx_rect_make(0, 0, 100, 60), 0);
    w = gfx_draw_text_ellipsis(&c, g, 10, 5, 20, 30, "AAAAAAAAAA", -1, 0xff000000, false);
    CHECK_NEAR(w, 18 + 7, 1e-4);
    CHECK_NEAR(test_alpha_area(s), 3 * 28 + 6, 0.01);
    gfx_font_release(g);

    /* text box: natural line height 8 + 2 + 1 */
    gfx_clear(s, gfx_rect_make(0, 0, 100, 60), 0);
    float h = gfx_draw_text_box(&c, f, 10, gfx_rectf_make(5, 4, 55, 50), "AAAA AAAA AAAA", -1, 0xff000000,
                                GFX_ALIGN_LEFT, 0, 0);
    CHECK_NEAR(h, 22, 1e-4);
    CHECK_NEAR(test_alpha_area(s), 12 * 28, 0.2);     /* quarter pixel positions */
    CHECK_EQ(alpha_at(&c, 6, 6), 255);                  /* first line: baseline at 4 + 0.5 + 8 */
    CHECK_EQ(alpha_at(&c, 6, 4), 0);
    CHECK_EQ(alpha_at(&c, 6, 17), 255);                 /* second line 11 lower */
    /* measuring without drawing */
    h = gfx_draw_text_box(NULL, f, 10, gfx_rectf_make(5, 4, 55, 0), "AAAA AAAA AAAA", -1, 0, GFX_ALIGN_LEFT, 0, 0);
    CHECK_NEAR(h, 22, 1e-4);
    /* right and centre alignment */
    gfx_clear(s, gfx_rect_make(0, 0, 100, 60), 0);
    gfx_draw_text_box(&c, f, 10, gfx_rectf_make(5, 4, 55, 50), "AAAA AAAA AAAA", -1, 0xff000000, GFX_ALIGN_RIGHT, 0, 0);
    CHECK_EQ(alpha_at(&c, 58, 17), 255);                /* the short line ends at 60 minus the bearing */
    CHECK_EQ(alpha_at(&c, 36, 17), 0);
    gfx_clear(s, gfx_rect_make(0, 0, 100, 60), 0);
    gfx_draw_text_box(&c, f, 10, gfx_rectf_make(5, 4, 55, 50), "AAAA AAAA AAAA", -1, 0xff000000, GFX_ALIGN_CENTER, 0, 0);
    CHECK_NEAR(area_in(s, 0, 15, 21, 26), 0, 0.01);     /* (55 - 24) / 2 = 15.5 free on the left */
    /* line limit: the last line gets the dots and nothing below is drawn */
    gfx_clear(s, gfx_rect_make(0, 0, 100, 60), 0);
    h = gfx_draw_text_box(&c, f, 10, gfx_rectf_make(5, 4, 55, 50), "AAAA AAAA AAAA", -1, 0xff000000, GFX_ALIGN_LEFT, 0, 1);
    CHECK_NEAR(h, 11, 1e-4);
    CHECK_NEAR(area_in(s, 0, 15, 100, 60), 0, 0.01);
    CHECK(test_alpha_area(s) > 6 * 28 && test_alpha_area(s) < 9 * 28);
    /* limited by the height of the box instead */
    gfx_clear(s, gfx_rect_make(0, 0, 100, 60), 0);
    h = gfx_draw_text_box(&c, f, 10, gfx_rectf_make(5, 4, 55, 12), "AAAA AAAA AAAA", -1, 0xff000000, GFX_ALIGN_LEFT, 0, 0);
    CHECK_NEAR(h, 11, 1e-4);
    CHECK_NEAR(area_in(s, 0, 15, 100, 60), 0, 0.01);
    /* explicit line height in pixels, and as a factor of the size */
    h = gfx_draw_text_box(NULL, f, 10, gfx_rectf_make(0, 0, 55, 0), "AAAA AAAA AAAA", -1, 0, GFX_ALIGN_LEFT, 16, 0);
    CHECK_NEAR(h, 32, 1e-4);
    h = gfx_draw_text_box(NULL, f, 10, gfx_rectf_make(0, 0, 55, 0), "AAAA AAAA AAAA", -1, 0, GFX_ALIGN_LEFT, 1.5f, 0);
    CHECK_NEAR(h, 30, 1e-4);
    /* a final newline does not add an ellipsis or a line */
    gfx_clear(s, gfx_rect_make(0, 0, 100, 60), 0);
    h = gfx_draw_text_box(&c, f, 10, gfx_rectf_make(5, 4, 90, 50), "AAAA\n", -1, 0xff000000, GFX_ALIGN_LEFT, 0, 1);
    CHECK_NEAR(h, 11, 1e-4);
    CHECK_NEAR(test_alpha_area(s), 4 * 28, 0.01);
    h = gfx_draw_text_box(&c, f, 10, gfx_rectf_make(5, 4, 90, 50), "", -1, 0xff000000, GFX_ALIGN_LEFT, 0, 0);
    CHECK_NEAR(h, 0, 0);
    gfx_font_release(f);
    canvas_free(&c);
}

TEST(text_glyph_cache)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 200, 60), *ref = gfx_surface_create(200, 60);
    gfx_font *f = font(false);
    static const char text[] = "AVoc Bx-.A \xd0\x96 Vo";
    gfx_draw_text(&c, f, 14, 3.5f, 30, text, -1, 0xff102030);
    memcpy(ref->pixels, s->pixels, 200 * 60 * 4);
    /* a cache too small for anything still draws the same */
    gfx_glyph_cache_limit(64);
    for (int round = 0; round < 3; round++) {
        gfx_clear(s, gfx_rect_make(0, 0, 200, 60), 0);
        gfx_draw_text(&c, f, 14, 3.5f, 30, text, -1, 0xff102030);
        CHECK_EQ(memcmp(ref->pixels, s->pixels, 200 * 60 * 4), 0);
    }
    gfx_glyph_cache_limit(0);
    gfx_clear(s, gfx_rect_make(0, 0, 200, 60), 0);
    gfx_draw_text(&c, f, 14, 3.5f, 30, text, -1, 0xff102030);
    CHECK_EQ(memcmp(ref->pixels, s->pixels, 200 * 60 * 4), 0);
    gfx_glyph_cache_limit(2u << 20);
    /* many sizes and positions fill and recycle it */
    for (int i = 0; i < 300; i++)
        gfx_draw_text(&c, f, 8 + (float)(i % 40) * 0.5f, (float)(i % 7) * 0.31f, 40, text, -1, 0xff000000);
    /* releasing a font drops its glyphs; a new font must not see them */
    gfx_font_release(f);
    f = font(true);
    gfx_clear(s, gfx_rect_make(0, 0, 200, 60), 0);
    gfx_draw_text(&c, f, 14, 3.5f, 30, "A", -1, 0xff102030);
    CHECK_NEAR(test_alpha_area(s), 28 * 1.96, 0.05);
    gfx_font_release(f);
    gfx_surface_destroy(ref);
    canvas_free(&c);
}

/* Light text is drawn a little heavier than dark text, never lighter. */
TEST(text_contrast)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 60, 40);
    gfx_font *f = font(false);
    gfx_draw_text(&c, f, 13, 5.25f, 30, "Vo", -1, 0xff000000);
    double dark = test_alpha_area(s);
    gfx_clear(s, gfx_rect_make(0, 0, 60, 40), 0);
    gfx_draw_text(&c, f, 13, 5.25f, 30, "Vo", -1, 0xffffffff);
    double light = test_alpha_area(s);
    CHECK(light > dark * 1.005 && light < dark * 1.25);
    /* fully covered pixels stay full, empty ones empty */
    gfx_clear(s, gfx_rect_make(0, 0, 60, 40), 0);
    gfx_draw_text(&c, f, 10, 10, 20, "A", -1, 0xffffffff);
    CHECK_NEAR(test_alpha_area(s), 28, 0.001);
    gfx_font_release(f);
    canvas_free(&c);
}

TEST(text_real_fonts)
{
    static const char *const samples[] = {
        "The quick brown fox jumps over the lazy dog 0123456789 AVATAR To Wa.",
        "Жебракують філософи при ґанку церкви в Гадячі, ще й шатро їхнє п'яне знаємо",
        "static int f(void) { return a[i] != b->c; } // <=> && ||"};
    for (int which = 0; which < 2; which++) {
        gfx_font *f = test_real_font(which);
        if (!f) return;
        gfx_canvas c;
        gfx_surface *s = canvas_new(&c, 900, 60);
        gfx_font_metrics m = gfx_font_measure(f, 100);
        CHECK(m.ascent > 50 && m.ascent < 130 && m.descent > 5 && m.descent < 50);
        CHECK(m.x_height > 30 && m.x_height < m.cap_height && m.cap_height < m.ascent + 1);
        CHECK(gfx_font_has_glyph(f, 'A') && gfx_font_has_glyph(f, 0x416) && gfx_font_has_glyph(f, 0x457));
        double last = 0;
        for (float size = 8; size <= 40; size += 2.5f) {
            for (int i = 0; i < GFX_COUNT(samples); i++) {
                gfx_clear(s, gfx_rect_make(0, 0, 900, 60), 0);
                float w = gfx_text_width(f, size, samples[i], -1);
                float adv = gfx_draw_text(&c, f, size, 2, 45, samples[i], -1, 0xff000000);
                CHECK_NEAR(adv, w, 1e-3);
                CHECK(w > size * 10);
                /* ink: roughly a tenth to a third of the em boxes */
                double ink = area_in(s, 0, 0, 900, 60);
                CHECK(w > 890 || (ink > w * size * 0.08 && ink < w * size * 0.4));
                if (i == 0) {
                    CHECK(w > last);
                    last = w;
                }
            }
        }
        /* proportional fonts kern AV; all fonts measure the same in both calls */
        float av = gfx_text_width(f, 100, "AV", -1);
        float a = gfx_text_width(f, 100, "A", -1), v = gfx_text_width(f, 100, "V", -1);
        if (which == 0) CHECK(av < a + v - 1);
        else CHECK_NEAR(av, a + v, 0.01);
        if (which == 1) CHECK_NEAR(gfx_text_width(f, 100, "i", -1), gfx_text_width(f, 100, "W", -1), 0.01);
        /* every glyph of the scripts we care about rasterises */
        for (uint32_t cp = 0x20; cp < 0x500; cp++) {
            char buf[4];
            int n = gfx_utf8_encode(cp, buf);
            gfx_draw_text(&c, f, 12 + (float)(cp % 5), (float)(cp % 800), 30, buf, n, 0xff000000);
        }
        gfx_text_line lines[16];
        int n = gfx_text_wrap(f, 13, samples[1], -1, 200, lines, 16);
        CHECK(n >= 2 && n <= 6);
        for (int i = 0; i < GFX_MIN(n, 16); i++) CHECK(lines[i].width <= 200.01f);
        gfx_font_release(f);
        canvas_free(&c);
    }
}
