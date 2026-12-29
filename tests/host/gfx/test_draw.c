/* Rasteriser, canvas, strokes, gradients, clips, shadows, images. */
#include "test.h"

static gfx_surface *canvas_new(gfx_canvas *c, int w, int h, uint32_t background)
{
    gfx_surface *s = gfx_surface_create(w, h);
    gfx_clear(s, gfx_rect_make(0, 0, w, h), background);
    gfx_canvas_init(c, s);
    return s;
}

static void canvas_free(gfx_canvas *c)
{
    gfx_canvas_finish(c);
    gfx_surface_destroy(c->target);
}

static unsigned alpha_at(const gfx_canvas *c, int x, int y) { return px_at(c->target, x, y) >> 24; }

TEST(draw_rect_whole_pixels)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 20, 20, 0);
    gfx_fill_rect(&c, gfx_rectf_make(2, 3, 5, 4), 0xff112233);
    for (int y = 0; y < 20; y++)
        for (int x = 0; x < 20; x++)
            CHECK_EQ(px_at(s, x, y), x >= 2 && x < 7 && y >= 3 && y < 7 ? 0xff112233u : 0u);
    /* clipped by the surface, and completely outside */
    gfx_fill_rect(&c, gfx_rectf_make(-5, -5, 7, 7), 0xffffffff);
    gfx_fill_rect(&c, gfx_rectf_make(18, 18, 50, 50), 0xffffffff);
    gfx_fill_rect(&c, gfx_rectf_make(30, 0, 5, 5), 0xffffffff);
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, -3, 5), 0xffffffff);
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 1e30f, 1e30f), 0);
    CHECK_EQ(px_at(s, 1, 1), 0xffffffff);
    CHECK_EQ(px_at(s, 2, 2), 0);
    CHECK_EQ(px_at(s, 19, 19), 0xffffffff);
    CHECK_EQ(px_at(s, 17, 18), 0);
    /* translucent colour over opaque */
    gfx_fill_rect(&c, gfx_rectf_make(2, 3, 1, 1), 0x80ffffff);
    CHECK_EQ(px_at(s, 2, 3), 0xff000000u | 0x88u << 16 | 0x91u << 8 | 0x99u);
    canvas_free(&c);
}

TEST(draw_rect_fractional)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 10, 10, 0);
    gfx_fill_rect(&c, gfx_rectf_make(1.5f, 2.25f, 3.0f, 2.5f), 0xffffffff);
    /* columns 1 and 4 half, rows: 2 three quarters, 3 full, 4 three quarters */
    CHECK_EQ(alpha_at(&c, 2, 3), 255);
    CHECK_EQ(alpha_at(&c, 1, 3), 128);
    CHECK_EQ(alpha_at(&c, 4, 3), 128);
    CHECK_EQ(alpha_at(&c, 2, 2), 191);
    CHECK_EQ(alpha_at(&c, 2, 4), 191);
    CHECK_EQ(alpha_at(&c, 1, 2), 96);
    CHECK_EQ(alpha_at(&c, 0, 3), 0);
    CHECK_EQ(alpha_at(&c, 5, 3), 0);
    CHECK_EQ(alpha_at(&c, 2, 5), 0);
    CHECK_NEAR(test_alpha_area(s), 7.5, 0.03);
    /* thinner than a pixel */
    gfx_clear(s, gfx_rect_make(0, 0, 10, 10), 0);
    gfx_fill_rect(&c, gfx_rectf_make(3.25f, 3.25f, 0.5f, 0.5f), 0xffffffff);
    CHECK_EQ(alpha_at(&c, 3, 3), 64);
    CHECK_NEAR(test_alpha_area(s), 0.25, 0.005);
    canvas_free(&c);
}

/* The rasteriser's coverage is the exact area, so sums must match geometry. */
TEST(draw_exact_area)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 64, 64, 0);
    gfx_path *p = gfx_path_create();
    gfx_paint white = gfx_paint_color(0xffffffff);
    /* triangle cutting pixels exactly through their corners */
    gfx_path_move(p, 10, 10);
    gfx_path_line(p, 30, 10);
    gfx_path_line(p, 10, 30);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 200.0, 0.2);
    CHECK_EQ(alpha_at(&c, 10, 10), 255);
    CHECK_EQ(alpha_at(&c, 29, 10), 128);                /* half a pixel */
    CHECK_EQ(alpha_at(&c, 20, 19), 128);
    CHECK_EQ(alpha_at(&c, 20, 20), 0);
    CHECK_EQ(alpha_at(&c, 19, 19), 255);
    /* arbitrary triangle */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_path_reset(p);
    gfx_path_move(p, 3.3f, 5.7f);
    gfx_path_line(p, 51.9f, 17.2f);
    gfx_path_line(p, 22.4f, 60.1f);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    double area = 0.5 * fabs((51.9 - 3.3) * (60.1 - 5.7) - (22.4 - 3.3) * (17.2 - 5.7));
    CHECK_NEAR(test_alpha_area(s), area, area * 0.002);
    /* the same the other way round */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_path_reset(p);
    gfx_path_move(p, 3.3f, 5.7f);
    gfx_path_line(p, 22.4f, 60.1f);
    gfx_path_line(p, 51.9f, 17.2f);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), area, area * 0.002);
    /* circle */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_fill_circle(&c, 32.3f, 31.6f, 20.5f, 0xffffffff);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 20.5 * 20.5, 2.0);
    CHECK_EQ(alpha_at(&c, 32, 32), 255);
    CHECK_EQ(alpha_at(&c, 1, 1), 0);
    gfx_path_destroy(p);
    canvas_free(&c);
}

TEST(draw_fill_rules)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 32, 32, 0);
    gfx_path *p = gfx_path_create();
    gfx_paint white = gfx_paint_color(0xffffffff);
    gfx_path_rect(p, gfx_rectf_make(2, 2, 20, 20));
    gfx_path_rect(p, gfx_rectf_make(10, 10, 20, 20));   /* same direction: overlap counts twice */
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 400 + 400 - 144, 0.01);
    CHECK_EQ(alpha_at(&c, 15, 15), 255);
    gfx_clear(s, gfx_rect_make(0, 0, 32, 32), 0);
    gfx_fill_path(&c, p, &white, GFX_EVENODD);
    CHECK_NEAR(test_alpha_area(s), 400 + 400 - 2 * 144, 0.01);
    CHECK_EQ(alpha_at(&c, 15, 15), 0);
    CHECK_EQ(alpha_at(&c, 5, 5), 255);
    /* a hole wound the other way is a hole under both rules */
    gfx_path_reset(p);
    gfx_path_rect(p, gfx_rectf_make(2, 2, 20, 20));
    gfx_path_move(p, 6, 6);
    gfx_path_line(p, 6, 16);
    gfx_path_line(p, 16, 16);
    gfx_path_line(p, 16, 6);
    gfx_path_close(p);
    gfx_clear(s, gfx_rect_make(0, 0, 32, 32), 0);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 300, 0.01);
    /* open subpaths are closed when filling */
    gfx_path_reset(p);
    gfx_path_move(p, 2, 2);
    gfx_path_line(p, 12, 2);
    gfx_path_line(p, 12, 12);
    gfx_path_line(p, 2, 12);
    gfx_clear(s, gfx_rect_make(0, 0, 32, 32), 0);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 100, 0.01);
    gfx_path_destroy(p);
    canvas_free(&c);
}

