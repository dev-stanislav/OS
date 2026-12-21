/* Colours, regions, pixel rows, blits, blur, scaling, adjust. */
#include "test.h"

static unsigned round255(unsigned x) { return (x * 2 + 255) / 510; }

TEST(core_div255_is_exact)
{
    for (unsigned x = 0; x <= 255 * 255; x++)
        if (gfx_div255(x) != round255(x)) {
            CHECK_EQ(gfx_div255(x), round255(x));
            break;
        }
}

TEST(core_colors)
{
    CHECK_EQ(gfx_premultiply(0xff123456), 0xff123456);
    CHECK_EQ(gfx_premultiply(0x80ff8000), 0x80804000);
    CHECK_EQ(gfx_premultiply(0x00ffffff), 0);
    CHECK_EQ(gfx_unpremultiply(0x80804000), 0x80ff8000);
    CHECK_EQ(gfx_unpremultiply(0), 0);
    for (int a = 1; a < 256; a += 7)            /* round trip is exact for every alpha */
        for (int v = 0; v < 256; v += 5) {
            gfx_color c = GFX_RGBA(v, 255 - v, 255, a);
            uint32_t p = gfx_premultiply(c);
            CHECK_EQ(gfx_premultiply(gfx_unpremultiply(p)), p);
        }
    CHECK_EQ(gfx_with_alpha(0xff102030, 0.5f), 0x80102030);
    CHECK_EQ(gfx_with_alpha(0x80102030, 2.0f), 0xff102030);
    CHECK_EQ(gfx_with_alpha(0x80102030, -1.0f), 0x00102030);
    CHECK_EQ(gfx_mix(0xff000000, 0xffffffff, 0), 0xff000000);
    CHECK_EQ(gfx_mix(0xff000000, 0xffffffff, 1), 0xffffffff);
    CHECK_EQ(gfx_mix(0xff000000, 0xffffffff, 0.5f), 0xff808080);
    /* fading to transparent keeps the colour */
    CHECK_EQ(gfx_mix(0xffff0000, GFX_TRANSPARENT, 0.5f) & 0x00ffffff, 0xff0000);
    CHECK_EQ(gfx_mix(0xffff0000, GFX_TRANSPARENT, 0.5f) >> 24, 0x80);
    CHECK_EQ(GFX_RGB(1, 2, 3), 0xff010203);
    CHECK_EQ(GFX_RGBA(1, 2, 3, 4), 0x04010203);
}

TEST(core_rects)
{
    gfx_rect a = {0, 0, 10, 10}, b = {5, 5, 10, 10}, e = {3, 3, 0, 5};
    gfx_rect i = gfx_rect_intersect(a, b), u = gfx_rect_union(a, b);
    CHECK(i.x == 5 && i.y == 5 && i.w == 5 && i.h == 5);
    CHECK(u.x == 0 && u.y == 0 && u.w == 15 && u.h == 15);
    CHECK(gfx_rect_empty(gfx_rect_intersect(a, gfx_rect_make(10, 0, 5, 5))));
    CHECK(gfx_rect_empty(gfx_rect_intersect(a, e)));
    u = gfx_rect_union(a, e);
    CHECK(u.w == 10 && u.h == 10);
    CHECK(gfx_rect_contains(a, 0, 0) && gfx_rect_contains(a, 9, 9));
    CHECK(!gfx_rect_contains(a, 10, 9) && !gfx_rect_contains(a, -1, 0));
    /* no overflow with extreme values */
    i = gfx_rect_intersect(gfx_rect_make(0x7ffffff0, 0, 100, 100), gfx_rect_make(0, 0, 0x7fffffff, 10));
    CHECK(i.w == 15 && i.h == 10);
}

/* Regions against a bitmap model. */
static void region_paint(const gfx_region *r, uint8_t map[64][64])
{
    memset(map, 0, 64 * 64);
    for (int i = 0; i < r->count; i++) {
        gfx_rect q = r->rects[i];
        for (int y = q.y; y < q.y + q.h; y++)
            for (int x = q.x; x < q.x + q.w; x++) {
                CHECK(x >= 0 && y >= 0 && x < 64 && y < 64);
                CHECK_EQ(map[y][x], 0);         /* rectangles must not overlap */
                map[y][x]++;
            }
    }
}