/* Point in polygon by ray casting, for the supersampled reference. */
static int winding(const float *pts, int n, float x, float y)
{
    int w = 0;
    for (int i = 0; i < n; i++) {
        float x0 = pts[i * 2], y0 = pts[i * 2 + 1], x1 = pts[((i + 1) % n) * 2], y1 = pts[((i + 1) % n) * 2 + 1];
        if ((y0 <= y) != (y1 <= y)) {
            float t = (y - y0) / (y1 - y0);
            if (x0 + t * (x1 - x0) > x) w += y1 > y0 ? 1 : -1;
        }
    }
    return w;
}

TEST(draw_random_polygons_match_supersampling)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 24, 24, 0);
    gfx_path *p = gfx_path_create();
    gfx_paint white = gfx_paint_color(0xffffffff);
    double worst = 0, total = 0;
    for (int round = 0; round < 80; round++) {
        float pts[16];
        int n = test_range(3, 8);
        gfx_fill_rule rule = round & 1 ? GFX_EVENODD : GFX_NONZERO;
        gfx_path_reset(p);
        /* Star-shaped around a centre, so the outline never crosses itself:
         * where two edges cross inside one pixel the accumulated coverage is
         * the clamped sum of the parts, which is not what a sampler sees. */
        float cx = (float)test_range(600, 1800) / 100, cy = (float)test_range(600, 1800) / 100;
        float turn = (float)test_range(0, 628) / 100;
        for (int i = 0; i < n; i++) {
            float a = turn + ((float)i + (float)test_range(10, 90) / 100) * 6.2831853f / (float)n;
            float r = (float)test_range(200, 1700) / 100;
            pts[i * 2] = cx + cosf(a) * r;
            pts[i * 2 + 1] = cy + sinf(a) * r;
            if (i) gfx_path_line(p, pts[i * 2], pts[i * 2 + 1]);
            else gfx_path_move(p, pts[0], pts[1]);
        }
        gfx_path_close(p);
        gfx_clear(s, gfx_rect_make(0, 0, 24, 24), 0);
        gfx_fill_path(&c, p, &white, rule);
        for (int y = 0; y < 24; y++)
            for (int x = 0; x < 24; x++) {
                int inside = 0;
                for (int sy = 0; sy < 16; sy++)
                    for (int sx = 0; sx < 16; sx++) {
                        /* a rotated grid: 256 different positions along both axes */
                        int w = winding(pts, n, (float)x + ((float)sx + ((float)sy + 0.5f) / 16) / 16,
                                        (float)y + ((float)sy + ((float)sx + 0.5f) / 16) / 16);
                        inside += rule == GFX_EVENODD ? w & 1 : w != 0;
                    }
                double diff = fabs(inside / 256.0 - alpha_at(&c, x, y) / 255.0);
                if (diff > worst) worst = diff;
                total += diff;
            }
    }
    /* 256 samples are themselves only good to a few percent on thin slivers */
    /* the sampled reference itself is only good to a few percent per pixel;
     * on average the two must agree closely */
    double mean = total / (80 * 24 * 24);
    if (worst >= 0.05 || mean >= 0.0015) test_fail(__FILE__, __LINE__, "worst %.4f, mean %.5f", worst, mean);
    if (test_verbose) printf("     against 256 samples per pixel: worst %.4f, mean %.5f\n", worst, mean);
    gfx_path_destroy(p);
    canvas_free(&c);
}

/* Drawing through a clip must give the same pixels as cropping a full drawing:
 * this exercises the edge clipper on every side. */
TEST(draw_clipping_equals_cropping)
{
    gfx_canvas big, small;
    gfx_surface *sb = canvas_new(&big, 96, 96, 0), *ss = canvas_new(&small, 32, 32, 0);
    gfx_path *p = gfx_path_create();
    gfx_paint paint = gfx_paint_color(0xff3366cc);
    for (int round = 0; round < 80; round++) {
        gfx_path_reset(p);
        int n = test_range(3, 7);
        for (int i = 0; i < n; i++) {
            float x = (float)test_range(0, 9600) / 100, y = (float)test_range(0, 9600) / 100;
            if (!i) gfx_path_move(p, x, y);
            else if (round % 3 == 0) gfx_path_quad(p, (float)test_range(0, 96), (float)test_range(0, 96), x, y);
            else gfx_path_line(p, x, y);
        }
        gfx_path_close(p);
        gfx_fill_rule rule = round & 1 ? GFX_EVENODD : GFX_NONZERO;
        gfx_clear(sb, gfx_rect_make(0, 0, 96, 96), 0);
        gfx_clear(ss, gfx_rect_make(0, 0, 32, 32), 0);
        gfx_fill_path(&big, p, &paint, rule);
        gfx_save(&small);
        gfx_translate(&small, -32, -32);
        gfx_fill_path(&small, p, &paint, rule);
        gfx_restore(&small);
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++)
                /* intersections with the clip border are rounded once more: a step per edge */
                if (abs((int)(px_at(ss, x, y) >> 24) - (int)(px_at(sb, x + 32, y + 32) >> 24)) > 2) {
                    test_fail(__FILE__, __LINE__, "round %d pixel %d,%d: %08x, cropped %08x", round, x, y,
                              px_at(ss, x, y), px_at(sb, x + 32, y + 32));
                    goto out;
                }
    }
out:
    gfx_path_destroy(p);
    canvas_free(&big);
    canvas_free(&small);
}

TEST(draw_hostile_coordinates)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 16, 16, 0);
    gfx_path *p = gfx_path_create();
    gfx_paint white = gfx_paint_color(0xffffffff);
    /* enormous shapes cover everything, exactly */
    gfx_path_rect(p, gfx_rectf_make(-1e8f, -1e8f, 2e8f, 2e8f));
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 256, 0.001);
    gfx_clear(s, gfx_rect_make(0, 0, 16, 16), 0);
    gfx_path_reset(p);
    gfx_path_move(p, -1e7f, 8);
    gfx_path_line(p, 1e7f, -1e7f);
    gfx_path_line(p, 1e7f, 1e7f);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK(test_alpha_area(s) > 100);
    /* NaN and infinity poison the path: nothing is drawn, nothing crashes */
    gfx_clear(s, gfx_rect_make(0, 0, 16, 16), 0);
    gfx_path_reset(p);
    gfx_path_move(p, 1, 1);
    gfx_path_line(p, NAN, 5);
    gfx_path_line(p, 9, INFINITY);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    gfx_stroke_path(&c, p, &white, 2, GFX_CAP_ROUND, GFX_JOIN_ROUND);
    CHECK_NEAR(test_alpha_area(s), 0, 0.001);
    gfx_fill_rect(&c, gfx_rectf_make(NAN, 0, 5, 5), 0xffffffff);
    gfx_fill_rrect(&c, gfx_rectf_make(0, 0, 5, 5), NAN, 0);
    gfx_fill_circle(&c, 5, 5, INFINITY, 0xffffffff);
    gfx_line(&c, 0, 0, INFINITY, 5, 2, 0xffffffff);
    gfx_stroke_rrect(&c, gfx_rectf_make(1, 1, 5, 5), 2, NAN, 0xffffffff);
    gfx_save(&c);
    gfx_scale_by(&c, 1e20f, 1e20f);
    gfx_fill_circle(&c, 0, 0, 1e20f, 0x01ffffff);
    gfx_rotate(&c, NAN);
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 5, 5), 0xffffffff);
    gfx_restore(&c);
    gfx_path_destroy(p);
    /* drawing with NULL objects is ignored */
    gfx_fill_path(&c, NULL, &white, GFX_NONZERO);
    gfx_stroke_path(&c, NULL, &white, 1, GFX_CAP_BUTT, GFX_JOIN_MITER);
    gfx_clip_path(&c, NULL);
    CHECK(gfx_rect_empty(gfx_clip_bounds(&c)));
    canvas_free(&c);
}