TEST(core_region_random)
{
    for (int round = 0; round < 200; round++) {
        gfx_region r;
        uint8_t model[64][64], map[64][64];
        bool exact = true;
        memset(model, 0, sizeof(model));
        gfx_region_clear(&r);
        CHECK(gfx_region_empty(&r));
        for (int step = 0; step < 12; step++) {
            gfx_rect q = {test_range(0, 55), test_range(0, 55), test_range(1, 8), test_range(1, 8)};
            int op = test_range(0, 3), before = r.count;
            for (int y = 0; y < 64; y++)
                for (int x = 0; x < 64; x++) {
                    bool in = gfx_rect_contains(q, x, y);
                    if (op <= 1 && in) model[y][x] = 1;
                    if (op == 2 && in) model[y][x] = 0;
                    if (op == 3 && !in) model[y][x] = 0;
                }
            if (op <= 1) gfx_region_add(&r, q);
            else if (op == 2) gfx_region_subtract(&r, q);
            else gfx_region_intersect(&r, q);
            CHECK(r.count <= GFX_REGION_MAX);
            /* merging or keeping a rectangle whole makes the region a superset */
            if (r.count == 1 && before > 4) exact = false;
            if (op == 2 && r.count >= GFX_REGION_MAX - 3) exact = false;
        }
        region_paint(&r, map);
        int cmp = exact ? memcmp(map, model, sizeof(map)) : 0;
        CHECK_EQ(cmp, 0);
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++)
                if (model[y][x] && !map[y][x]) {
                    CHECK(!"region lost a pixel");
                    return;
                }
    }
}

TEST(core_region_basic)
{
    gfx_region r;
    gfx_region_clear(&r);
    gfx_region_add(&r, gfx_rect_make(0, 0, 10, 10));
    gfx_region_add(&r, gfx_rect_make(10, 0, 10, 10));   /* joins into one */
    CHECK_EQ(r.count, 1);
    CHECK_EQ(r.rects[0].w, 20);
    gfx_region_add(&r, gfx_rect_make(5, 5, 2, 2));      /* already covered */
    CHECK_EQ(r.count, 1);
    gfx_region_subtract(&r, gfx_rect_make(5, 0, 10, 10));
    CHECK_EQ(r.count, 2);
    gfx_rect b = gfx_region_bounds(&r);
    CHECK(b.x == 0 && b.w == 20 && b.h == 10);
    gfx_region_intersect(&r, gfx_rect_make(0, 0, 3, 3));
    CHECK_EQ(r.count, 1);
    gfx_region_subtract(&r, gfx_rect_make(0, 0, 100, 100));
    CHECK(gfx_region_empty(&r));
    /* many scattered rectangles overflow into the bounding box */
    for (int i = 0; i < 40; i++) gfx_region_add(&r, gfx_rect_make(i * 3, i * 3, 2, 2));
    CHECK(r.count >= 1 && r.count <= GFX_REGION_MAX);
    b = gfx_region_bounds(&r);
    CHECK(b.x == 0 && b.y == 0 && b.w == 119 && b.h == 119);
}

/* --- pixel rows against the definition ----------------------------------------- */
static uint32_t ref_scale(uint32_t p, unsigned a)
{
    uint32_t out = 0;
    for (int s = 0; s < 32; s += 8) out |= round255((p >> s & 255) * a) << s;
    return out;
}
static uint32_t ref_over(uint32_t d, uint32_t s) { return s + ref_scale(d, 255 - (s >> 24)); }

static uint32_t random_premul(void)
{
    uint32_t a = test_random() & 255, pick = test_random() % 6;
    if (pick == 0) a = 255;
    if (pick == 1) a = 0;
    uint32_t c = test_random();
    return a << 24 | ((c & 255) * a / 255) << 16 | ((c >> 8 & 255) * a / 255) << 8 | ((c >> 16 & 255) * a / 255);
}