TEST(draw_strokes)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 64, 64, 0);
    gfx_path *p = gfx_path_create();
    gfx_paint white = gfx_paint_color(0xffffffff);
#define AREA_OF(setup, width, cap, join) \
    (gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0), gfx_path_reset(p), setup, \
     gfx_stroke_path(&c, p, &white, width, cap, join), test_alpha_area(s))
    /* a straight segment: length x width, plus the caps */
    double a = AREA_OF((gfx_path_move(p, 10, 20), gfx_path_line(p, 50, 20)), 4, GFX_CAP_BUTT, GFX_JOIN_MITER);
    CHECK_NEAR(a, 160, 0.01);
    CHECK_EQ(alpha_at(&c, 10, 18), 255);
    CHECK_EQ(alpha_at(&c, 49, 21), 255);
    CHECK_EQ(alpha_at(&c, 9, 20), 0);
    CHECK_EQ(alpha_at(&c, 20, 17), 0);
    a = AREA_OF((gfx_path_move(p, 10, 20), gfx_path_line(p, 50, 20)), 4, GFX_CAP_SQUARE, GFX_JOIN_MITER);
    CHECK_NEAR(a, 176, 0.01);
    a = AREA_OF((gfx_path_move(p, 10, 20), gfx_path_line(p, 50, 20)), 8, GFX_CAP_ROUND, GFX_JOIN_MITER);
    CHECK_NEAR(a, 320 + 3.14159265 * 16, 0.5);
    a = AREA_OF((gfx_path_move(p, 10.3f, 12.1f), gfx_path_line(p, 47.9f, 50.6f)), 3, GFX_CAP_BUTT, GFX_JOIN_MITER);
    CHECK_NEAR(a, 3 * sqrt(37.6 * 37.6 + 38.5 * 38.5), 0.3);
    /* thin lines keep their exact area */
    a = AREA_OF((gfx_path_move(p, 5, 5.5f), gfx_path_line(p, 55, 47.5f)), 0.5f, GFX_CAP_BUTT, GFX_JOIN_MITER);
    CHECK_NEAR(a, 0.5 * sqrt(50.0 * 50 + 42 * 42), 0.2);
    /* right angle: the three joins differ by the corner piece */
    double miter = AREA_OF((gfx_path_move(p, 10, 50), gfx_path_line(p, 10, 10), gfx_path_line(p, 50, 10)), 8,
                           GFX_CAP_BUTT, GFX_JOIN_MITER);
    double bevel = AREA_OF((gfx_path_move(p, 10, 50), gfx_path_line(p, 10, 10), gfx_path_line(p, 50, 10)), 8,
                           GFX_CAP_BUTT, GFX_JOIN_BEVEL);
    double round = AREA_OF((gfx_path_move(p, 10, 50), gfx_path_line(p, 10, 10), gfx_path_line(p, 50, 10)), 8,
                           GFX_CAP_BUTT, GFX_JOIN_ROUND);
    CHECK_NEAR(miter, 2 * 40 * 8, 0.01);                /* overlap 16, outer corner square 16 */
    CHECK_NEAR(bevel, 2 * 40 * 8 - 8, 0.05);            /* half of the corner */
    CHECK_NEAR(round, 2 * 40 * 8 - 16 + 3.14159265 * 4, 0.1);
    /* a sharp spike exceeds the mitre limit and is bevelled */
    a = AREA_OF((gfx_path_move(p, 10, 30), gfx_path_line(p, 50, 32), gfx_path_line(p, 10, 34)), 2,
                GFX_CAP_BUTT, GFX_JOIN_MITER);
    CHECK(alpha_at(&c, 53, 32) == 0);
    /* closed square: outer minus inner */
    a = AREA_OF(gfx_path_rect(p, gfx_rectf_make(16, 16, 32, 32)), 4, GFX_CAP_BUTT, GFX_JOIN_MITER);
    CHECK_NEAR(a, 36 * 36 - 28 * 28, 0.01);
    CHECK_EQ(alpha_at(&c, 14, 14), 255);                /* mitred corner */
    CHECK_EQ(alpha_at(&c, 30, 30), 0);
    a = AREA_OF(gfx_path_rect(p, gfx_rectf_make(16, 16, 32, 32)), 4, GFX_CAP_BUTT, GFX_JOIN_ROUND);
    CHECK_NEAR(a, 36 * 36 - 28 * 28 - (16 - 3.14159265 * 4), 0.2);
    /* circle outline */
    a = AREA_OF(gfx_path_ellipse(p, gfx_rectf_make(12, 12, 40, 40)), 6, GFX_CAP_BUTT, GFX_JOIN_MITER);
    CHECK_NEAR(a, 3.14159265 * (23 * 23 - 17 * 17), 1.0);
    /* dots: zero length subpaths show only with round or square caps */
    a = AREA_OF((gfx_path_move(p, 30, 30), gfx_path_line(p, 30, 30)), 10, GFX_CAP_ROUND, GFX_JOIN_MITER);
    CHECK_NEAR(a, 3.14159265 * 25, 0.3);
    a = AREA_OF((gfx_path_move(p, 30, 30), gfx_path_line(p, 30, 30)), 10, GFX_CAP_SQUARE, GFX_JOIN_MITER);
    CHECK_NEAR(a, 100, 0.01);
    a = AREA_OF((gfx_path_move(p, 30, 30), gfx_path_line(p, 30, 30)), 10, GFX_CAP_BUTT, GFX_JOIN_MITER);
    CHECK_NEAR(a, 0, 0.01);
    a = AREA_OF(gfx_path_move(p, 30, 30), 10, GFX_CAP_ROUND, GFX_JOIN_MITER);
    CHECK_NEAR(a, 0, 0.01);
    /* zero and negative widths draw nothing */
    a = AREA_OF((gfx_path_move(p, 10, 20), gfx_path_line(p, 50, 20)), 0, GFX_CAP_ROUND, GFX_JOIN_ROUND);
    CHECK_NEAR(a, 0, 0.01);
    a = AREA_OF((gfx_path_move(p, 10, 20), gfx_path_line(p, 50, 20)), -3, GFX_CAP_ROUND, GFX_JOIN_ROUND);
    CHECK_NEAR(a, 0, 0.01);
    /* the stroke scales with the transform */
    gfx_save(&c);
    gfx_scale_by(&c, 2, 2);
    a = AREA_OF((gfx_path_move(p, 5, 10), gfx_path_line(p, 25, 10)), 2, GFX_CAP_BUTT, GFX_JOIN_MITER);
    gfx_restore(&c);
    CHECK_NEAR(a, 160, 0.01);
#undef AREA_OF
    gfx_path_destroy(p);
    canvas_free(&c);
}