TEST(core_rows_match_reference)
{
    uint32_t d[64], s[64], want[64], got[64];
    uint8_t cov[64];
    for (int round = 0; round < 3000; round++) {
        int n = test_range(1, 45), off = test_range(0, 3), alpha = test_range(0, 255);
        int kind = round % 6;
        if (round % 11 == 0) alpha = 255;
        uint32_t color = random_premul();
        for (int i = 0; i < 64; i++) {
            d[i] = random_premul(), s[i] = random_premul();
            cov[i] = (uint8_t)(test_random() % 5 == 0 ? 255 : test_random() % 4 == 0 ? 0 : test_random());
        }
        memcpy(got, d, sizeof(d));
        memcpy(want, d, sizeof(d));
        for (int i = off; i < off + n; i++) {
            unsigned c = cov[i], ca = alpha < 255 ? round255(c * (unsigned)alpha) : c;
            switch (kind) {
            case 0: want[i] = ref_over(d[i], s[i]); break;
            case 1: want[i] = alpha ? ref_over(d[i], alpha < 255 ? ref_scale(s[i], (unsigned)alpha) : s[i]) : d[i]; break;
            case 2: want[i] = ca ? ref_over(d[i], ca < 255 ? ref_scale(s[i], ca) : s[i]) : d[i]; break;
            case 3: want[i] = ref_over(d[i], color); break;
            case 4: want[i] = c ? ref_over(d[i], c < 255 ? ref_scale(color, c) : color) : d[i]; break;
            default: want[i] = color; break;
            }
        }
        switch (kind) {
        case 0: gfx_row_over(got + off, s + off, n); break;
        case 1: gfx_row_over_alpha(got + off, s + off, n, alpha); break;
        case 2: gfx_row_over_cov(got + off, s + off, cov + off, n, alpha); break;
        case 3: gfx_row_solid(got + off, n, color); break;
        case 4: gfx_row_solid_cov(got + off, cov + off, n, color); break;
        default: gfx_row_fill(got + off, n, color); break;
        }
        if (memcmp(got, want, sizeof(got))) {
            for (int i = 0; i < 64; i++)
                if (got[i] != want[i]) {
                    test_fail(__FILE__, __LINE__, "kind %d n %d at %d: got %08x want %08x (d %08x s %08x cov %d alpha %d)",
                              kind, n, i - off, got[i], want[i], d[i], s[i], cov[i], alpha);
                    break;
                }
            return;
        }
    }
}

TEST(core_coverage_rows)
{
    uint8_t a[80], b[80], out[80];
    for (int round = 0; round < 200; round++) {
        int n = test_range(1, 70), alpha = test_range(0, 255);
        for (int i = 0; i < 80; i++) a[i] = (uint8_t)test_random(), b[i] = (uint8_t)test_random();
        gfx_cov_mul(out, a, b, n);
        for (int i = 0; i < n; i++) CHECK_EQ(out[i], round255((unsigned)a[i] * b[i]));
        gfx_cov_scale(out, a, n, alpha);
        for (int i = 0; i < n; i++) CHECK_EQ(out[i], round255((unsigned)a[i] * (unsigned)alpha));
    }
}