TEST(draw_shapes)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 64, 64, 0);
    gfx_fill_rrect(&c, gfx_rectf_make(8, 8, 40, 30), 10, 0xffffffff);
    CHECK_NEAR(test_alpha_area(s), 1200 - (4 - 3.14159265) * 100, 1.0);
    CHECK_EQ(alpha_at(&c, 8, 8), 0);
    CHECK_EQ(alpha_at(&c, 8, 20), 255);
    CHECK_EQ(alpha_at(&c, 28, 8), 255);
    CHECK_EQ(alpha_at(&c, 47, 37), 0);
    /* symmetric in both directions */
    for (int y = 8; y < 38; y++)
        for (int x = 8; x < 48; x++) {
            /* one step of slack: the edge walker rounds slopes to one side */
            CHECK_NEAR(alpha_at(&c, x, y), alpha_at(&c, 55 - x, y), 1);
            CHECK_NEAR(alpha_at(&c, x, y), alpha_at(&c, x, 45 - y), 1);
        }
    /* radius larger than the shape: a capsule */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_fill_rrect(&c, gfx_rectf_make(8, 8, 40, 20), 100, 0xffffffff);
    CHECK_NEAR(test_alpha_area(s), 20 * 20 + 3.14159265 * 100, 1.0);
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_fill_rrect(&c, gfx_rectf_make(8, 8, 40, 20), 0, 0xffffffff);
    CHECK_NEAR(test_alpha_area(s), 800, 0.001);
    /* stroke centred on the outline: half pixel coordinates give a crisp line */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_stroke_rrect(&c, gfx_rectf_make(8.5f, 8.5f, 39, 29), 0, 1, 0xffffffff);
    CHECK_NEAR(test_alpha_area(s), 40 * 30 - 38 * 28, 0.001);
    CHECK_EQ(alpha_at(&c, 8, 8), 255);
    CHECK_EQ(alpha_at(&c, 9, 9), 0);
    CHECK_EQ(alpha_at(&c, 47, 37), 255);
    CHECK_EQ(alpha_at(&c, 48, 20), 0);
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_stroke_rrect(&c, gfx_rectf_make(10, 10, 40, 30), 8, 4, 0xffffffff);
    double outer = 44 * 34 - (4 - 3.14159265) * 100, inner = 36 * 26 - (4 - 3.14159265) * 36;
    CHECK_NEAR(test_alpha_area(s), outer - inner, 1.0);
    /* thinner than a pixel: both borders of the ring share one pixel column */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_stroke_rrect(&c, gfx_rectf_make(8.5f, 8.5f, 39, 29), 0, 0.5f, 0xffffffff);
    CHECK_EQ(alpha_at(&c, 8, 20), 128);
    CHECK_EQ(alpha_at(&c, 20, 8), 128);
    CHECK_NEAR(test_alpha_area(s), 0.5 * 2 * (39 + 29), 0.3);
    /* wider than the shape: solid */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_stroke_rrect(&c, gfx_rectf_make(20, 20, 10, 10), 0, 20, 0xffffffff);
    CHECK_NEAR(test_alpha_area(s), 900, 0.001);
    /* lines: axis parallel ones are exact rectangles */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_line(&c, 5, 10.5f, 25, 10.5f, 1, 0xffffffff);
    gfx_line(&c, 40.5f, 50, 40.5f, 20, 1, 0xffffffff);
    CHECK_NEAR(test_alpha_area(s), 50, 0.001);
    CHECK_EQ(alpha_at(&c, 5, 10), 255);
    CHECK_EQ(alpha_at(&c, 24, 10), 255);
    CHECK_EQ(alpha_at(&c, 25, 10), 0);
    CHECK_EQ(alpha_at(&c, 40, 20), 255);
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_line(&c, 5, 5, 45, 35, 2, 0xffffffff);
    CHECK_NEAR(test_alpha_area(s), 100, 0.3);    /* corners are rounded to 1/256 pixel */
    canvas_free(&c);
}

TEST(draw_smooth_rrect)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 100, 100, 0);
    gfx_path *p = gfx_path_create(), *q = gfx_path_create();
    gfx_paint white = gfx_paint_color(0xffffffff);
    gfx_path_smooth_rrect(p, gfx_rectf_make(10, 10, 80, 80), 20);
    gfx_rectf b = gfx_path_bounds(p);
    CHECK_NEAR(b.x, 10, 1e-4);
    CHECK_NEAR(b.y, 10, 1e-4);
    CHECK_NEAR(b.w, 80, 1e-4);
    CHECK_NEAR(b.h, 80, 1e-4);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    double smooth = test_alpha_area(s);
    for (int y = 10; y < 90; y++)
        for (int x = 10; x < 90; x++) {
            CHECK_NEAR(alpha_at(&c, x, y), alpha_at(&c, 99 - x, y), 1);
            CHECK_NEAR(alpha_at(&c, x, y), alpha_at(&c, y, x), 1);
        }
    /* the diagonal point is the one of a circular corner, the sides start
     * curving earlier: slightly less area than the round rectangle */
    gfx_clear(s, gfx_rect_make(0, 0, 100, 100), 0);
    gfx_path_rrect(q, gfx_rectf_make(10, 10, 80, 80), 20);
    gfx_fill_path(&c, q, &white, GFX_NONZERO);
    double round = test_alpha_area(s);
    CHECK(smooth < round && smooth > round - 40);
    /* too small for the long corners: falls back towards a circle */
    gfx_path_reset(p);
    gfx_path_smooth_rrect(p, gfx_rectf_make(10, 10, 40, 40), 20);
    gfx_clear(s, gfx_rect_make(0, 0, 100, 100), 0);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 400, 1.9);
    gfx_path_reset(p);
    gfx_path_smooth_rrect(p, gfx_rectf_make(10, 10, 40, 40), 0);
    CHECK_EQ(p->ncmds, 5);
    gfx_path_destroy(p);
    gfx_path_destroy(q);
    canvas_free(&c);
}

TEST(draw_path_api)
{
    gfx_path *p = gfx_path_create();
    gfx_rectf b = gfx_path_bounds(p);
    CHECK(b.w == 0 && b.h == 0);
    CHECK(gfx_path_svg(p, "M10 20 L30 20 30 40 H10 Z"));
    b = gfx_path_bounds(p);
    CHECK(b.x == 10 && b.y == 20 && b.w == 20 && b.h == 20);
    gfx_path_reset(p);
    CHECK(gfx_path_svg(p, "m1,2l3-4 .5.5h-2v+1e1z"));  /* compact number syntax */
    CHECK_EQ(p->ncmds, 6);
    CHECK_NEAR(p->pts[4], 4.5, 1e-5);
    CHECK_NEAR(p->pts[5], -1.5, 1e-5);
    CHECK_NEAR(p->pts[6], 2.5, 1e-5);
    CHECK_NEAR(p->pts[9], 8.5, 1e-5);
    gfx_path_reset(p);
    CHECK(gfx_path_svg(p, "M0 0 Q5 10 10 0 T20 0 C20 5 25 5 25 0 S30 -5 30 0"));
    CHECK_NEAR(p->pts[6], 15, 1e-5);                    /* reflected control points */
    CHECK_NEAR(p->pts[7], -10, 1e-5);
    CHECK_NEAR(p->pts[16], 25, 1e-5);
    CHECK_NEAR(p->pts[17], -5, 1e-5);
    /* errors: false, and what came before is kept */
    gfx_path_reset(p);
    CHECK(!gfx_path_svg(p, "M0 0 L10 10 L20"));
    CHECK_EQ(p->ncmds, 2);
    CHECK(!gfx_path_svg(p, "10 10"));
    CHECK(!gfx_path_svg(p, "M0 0 X5"));
    CHECK(!gfx_path_svg(p, "M0 0 A5 5 0 2 0 10 10"));
    CHECK(!gfx_path_svg(NULL, "M0 0"));
    CHECK(!gfx_path_svg(p, NULL));
    CHECK(gfx_path_svg(p, ""));
    /* arcs: two half circles enclose a circle */
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 64, 64, 0);
    gfx_paint white = gfx_paint_color(0xffffffff);
    gfx_path_reset(p);
    CHECK(gfx_path_svg(p, "M12 32 A20 20 0 1 0 52 32 A20 20 0 1 0 12 32 Z"));
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 400, 1.9);
    /* flags without separators, radii too small (scaled up), rotated ellipse */
    gfx_path_reset(p);
    CHECK(gfx_path_svg(p, "M12 32a1 1 0 0140 0a1 1 0 01-40 0"));
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 400, 1.9);
    gfx_path_reset(p);
    CHECK(gfx_path_svg(p, "M17.86 17.86 A19 9.5 45 1 1 46.14 46.14 A19 9.5 45 1 1 17.86 17.86"));
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 200, 1.0);
    /* gfx_path_arc: clockwise on screen for increasing angles */
    gfx_path_reset(p);
    gfx_path_arc(p, 32, 32, 20, 0, 3.14159265f / 2);
    CHECK_NEAR(p->pts[0], 52, 1e-4);
    CHECK_NEAR(p->x, 32, 1e-4);
    CHECK_NEAR(p->y, 52, 1e-4);                         /* y grows downwards */
    gfx_path_line(p, 32, 32);
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 100, 0.5);
    CHECK_EQ(alpha_at(&c, 40, 40), 255);
    CHECK_EQ(alpha_at(&c, 24, 24), 0);
    gfx_path_reset(p);
    gfx_path_arc(p, 32, 32, 20, 0, 100);                /* more than a turn: one circle */
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 400, 1.9);
    gfx_path_reset(p);
    gfx_path_ellipse(p, gfx_rectf_make(10, 20, 40, 20));
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 200, 1.0);
    /* drawing after close continues from the start point */
    gfx_path_reset(p);
    gfx_path_move(p, 10, 10);
    gfx_path_line(p, 20, 10);
    gfx_path_line(p, 20, 20);
    gfx_path_close(p);
    gfx_path_line(p, 10, 20);
    gfx_path_line(p, 0, 10);
    gfx_clear(s, gfx_rect_make(0, 0, 64, 64), 0);
    gfx_fill_path(&c, p, &white, GFX_NONZERO);
    CHECK_NEAR(test_alpha_area(s), 100, 0.1);
    gfx_path_destroy(p);
    gfx_path_destroy(NULL);
    canvas_free(&c);
}

TEST(draw_transforms)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 40, 40, 0);
    gfx_translate(&c, 10, 5);
    gfx_scale_by(&c, 2, 3);
    gfx_fill_rect(&c, gfx_rectf_make(1, 1, 4, 2), 0xffffffff);
    for (int y = 0; y < 40; y++)
        for (int x = 0; x < 40; x++)
            CHECK_EQ(alpha_at(&c, x, y), x >= 12 && x < 20 && y >= 8 && y < 14 ? 255 : 0);
    /* a quarter turn clockwise maps (x, y) to (-y, x): still whole pixels */
    gfx_canvas_finish(&c);
    gfx_canvas_init(&c, s);
    gfx_clear(s, gfx_rect_make(0, 0, 40, 40), 0);
    gfx_translate(&c, 20, 20);
    gfx_rotate(&c, 3.14159265f / 2);
    gfx_fill_rect(&c, gfx_rectf_make(2, 4, 10, 3), 0xffffffff);
    CHECK_NEAR(test_alpha_area(s), 30, 0.05);
    CHECK_EQ(alpha_at(&c, 14, 25), 255);
    CHECK_EQ(alpha_at(&c, 15, 22), 255);
    CHECK_EQ(alpha_at(&c, 25, 25), 0);
    /* negative scale mirrors */
    gfx_canvas_finish(&c);
    gfx_canvas_init(&c, s);
    gfx_clear(s, gfx_rect_make(0, 0, 40, 40), 0);
    gfx_translate(&c, 20, 0);
    gfx_scale_by(&c, -1, 1);
    gfx_fill_rect(&c, gfx_rectf_make(2, 2, 5, 5), 0xffffffff);
    CHECK_EQ(alpha_at(&c, 17, 4), 255);
    CHECK_EQ(alpha_at(&c, 13, 4), 255);
    CHECK_EQ(alpha_at(&c, 18, 4), 0);
    CHECK_EQ(alpha_at(&c, 22, 4), 0);
    canvas_free(&c);
}

TEST(draw_state_stack)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 20, 20, 0xff000000);
    gfx_save(&c);
    gfx_translate(&c, 5, 5);
    gfx_set_opacity(&c, 0.5f);
    gfx_clip_rect(&c, gfx_rectf_make(0, 0, 4, 4));
    gfx_rect r = gfx_clip_bounds(&c);
    CHECK(r.x == 5 && r.y == 5 && r.w == 4 && r.h == 4);
    gfx_fill_rect(&c, gfx_rectf_make(-5, -5, 20, 20), 0xffffffff);
    CHECK_EQ(px_at(s, 5, 5), 0xff808080);
    CHECK_EQ(px_at(s, 8, 8), 0xff808080);
    CHECK_EQ(px_at(s, 9, 8), 0xff000000);
    CHECK_EQ(px_at(s, 4, 5), 0xff000000);
    gfx_save(&c);
    gfx_set_opacity(&c, 0.5f);                          /* multiplies */
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 1, 1), 0xffff0000);
    CHECK_EQ(px_at(s, 5, 5) >> 16 & 255, 0x80 + ((255 - 0x80) * 64 + 127) / 255);
    gfx_restore(&c);
    gfx_restore(&c);
    r = gfx_clip_bounds(&c);
    CHECK(r.x == 0 && r.w == 20 && r.h == 20);
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 1, 1), 0xffffffff);
    CHECK_EQ(px_at(s, 0, 0), 0xffffffff);
    gfx_restore(&c);                                    /* one too many: ignored */
    CHECK_EQ(c.depth, 0);
    /* deeper than the stack: still balanced, drawing still works */
    for (int i = 0; i < GFX_STATE_MAX + 10; i++) {
        gfx_save(&c);
        gfx_translate(&c, 0.25f, 0);
    }
    gfx_clip_rrect(&c, gfx_rectf_make(0, 0, 10, 10), 3);
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 3, 3), 0xff00ff00);
    for (int i = 0; i < GFX_STATE_MAX + 10; i++) gfx_restore(&c);
    CHECK_EQ(c.depth, 0);
    CHECK_EQ(c.state[0].matrix.e, 0);
    gfx_set_opacity(&c, NAN);
    gfx_fill_rect(&c, gfx_rectf_make(10, 10, 2, 2), 0xffffffff);
    CHECK_EQ(px_at(s, 10, 10), 0xff000000);
    canvas_free(&c);
}