TEST(core_surface_blits)
{
    gfx_surface *a = gfx_surface_create(8, 6), *b = gfx_surface_create(4, 4);
    CHECK(a && b);
    CHECK(!gfx_surface_create(0, 5) && !gfx_surface_create(5, -1) && !gfx_surface_create(40000, 2));
    CHECK_EQ(px_at(a, 3, 3), 0);
    gfx_clear(a, gfx_rect_make(-5, -5, 100, 100), 0xff101010);
    gfx_clear(b, gfx_rect_make(0, 0, 4, 4), 0x80800000);
    b->pixels[0] = 0xff00ff00;
    /* clipped on every side */
    gfx_copy(a, 6, 4, b, gfx_rect_make(0, 0, 4, 4));
    CHECK_EQ(px_at(a, 6, 4), 0xff00ff00);
    CHECK_EQ(px_at(a, 7, 5), 0x80800000);
    CHECK_EQ(px_at(a, 5, 4), 0xff101010);
    gfx_copy(a, -2, -3, b, gfx_rect_make(0, 0, 4, 4));
    CHECK_EQ(px_at(a, 0, 0), 0x80800000);
    CHECK_EQ(px_at(a, 1, 0), 0x80800000);
    CHECK_EQ(px_at(a, 2, 0), 0xff101010);
    gfx_copy(a, 0, 0, b, gfx_rect_make(-1, -1, 2, 2));  /* source clipped: lands at 1,1 */
    CHECK_EQ(px_at(a, 1, 1), 0xff00ff00);
    gfx_copy(a, 100, 100, b, gfx_rect_make(0, 0, 4, 4));
    gfx_copy(a, 0, 0, b, gfx_rect_make(4, 4, 4, 4));
    /* over */
    gfx_clear(a, gfx_rect_make(0, 0, 8, 6), 0xff101010);
    gfx_over(a, 0, 0, b, gfx_rect_make(0, 0, 4, 4), 255);
    CHECK_EQ(px_at(a, 0, 0), 0xff00ff00);
    CHECK_EQ(px_at(a, 1, 0), ref_over(0xff101010, 0x80800000));
    gfx_over(a, 4, 0, b, gfx_rect_make(0, 0, 4, 4), 128);
    CHECK_EQ(px_at(a, 5, 0), ref_over(0xff101010, ref_scale(0x80800000, 128)));
    gfx_over(a, 4, 3, b, gfx_rect_make(0, 0, 4, 4), 0);
    CHECK_EQ(px_at(a, 5, 5), 0xff101010);
    /* an opaque source ignores its alpha byte */
    b->opaque = true;
    b->pixels[5] = 0x00336699;
    gfx_copy(a, 0, 0, b, gfx_rect_make(1, 1, 1, 1));
    CHECK_EQ(px_at(a, 0, 0), 0xff336699);
    gfx_over(a, 0, 0, b, gfx_rect_make(1, 1, 1, 1), 255);
    CHECK_EQ(px_at(a, 0, 0), 0xff336699);
    gfx_clear(a, gfx_rect_make(0, 0, 1, 1), 0xff000000);
    gfx_over(a, 0, 0, b, gfx_rect_make(1, 1, 1, 1), 128);
    CHECK_EQ(px_at(a, 0, 0), ref_over(0xff000000, ref_scale(0xff336699, 128)));
    gfx_surface_destroy(a);
    gfx_surface_destroy(b);
    gfx_surface_destroy(NULL);
}

TEST(core_scroll_in_place)
{
    gfx_surface *s = gfx_surface_create(6, 6);
    for (int i = 0; i < 36; i++) s->pixels[i] = 0xff000000u | (uint32_t)i;
    gfx_copy(s, 0, 2, s, gfx_rect_make(0, 0, 6, 4));    /* down: must not smear */
    for (int y = 2; y < 6; y++)
        for (int x = 0; x < 6; x++) CHECK_EQ(px_at(s, x, y) & 255, (y - 2) * 6 + x);
    for (int i = 0; i < 36; i++) s->pixels[i] = 0xff000000u | (uint32_t)i;
    gfx_copy(s, 0, 0, s, gfx_rect_make(0, 2, 6, 4));    /* up */
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 6; x++) CHECK_EQ(px_at(s, x, y) & 255, (y + 2) * 6 + x);
    for (int i = 0; i < 36; i++) s->pixels[i] = 0xff000000u | (uint32_t)i;
    gfx_copy(s, 2, 0, s, gfx_rect_make(0, 0, 4, 6));    /* right, inside rows */
    for (int y = 0; y < 6; y++)
        for (int x = 2; x < 6; x++) CHECK_EQ(px_at(s, x, y) & 255, y * 6 + x - 2);
    gfx_surface_destroy(s);
}