TEST(draw_clips)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 40, 40, 0);
    /* rounded clip: same pixels as filling the rounded rectangle */
    gfx_surface *ref = gfx_surface_create(40, 40);
    gfx_canvas rc;
    gfx_canvas_init(&rc, ref);
    gfx_fill_rrect(&rc, gfx_rectf_make(4, 4, 30, 30), 9, 0xff204080);
    gfx_save(&c);
    gfx_clip_rrect(&c, gfx_rectf_make(4, 4, 30, 30), 9);
    gfx_rect b = gfx_clip_bounds(&c);
    CHECK(b.x <= 4 && b.y <= 4 && b.x + b.w >= 34 && b.y + b.h >= 34 && b.w <= 33);
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 40, 40), 0xff204080);
    gfx_restore(&c);
    CHECK_EQ(memcmp(s->pixels, ref->pixels, 40 * 40 * 4), 0);
    /* nested: the intersection, antialiased on both borders */
    gfx_clear(s, gfx_rect_make(0, 0, 40, 40), 0);
    gfx_save(&c);
    gfx_clip_rect(&c, gfx_rectf_make(10.5f, 0, 20, 40));
    gfx_save(&c);
    gfx_clip_rect(&c, gfx_rectf_make(0, 10.5f, 40, 20));
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 40, 40), 0xffffffff);
    CHECK_EQ(px_at(s, 20, 20), 0xffffffff);
    CHECK_EQ(alpha_at(&c, 10, 20), 128);
    CHECK_EQ(alpha_at(&c, 20, 10), 128);
    CHECK_EQ(alpha_at(&c, 10, 10), 64);
    CHECK_EQ(alpha_at(&c, 30, 30), 64);
    CHECK_EQ(alpha_at(&c, 9, 20), 0);
    gfx_restore(&c);
    /* back to only the first clip */
    gfx_clear(s, gfx_rect_make(0, 0, 40, 40), 0);
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 40, 40), 0xffffffff);
    CHECK_EQ(alpha_at(&c, 10, 2), 128);
    CHECK_EQ(alpha_at(&c, 20, 2), 255);
    gfx_restore(&c);
    /* path clip with a path fill inside, gradient paint, and opacity */
    gfx_clear(s, gfx_rect_make(0, 0, 40, 40), 0);
    gfx_path *circle = gfx_path_create();
    gfx_path_ellipse(circle, gfx_rectf_make(5, 5, 30, 30));
    gfx_save(&c);
    gfx_clip_path(&c, circle);
    gfx_paint grad = gfx_paint_linear(0, 0, 0xffff0000, 40, 0, 0xff0000ff);
    gfx_path *all = gfx_path_create();
    gfx_path_rect(all, gfx_rectf_make(0, 0, 40, 40));
    gfx_fill_path(&c, all, &grad, GFX_NONZERO);
    gfx_restore(&c);
    CHECK_NEAR(test_alpha_area(s), 3.14159265 * 225, 1.5);
    CHECK_EQ(alpha_at(&c, 6, 6), 0);
    CHECK_EQ(alpha_at(&c, 20, 20), 255);
    /* empty clips draw nothing */
    gfx_clear(s, gfx_rect_make(0, 0, 40, 40), 0);
    gfx_save(&c);
    gfx_clip_rect(&c, gfx_rectf_make(50, 50, 10, 10));
    CHECK(gfx_rect_empty(gfx_clip_bounds(&c)));
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 100, 100), 0xffffffff);
    gfx_fill_path(&c, all, &grad, GFX_NONZERO);
    gfx_restore(&c);
    gfx_save(&c);
    gfx_clip_rect(&c, gfx_rectf_make(5, 5, 0, 10));
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 100, 100), 0xffffffff);
    gfx_restore(&c);
    CHECK_NEAR(test_alpha_area(s), 0, 0.001);
    gfx_path_destroy(circle);
    gfx_path_destroy(all);
    gfx_canvas_finish(&rc);
    gfx_surface_destroy(ref);
    canvas_free(&c);
}

TEST(draw_gradient_linear)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 300, 20, 0);
    gfx_path *p = gfx_path_create();
    gfx_path_rect(p, gfx_rectf_make(0, 0, 300, 20));
    gfx_paint g = gfx_paint_linear(22, 0, 0xff000000, 278, 0, 0xffffffff);
    gfx_fill_path(&c, p, &g, GFX_NONZERO);
    /* outside the stops: exactly the stop colours */
    for (int y = 0; y < 20; y++) {
        for (int x = 0; x < 22; x++) CHECK_EQ(px_at(s, x, y), 0xff000000);
        for (int x = 278; x < 300; x++) CHECK_EQ(px_at(s, x, y), 0xffffffff);
    }
    /* monotonic within one dither step, grey, and right in the middle */
    for (int x = 22; x < 277; x++) {
        uint32_t a = px_at(s, x, 7), b = px_at(s, x + 1, 7);
        CHECK((a & 255) == (a >> 8 & 255) && (a & 255) == (a >> 16 & 255));
        CHECK((int)(b & 255) >= (int)(a & 255) - 1);
    }
    double mean = 0;
    for (int y = 0; y < 16; y++)
        for (int x = 142; x < 158; x++) mean += px_at(s, x, y) & 255;
    CHECK_NEAR(mean / 256, 127.5, 1.5);
    /* vertical, with a transform: the gradient moves with the shape */
    gfx_clear(s, gfx_rect_make(0, 0, 300, 20), 0);
    gfx_save(&c);
    gfx_translate(&c, 100, 0);
    gfx_scale_by(&c, 2, 2);
    g = gfx_paint_linear(0, 0, 0xffff0000, 0, 10, 0xff0000ff);
    gfx_path_reset(p);
    gfx_path_rect(p, gfx_rectf_make(0, 0, 50, 10));
    gfx_fill_path(&c, p, &g, GFX_NONZERO);
    gfx_restore(&c);
    CHECK_EQ(px_at(s, 99, 5), 0);
    CHECK_NEAR(px_at(s, 150, 0) >> 16 & 255, 255 - 6, 3);
    CHECK_NEAR(px_at(s, 150, 19) & 255, 255 - 6, 3);
    CHECK_NEAR(px_at(s, 150, 10) & 255, 134, 3);
    CHECK_EQ(px_at(s, 150, 10) >> 8 & 255, 0);
    /* translucent stops are interpolated premultiplied: no dark fringe */
    gfx_clear(s, gfx_rect_make(0, 0, 300, 20), 0);
    g = gfx_paint_linear(0, 0, 0xffff0000, 300, 0, 0x00ff0000);
    gfx_path_reset(p);
    gfx_path_rect(p, gfx_rectf_make(0, 0, 300, 20));
    gfx_fill_path(&c, p, &g, GFX_NONZERO);
    for (int x = 0; x < 300; x += 7) {
        uint32_t px = px_at(s, x, 3);
        CHECK_EQ(px >> 24, px >> 16 & 255);             /* pure red at every alpha */
        CHECK_EQ(px & 0xffff, 0);
    }
    /* multi-stop with a hard edge */
    g.nstops = 4;
    g.from.x = 0, g.to.x = 300;
    g.stops[0] = (gfx_stop){0, 0xffff0000};
    g.stops[1] = (gfx_stop){0.5f, 0xff00ff00};
    g.stops[2] = (gfx_stop){0.5f, 0xff0000ff};
    g.stops[3] = (gfx_stop){1, 0xffffffff};
    gfx_fill_path(&c, p, &g, GFX_NONZERO);
    CHECK_NEAR(px_at(s, 148, 0) >> 8 & 255, 252, 3);
    CHECK_EQ(px_at(s, 148, 0) & 255, 0);
    CHECK_NEAR(px_at(s, 151, 0) & 255, 255, 0);
    CHECK_NEAR(px_at(s, 151, 0) >> 16 & 255, 2, 3);
    /* degenerate: zero length uses the last stop, no stops the plain colour */
    g = gfx_paint_linear(5, 5, 0xffff0000, 5, 5, 0xff00ff00);
    gfx_fill_path(&c, p, &g, GFX_NONZERO);
    CHECK_EQ(px_at(s, 100, 10), 0xff00ff00);
    g.nstops = 0;
    g.color = 0xff123456;
    gfx_fill_path(&c, p, &g, GFX_NONZERO);
    CHECK_EQ(px_at(s, 100, 10), 0xff123456);
    gfx_path_destroy(p);
    canvas_free(&c);
}

/* A slow gradient must dither instead of forming bands: within a band-sized
 * window both neighbouring levels appear, and the mean follows the ramp. */
TEST(draw_gradient_dither)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 1024, 32, 0);
    gfx_path *p = gfx_path_create();
    gfx_path_rect(p, gfx_rectf_make(0, 0, 1024, 32));
    gfx_paint g = gfx_paint_linear(0, 0, GFX_RGB(100, 100, 100), 1024, 0, GFX_RGB(104, 104, 104));
    gfx_fill_path(&c, p, &g, GFX_NONZERO);
    int mixed_columns = 0;
    for (int x0 = 0; x0 < 1024; x0 += 64) {
        double mean = 0;
        int lo = 255, hi = 0;
        for (int y = 0; y < 32; y++)
            for (int x = x0; x < x0 + 64; x++) {
                int v = (int)(px_at(s, x, y) & 255);
                mean += v;
                lo = GFX_MIN(lo, v), hi = GFX_MAX(hi, v);
            }
        mean /= 64 * 32;
        CHECK_NEAR(mean, 100 + 4.0 * (x0 + 32) / 1024, 0.2);
        CHECK(hi - lo <= 1);
        if (hi != lo) mixed_columns++;
    }
    CHECK(mixed_columns >= 12);
    gfx_path_destroy(p);
    canvas_free(&c);
}

TEST(draw_vertical_gradient_clip_phase)
{
    struct gfx_gradient g;
    gfx_matrix matrix = {1, 0, 0, 1, 0, 0};
    gfx_stop stops[] = {{0, 0x80412370}, {1, 0xff447b33}};
    CHECK(gfx_gradient_linear(&g, &matrix, (gfx_point){0, 0}, (gfx_point){0, 45}));
    gfx_gradient_stops(&g, stops, 2);
    uint32_t span[173];
    for (int y = -1; y <= 46; y++) {
        gfx_gradient_shade(&g, 7, y, GFX_COUNT(span), span);
        for (int x = 0; x < GFX_COUNT(span); ++x) {
            uint32_t pixel = 0;
            gfx_gradient_shade(&g, 7 + x, y, 1, &pixel);
            CHECK(pixel == span[x]);
        }
    }
}

TEST(draw_gradient_radial)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 64, 64, 0);
    gfx_path *p = gfx_path_create();
    gfx_path_rect(p, gfx_rectf_make(0, 0, 64, 64));
    gfx_paint g = gfx_paint_radial(32, 32, 20, 0xffffffff, 0xff000000);
    gfx_fill_path(&c, p, &g, GFX_NONZERO);
    CHECK_NEAR(px_at(s, 32, 32) & 255, 255 - 9, 4);     /* half a pixel off the centre */
    CHECK_EQ(px_at(s, 2, 2), 0xff000000);
    CHECK_EQ(px_at(s, 60, 32), 0xff000000);
    CHECK_NEAR(px_at(s, 42, 32) & 255, 121, 5);
    for (int d = 1; d < 30; d++) {                      /* round and symmetric */
        CHECK_NEAR(px_at(s, 31 - d, 31) & 255, px_at(s, 32 + d, 32) & 255, 1);
        CHECK_NEAR(px_at(s, 31, 31 - d) & 255, px_at(s, 32 + d, 32) & 255, 1);
    }
    g = gfx_paint_radial(32, 32, 0, 0xffffffff, 0xff00ff00);
    gfx_fill_path(&c, p, &g, GFX_NONZERO);
    CHECK_EQ(px_at(s, 5, 5), 0xff00ff00);
    gfx_path_destroy(p);
    canvas_free(&c);
}

TEST(draw_shadow)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 200, 160, 0);
    gfx_shadow(&c, gfx_rectf_make(50, 40, 100, 80), 10, 20, 0x80000000, false);
    CHECK_EQ(alpha_at(&c, 100, 80), 0x80);              /* centre: the colour itself */
    CHECK_EQ(alpha_at(&c, 5, 5), 0);
    CHECK(alpha_at(&c, 50, 80) > 0x30 && alpha_at(&c, 50, 80) < 0x50);  /* half way at the border */
    CHECK(alpha_at(&c, 40, 80) > 0 && alpha_at(&c, 40, 80) < alpha_at(&c, 50, 80));
    for (int y = 0; y < 160; y++)
        for (int x = 0; x < 100; x++) {
            CHECK_NEAR(alpha_at(&c, x, y), alpha_at(&c, 199 - x, y), 1);
            CHECK_NEAR(alpha_at(&c, x, y), alpha_at(&c, x, 159 - y), 1);
        }
    for (int x = 20; x < 100; x++) CHECK(alpha_at(&c, x, 80) <= alpha_at(&c, x + 1, 80));
    for (int x = 92; x < 108; x++) CHECK_EQ(alpha_at(&c, x, 30), alpha_at(&c, 100, 30));     /* straight edge */
    /* the nine slices give the same result as one small enough to be rendered whole */
    gfx_surface *copy = gfx_surface_create(200, 160);
    memcpy(copy->pixels, s->pixels, 200 * 160 * 4);
    gfx_clear(s, gfx_rect_make(0, 0, 200, 160), 0);
    gfx_shadow(&c, gfx_rectf_make(50, 40, 60, 60), 10, 20, 0x80000000, false);     /* not sliced */
    CHECK_NEAR(alpha_at(&c, 30, 45), alpha_at(&c, 55, 20), 1);
    CHECK_NEAR(alpha_at(&c, 40, 30), copy->pixels[30 * 200 + 40] >> 24, 2);         /* same corner */
    gfx_surface_destroy(copy);
    /* hollow: nothing inside the shape, the same outside */
    gfx_clear(s, gfx_rect_make(0, 0, 200, 160), 0);
    gfx_shadow(&c, gfx_rectf_make(50, 40, 100, 80), 10, 20, 0x80000000, true);
    CHECK_EQ(alpha_at(&c, 100, 80), 0);
    CHECK_EQ(alpha_at(&c, 51, 60), 0);
    CHECK(alpha_at(&c, 49, 60) > 0x20);
    CHECK(alpha_at(&c, 40, 80) > 0);
    /* no blur: the shape itself; hollow then leaves nothing */
    gfx_clear(s, gfx_rect_make(0, 0, 200, 160), 0);
    gfx_shadow(&c, gfx_rectf_make(50, 40, 100, 80), 0, 0, 0xff000000, false);
    CHECK_NEAR(test_alpha_area(s), 8000, 0.01);
    gfx_clear(s, gfx_rect_make(0, 0, 200, 160), 0);
    gfx_shadow(&c, gfx_rectf_make(50, 40, 100, 80), 0, 0, 0xff000000, true);
    CHECK_NEAR(test_alpha_area(s), 0, 0.01);
    /* clipped, tiny, enormous, and more variants than cache slots */
    gfx_save(&c);
    gfx_clip_rect(&c, gfx_rectf_make(0, 0, 60, 60));
    gfx_shadow(&c, gfx_rectf_make(50, 40, 100, 80), 10, 20, 0xff000000, false);
    gfx_restore(&c);
    CHECK_EQ(alpha_at(&c, 60, 60), 0);
    CHECK(alpha_at(&c, 59, 59) > 0);
    for (int i = 0; i < 24; i++)
        gfx_shadow(&c, gfx_rectf_make(20, 20, 150, 110), (float)(i % 7), (float)(1 + i), 0x40000000, i & 1);
    gfx_shadow(&c, gfx_rectf_make(20, 20, 1, 1), 5, 300, 0x40000000, false);
    gfx_shadow(&c, gfx_rectf_make(-1e6f, -1e6f, 2e6f, 2e6f), 5, 30, 0x40000000, false);
    gfx_shadow(&c, gfx_rectf_make(20, 20, 50, 50), NAN, NAN, 0x40000000, false);
    canvas_free(&c);
}