TEST(core_wrap)
{
    uint32_t mem[12 * 4];
    gfx_surface s = gfx_surface_wrap(mem, 10, 4, 12, true);
    memset(mem, 0xee, sizeof(mem));
    CHECK(s.width == 10 && s.stride == 12 && s.opaque && !s.owned);
    gfx_clear(&s, gfx_rect_make(0, 0, 10, 4), 0xff000001);
    CHECK_EQ(mem[9], 0xff000001);
    CHECK_EQ(mem[10], 0xeeeeeeee);                      /* padding is not touched */
    CHECK_EQ(mem[12], 0xff000001);
    s = gfx_surface_wrap(NULL, 10, 4, 12, false);
    CHECK_EQ(s.width, 0);
    gfx_clear(&s, gfx_rect_make(0, 0, 10, 4), 1);       /* must be harmless */
    s = gfx_surface_wrap(mem, 10, 4, 5, false);
    CHECK_EQ(s.height, 0);
}

/* --- blur ------------------------------------------------------------------------- */
static void ref_box(const double *in, double *out, int n, int box)
{
    int r = box / 2;
    for (int x = 0; x < n; x++) {
        double sum = 0;
        for (int k = -r; k <= r; k++) sum += in[GFX_CLAMP(x + k, 0, n - 1)];
        out[x] = sum / box;
    }
}

TEST(core_blur_boxes)
{
    int b[3];
    gfx_blur_boxes(0.0f, b);
    CHECK(b[0] == 1 && b[1] == 1 && b[2] == 1);
    for (float sigma = 1.0f; sigma < 60; sigma += 0.37f) {
        gfx_blur_boxes(sigma, b);
        double var = 0;
        for (int i = 0; i < 3; i++) {
            CHECK(b[i] >= 1 && (b[i] & 1));
            var += ((double)b[i] * b[i] - 1) / 12;
        }
        /* the variance of the three boxes matches the Gaussian closely */
        CHECK_NEAR(sqrt(var), sigma, 0.4 + sigma * 0.02);
    }
}

TEST(core_blur)
{
    gfx_surface *s = gfx_surface_create(40, 30);
    /* flat stays flat, exactly */
    gfx_clear(s, gfx_rect_make(0, 0, 40, 30), 0x80402010);
    gfx_blur(s, gfx_rect_make(0, 0, 40, 30), 9);
    for (int i = 0; i < 40 * 30; i++) CHECK_EQ(s->pixels[i], 0x80402010);
    /* a single row impulse spreads symmetrically and keeps its energy */
    gfx_clear(s, gfx_rect_make(0, 0, 40, 30), 0);
    for (int y = 0; y < 30; y++) s->pixels[y * 40 + 20] = 0xffffffff;
    gfx_blur(s, gfx_rect_make(0, 0, 40, 30), 6);
    int total = 0, boxes[3];
    for (int x = 0; x < 40; x++) total += (int)(px_at(s, x, 15) & 255);
    CHECK(total >= 250 && total <= 260);
    for (int d = 1; d < 15; d++) {
        CHECK_EQ(px_at(s, 20 - d, 15), px_at(s, 20 + d, 15));
        CHECK(px_at(s, 20 + d, 15) <= px_at(s, 20 + d - 1, 15));
    }
    CHECK_EQ(px_at(s, 20, 3), px_at(s, 20, 27));        /* constant along the line */
    /* compare one column profile with three ideal box filters */
    double in[40], t1[40], t2[40];
    for (int x = 0; x < 40; x++) in[x] = x == 20 ? 255 : 0;
    gfx_blur_boxes(3.0f, boxes);
    ref_box(in, t1, 40, boxes[0]);
    ref_box(t1, t2, 40, boxes[1]);
    ref_box(t2, t1, 40, boxes[2]);
    for (int x = 0; x < 40; x++) CHECK_NEAR((double)(px_at(s, x, 15) & 255), t1[x], 1.6);
    /* only the rectangle changes, and pixels outside are not read */
    gfx_clear(s, gfx_rect_make(0, 0, 40, 30), 0xffffffff);
    gfx_clear(s, gfx_rect_make(10, 10, 10, 10), 0xff000000);
    gfx_blur(s, gfx_rect_make(10, 10, 10, 10), 8);
    CHECK_EQ(px_at(s, 9, 15), 0xffffffff);
    CHECK_EQ(px_at(s, 12, 12), 0xff000000);
    gfx_blur(s, gfx_rect_make(-50, -50, 500, 500), 0);
    gfx_blur(s, gfx_rect_make(100, 100, 5, 5), 5);
    gfx_blur(s, gfx_rect_make(0, 0, 1, 1), 50);
    /* huge radius on a small area: the mean */
    gfx_clear(s, gfx_rect_make(0, 0, 40, 30), 0xff000000);
    gfx_clear(s, gfx_rect_make(0, 0, 20, 30), 0xffffffff);
    gfx_blur(s, gfx_rect_make(0, 0, 40, 30), 2000);
    CHECK(px_at(s, 0, 0) >> 24 == 255);
    CHECK((px_at(s, 0, 0) & 255) > (px_at(s, 39, 0) & 255));
    gfx_surface_destroy(s);
}

TEST(core_blur_alpha)
{
    uint8_t m[31 * 31];
    memset(m, 0, sizeof(m));
    m[15 * 31 + 15] = 255;
    gfx_blur_alpha(m, 31, 31, 2.0f);
    int total = 0;
    for (int i = 0; i < 31 * 31; i++) total += m[i];
    CHECK(total > 200 && total < 300);
    for (int d = 1; d < 10; d++) {
        CHECK_EQ(m[15 * 31 + 15 - d], m[15 * 31 + 15 + d]);
        CHECK_EQ(m[(15 - d) * 31 + 15], m[(15 + d) * 31 + 15]);
        /* rows are rounded before columns, so the two directions differ by a step */
        CHECK_NEAR(m[(15 - d) * 31 + 15], m[15 * 31 + 15 + d], 1);
    }
}

/* --- scaling ------------------------------------------------------------------------- */
TEST(core_scale)
{
    gfx_surface *src = gfx_surface_create(8, 8), *dst = gfx_surface_create(16, 16);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            src->pixels[y * 8 + x] = 0xff000000u | (uint32_t)(x * 32) << 16 | (uint32_t)(y * 32) << 8
                                     | (uint32_t)((x ^ y) & 1 ? 200 : 100);
    /* 2:1 is the mean of each 2 x 2 block */
    gfx_scale(dst, gfx_rect_make(0, 0, 4, 4), src, gfx_rect_make(0, 0, 8, 8));
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            uint32_t p = px_at(dst, x, y);
            CHECK_EQ(p >> 24, 255);
            CHECK_EQ(p >> 16 & 255, x * 64 + 16);
            CHECK_EQ(p >> 8 & 255, y * 64 + 16);
            CHECK_EQ(p & 255, 150);
        }
    /* 1:1 is a copy, also clipped */
    gfx_clear(dst, gfx_rect_make(0, 0, 16, 16), 0);
    gfx_scale(dst, gfx_rect_make(12, 12, 8, 8), src, gfx_rect_make(0, 0, 8, 8));
    CHECK_EQ(px_at(dst, 12, 12), px_at(src, 0, 0));
    CHECK_EQ(px_at(dst, 15, 15), px_at(src, 3, 3));
    /* 1:2 bilinear: output pixel 2k+1 lies a quarter past source pixel k */
    gfx_surface *ramp = gfx_surface_create(4, 1), *wide = gfx_surface_create(8, 2);
    for (int x = 0; x < 4; x++) ramp->pixels[x] = 0xff000000u | (uint32_t)(x * 80);
    gfx_scale(wide, gfx_rect_make(0, 0, 8, 2), ramp, gfx_rect_make(0, 0, 4, 1));
    CHECK_EQ(px_at(wide, 0, 0) & 255, 0);               /* clamped at the edge */
    CHECK_EQ(px_at(wide, 1, 0) & 255, 20);
    CHECK_EQ(px_at(wide, 2, 0) & 255, 60);
    CHECK_EQ(px_at(wide, 3, 0) & 255, 100);
    CHECK_EQ(px_at(wide, 7, 1) & 255, 240);
    /* flat colours survive any ratio exactly */
    gfx_clear(src, gfx_rect_make(0, 0, 8, 8), 0x80402010);
    for (int w = 1; w <= 16; w += 3)
        for (int h = 1; h <= 16; h += 5) {
            gfx_clear(dst, gfx_rect_make(0, 0, 16, 16), 0);
            gfx_scale(dst, gfx_rect_make(0, 0, w, h), src, gfx_rect_make(1, 1, 6, 5));
            for (int y = 0; y < 16; y++)
                for (int x = 0; x < 16; x++) CHECK_EQ(px_at(dst, x, y), x < w && y < h ? 0x80402010u : 0u);
        }
    /* the clipped part of a large destination equals the same part unclipped */
    for (int i = 0; i < 64; i++) src->pixels[i] = 0xff000000u | test_random() >> 8;
    gfx_surface *big = gfx_surface_create(40, 40);
    gfx_scale(big, gfx_rect_make(0, 0, 40, 40), src, gfx_rect_make(0, 0, 8, 8));
    gfx_scale(dst, gfx_rect_make(-10, -20, 40, 40), src, gfx_rect_make(0, 0, 8, 8));
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) CHECK_EQ(px_at(dst, x, y), px_at(big, x + 10, y + 20));
    /* 3:1 shrink of a part of the source */
    gfx_scale(dst, gfx_rect_make(0, 0, 2, 2), src, gfx_rect_make(1, 1, 6, 6));
    unsigned sum = 0;
    for (int y = 1; y < 4; y++)
        for (int x = 1; x < 4; x++) sum += px_at(src, x, y) & 255;
    CHECK_NEAR((double)(px_at(dst, 0, 0) & 255), sum / 9.0, 1.01);
    gfx_scale(dst, gfx_rect_make(0, 0, 0, 5), src, gfx_rect_make(0, 0, 8, 8));
    gfx_scale(dst, gfx_rect_make(0, 0, 5, 5), src, gfx_rect_make(20, 20, 8, 8));
    gfx_surface_destroy(src);
    gfx_surface_destroy(dst);
    gfx_surface_destroy(ramp);
    gfx_surface_destroy(wide);
    gfx_surface_destroy(big);
}