TEST(draw_image)
{
    gfx_canvas c;
    gfx_surface *s = canvas_new(&c, 32, 32, 0xff000000);
    gfx_surface *im = gfx_surface_create(4, 4);
    for (int i = 0; i < 16; i++) im->pixels[i] = 0xff000000u | (uint32_t)(i * 16) << 16 | (uint32_t)(255 - i * 16);
    im->pixels[5] = 0;                                  /* a transparent hole */
    im->pixels[6] = 0x80800000;
    /* 1:1 */
    gfx_draw_image(&c, im, NULL, gfx_rectf_make(3, 2, 4, 4), GFX_BILINEAR);
    CHECK_EQ(px_at(s, 3, 2), im->pixels[0]);
    CHECK_EQ(px_at(s, 6, 5), im->pixels[15]);
    CHECK_EQ(px_at(s, 4, 3), 0xff000000);
    CHECK_EQ(px_at(s, 5, 3), 0xff800000);
    CHECK_EQ(px_at(s, 7, 2), 0xff000000);
    /* a part of the image, clipped by the surface */
    gfx_rectf part = {2, 2, 2, 2};
    gfx_draw_image(&c, im, &part, gfx_rectf_make(31, 31, 2, 2), GFX_NEAREST);
    CHECK_EQ(px_at(s, 31, 31), im->pixels[10]);
    /* with opacity */
    gfx_save(&c);
    gfx_set_opacity(&c, 0.5f);
    gfx_draw_image(&c, im, NULL, gfx_rectf_make(10, 2, 4, 4), GFX_NEAREST);
    gfx_restore(&c);
    CHECK_EQ(px_at(s, 13, 5) >> 16 & 255, (240 * 128 + 127) / 255);
    /* nearest, 3 x: blocks */
    gfx_draw_image(&c, im, NULL, gfx_rectf_make(0, 10, 12, 12), GFX_NEAREST);
    CHECK_EQ(px_at(s, 0, 10), im->pixels[0]);
    CHECK_EQ(px_at(s, 2, 12), im->pixels[0]);
    CHECK_EQ(px_at(s, 3, 10), im->pixels[1]);
    CHECK_EQ(px_at(s, 11, 21), im->pixels[15]);
    CHECK_EQ(px_at(s, 12, 21), 0xff000000);
    /* bilinear, 2 x: quarter steps between neighbours */
    gfx_clear(s, gfx_rect_make(0, 0, 32, 32), 0xff000000);
    gfx_draw_image(&c, im, NULL, gfx_rectf_make(0, 0, 8, 8), GFX_BILINEAR);
    CHECK_EQ(px_at(s, 0, 0), im->pixels[0]);            /* edges clamp */
    CHECK_NEAR(px_at(s, 1, 0) >> 16 & 255, 4, 1);
    CHECK_NEAR(px_at(s, 2, 0) >> 16 & 255, 12, 1);
    CHECK_NEAR(px_at(s, 7, 7) >> 16 & 255, 240, 0);
    /* quarter turn: pixel centres coincide, so it is an exact copy */
    gfx_clear(s, gfx_rect_make(0, 0, 32, 32), 0xff000000);
    gfx_save(&c);
    gfx_translate(&c, 20, 10);
    gfx_rotate(&c, 3.14159265f / 2);
    gfx_draw_image(&c, im, NULL, gfx_rectf_make(0, 0, 4, 4), GFX_BILINEAR);
    gfx_restore(&c);
    CHECK_EQ(px_at(s, 19, 10), im->pixels[0]);
    CHECK_EQ(px_at(s, 19, 13), im->pixels[3]);
    CHECK_EQ(px_at(s, 16, 10), im->pixels[12]);
    CHECK_EQ(px_at(s, 20, 10), 0xff000000);
    /* smooth shrinking averages: a checkerboard becomes its mean */
    gfx_surface *check = gfx_surface_create(16, 16);
    for (int i = 0; i < 256; i++) check->pixels[i] = ((i ^ i >> 4) & 1) ? 0xffffffff : 0xff000000;
    gfx_draw_image(&c, check, NULL, gfx_rectf_make(8, 20, 4, 4), GFX_SMOOTH);
    for (int y = 20; y < 24; y++)
        for (int x = 8; x < 12; x++) CHECK_NEAR(px_at(s, x, y) & 255, 128, 1);
    /* through a rounded clip and from an opaque surface with garbage alpha */
    check->opaque = true;
    for (int i = 0; i < 256; i++) check->pixels[i] &= 0x00ffffff;
    gfx_save(&c);
    gfx_clip_rrect(&c, gfx_rectf_make(0, 0, 16, 16), 5);
    gfx_draw_image(&c, check, NULL, gfx_rectf_make(0, 0, 16, 16), GFX_NEAREST);
    gfx_restore(&c);
    CHECK_EQ(px_at(s, 8, 8), 0xff000000);
    CHECK_EQ(px_at(s, 9, 8), 0xffffffff);
    CHECK_EQ(px_at(s, 0, 0), 0xff000000);
    gfx_draw_image(&c, check, NULL, gfx_rectf_make(16, 16, 16, 16), GFX_NEAREST);
    CHECK_EQ(px_at(s, 17, 16), 0xffffffff);
    gfx_draw_image(&c, check, NULL, gfx_rectf_make(0, 0, 0, 16), GFX_NEAREST);
    gfx_draw_image(&c, NULL, NULL, gfx_rectf_make(0, 0, 4, 4), GFX_NEAREST);
    gfx_draw_image(&c, check, NULL, gfx_rectf_make(0, 0, 1e9f, 1e9f), GFX_SMOOTH);
    gfx_draw_image(&c, check, NULL, gfx_rectf_make(-1e9f, -1e9f, 2e9f, 2e9f), GFX_BILINEAR);
    /* stencil: the alpha of the image, painted in a colour */
    gfx_clear(s, gfx_rect_make(0, 0, 32, 32), 0);
    gfx_draw_mask(&c, im, gfx_rectf_make(0, 0, 4, 4), 0xff00ff00);
    CHECK_EQ(px_at(s, 0, 0), 0xff00ff00);
    CHECK_EQ(px_at(s, 1, 1), 0);
    CHECK_EQ(px_at(s, 2, 1), 0x80008000);
    gfx_surface_destroy(im);
    gfx_surface_destroy(check);
    canvas_free(&c);
}

TEST(draw_onto_opaque_and_wrapped)
{
    /* a frame buffer: stride larger than the width, alpha byte ignored */
    uint32_t mem[20 * 8];
    gfx_surface fb = gfx_surface_wrap(mem, 16, 8, 20, true);
    gfx_canvas c;
    memset(mem, 0, sizeof(mem));
    gfx_canvas_init(&c, &fb);
    gfx_fill_rect(&c, gfx_rectf_make(0, 0, 16, 8), 0xffffffff);
    gfx_fill_rrect(&c, gfx_rectf_make(2, 1, 12, 6), 3, 0xff0000ff);
    gfx_fill_rect(&c, gfx_rectf_make(4, 2, 2, 2), 0x80ff0000);
    CHECK_EQ(mem[0] & 0xffffff, 0xffffff);
    CHECK_EQ(mem[16], 0);                               /* padding untouched */
    CHECK_EQ(mem[20 * 7 + 19], 0);
    CHECK_EQ(mem[20 * 4 + 8] & 0xffffff, 0x0000ff);
    CHECK_EQ(mem[20 * 2 + 4] & 0xffffff, 0x80007f);
    gfx_canvas_finish(&c);
}