TEST(core_adjust)
{
    gfx_surface *s = gfx_surface_create(9, 1);
    for (int x = 0; x < 9; x++) s->pixels[x] = 0xff000000u | 200u << 16 | 100u << 8 | 50u;
    gfx_adjust(s, gfx_rect_make(0, 0, 9, 1), 1.0f, 0.0f);
    CHECK_EQ(px_at(s, 0, 0), 0xffc86432);
    gfx_adjust(s, gfx_rect_make(0, 0, 9, 1), 0.0f, 0.0f);   /* grey: luma 54 r + 183 g + 19 b */
    unsigned l = (54 * 200 + 183 * 100 + 19 * 50) >> 8;
    for (int x = 0; x < 9; x++) CHECK_EQ(px_at(s, x, 0), 0xff000000u | l << 16 | l << 8 | l);
    gfx_adjust(s, gfx_rect_make(0, 0, 9, 1), 1.0f, 0.2f);
    for (int x = 0; x < 9; x++) CHECK_EQ(px_at(s, x, 0) & 255, l + 51);
    gfx_adjust(s, gfx_rect_make(0, 0, 9, 1), 1.0f, -1.0f);
    for (int x = 0; x < 9; x++) CHECK_EQ(px_at(s, x, 0), 0xff000000);
    /* stays premultiplied: channels never exceed alpha */
    for (int x = 0; x < 9; x++) s->pixels[x] = 0x80000000u | 0x80u << 16 | 0x10u << 8 | 0x70u;
    gfx_adjust(s, gfx_rect_make(0, 0, 9, 1), 3.0f, 0.5f);
    for (int x = 0; x < 9; x++) {
        uint32_t p = px_at(s, x, 0);
        CHECK_EQ(p, px_at(s, 0, 0));
        CHECK_EQ(p >> 24, 0x80);
        CHECK((p >> 16 & 255) <= 0x80 && (p >> 8 & 255) <= 0x80 && (p & 255) <= 0x80);
    }
    CHECK_EQ(px_at(s, 0, 0) >> 16 & 255, 0x80);
    gfx_surface_destroy(s);
}
