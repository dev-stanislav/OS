/* A TrueType font assembled in memory, so that text tests have exact
 * expectations and do not depend on installed fonts; and the loader for real
 * fonts used by the tests that only need "some font".
 *
 * 1000 units per em.  Glyphs:
 *   0 .notdef (no outline)        advance 500
 *   1 A  square 100..500 x 0..700           600
 *   2 V  triangle (0,700) (600,700) (300,0) 600
 *   3 space                                 250
 *   4 o  four quadratic arcs, 0..600 x 0..500   600
 *   5 B  composite: A, and A at half size moved by (600, 0)   1000
 *   6 c  only off-curve points (0,0) (400,0) (400,400) (0,400)   500
 *   7 U+0301 combining mark, square 0..100 x 550..650            0
 *   8 x  square 0..400 x 0..500     500
 *   9 U+1F600 square 0..800 x 0..800 (cmap format 12 only)   900
 *  10 -  rectangle 50..250 x 200..300   300
 *  11 U+0416 square as A               700
 *  12 .  square 50..150 x 0..100       200
 *  13 U+2026 rectangle 50..650 x 0..100 (only in the GPOS variant)   700
 * Kerning: A V -100, V A -80; the GPOS variant adds V o -40 through an
 * extension lookup with class pairs. */
#include "test.h"
#include <stdlib.h>

struct buf { uint8_t *p; size_t n, cap; };

static void put8(struct buf *b, unsigned v)
{
    if (b->n == b->cap) {
        b->cap = b->cap ? b->cap * 2 : 1024;
        b->p = realloc(b->p, b->cap);
    }
    b->p[b->n++] = (uint8_t)v;
}
static void put16(struct buf *b, unsigned v) { put8(b, v >> 8), put8(b, v); }
static void put32(struct buf *b, uint32_t v) { put16(b, v >> 16), put16(b, v & 0xffff); }
static void patch16(struct buf *b, size_t at, unsigned v) { b->p[at] = (uint8_t)(v >> 8), b->p[at + 1] = (uint8_t)v; }
static void pad4(struct buf *b) { while (b->n & 3) put8(b, 0); }

struct pt { int x, y, on; };

/* A simple glyph with 16-bit deltas and one flag byte per point. */
static void simple_glyph(struct buf *b, const struct pt *p, int n, const int *ends, int nends)
{
    int x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768;
    for (int i = 0; i < n; i++) {
        x0 = GFX_MIN(x0, p[i].x), x1 = GFX_MAX(x1, p[i].x);
        y0 = GFX_MIN(y0, p[i].y), y1 = GFX_MAX(y1, p[i].y);
    }
    put16(b, (unsigned)nends);
    put16(b, (unsigned)x0), put16(b, (unsigned)y0), put16(b, (unsigned)x1), put16(b, (unsigned)y1);
    for (int i = 0; i < nends; i++) put16(b, (unsigned)ends[i]);
    put16(b, 0);
    for (int i = 0; i < n; i++) put8(b, p[i].on ? 1 : 0);
    for (int i = 0; i < n; i++) put16(b, (unsigned)(p[i].x - (i ? p[i - 1].x : 0)));
    for (int i = 0; i < n; i++) put16(b, (unsigned)(p[i].y - (i ? p[i - 1].y : 0)));
    pad4(b);
}

static void square(struct buf *b, int x0, int y0, int x1, int y1)
{
    struct pt p[4] = {{x0, y0, 1}, {x0, y1, 1}, {x1, y1, 1}, {x1, y0, 1}};
    int end = 3;
    simple_glyph(b, p, 4, &end, 1);
}

static void build_glyf(struct buf *glyf, uint32_t offsets[15])
{
    int end3 = 3, end2 = 2, end7 = 7;
    offsets[0] = offsets[1] = 0;                /* .notdef is empty */
    /* A: short vectors, "same" flags and 16-bit deltas mixed */
    put16(glyf, 1);
    put16(glyf, 100), put16(glyf, 0), put16(glyf, 500), put16(glyf, 700);
    put16(glyf, 3), put16(glyf, 0);
    put8(glyf, 0x33), put8(glyf, 0x11), put8(glyf, 0x21), put8(glyf, 0x11);
    put8(glyf, 100), put16(glyf, 400);          /* x: +100 short, same, +400, same */
    put16(glyf, 700), put16(glyf, (unsigned)-700);
    pad4(glyf);
    offsets[2] = (uint32_t)glyf->n;
    struct pt v[3] = {{0, 700, 1}, {600, 700, 1}, {300, 0, 1}};
    simple_glyph(glyf, v, 3, &end2, 1);
    offsets[3] = offsets[4] = (uint32_t)glyf->n;        /* space is empty */
    struct pt o[8] = {{300, 0, 1}, {0, 0, 0}, {0, 250, 1}, {0, 500, 0}, {300, 500, 1}, {600, 500, 0},
                      {600, 250, 1}, {600, 0, 0}};
    simple_glyph(glyf, o, 8, &end7, 1);
    offsets[5] = (uint32_t)glyf->n;
    /* B: two components */
    put16(glyf, 0xffff);
    put16(glyf, 100), put16(glyf, 0), put16(glyf, 850), put16(glyf, 700);
    put16(glyf, 0x0001 | 0x0002 | 0x0020), put16(glyf, 1), put16(glyf, 0), put16(glyf, 0);
    put16(glyf, 0x0001 | 0x0002 | 0x0008), put16(glyf, 1);      /* A again ... */
    put16(glyf, 600), put16(glyf, 0);                   /* ... moved by (600, 0) ... */
    put16(glyf, 0x2000);                                /* ... at scale 0.5 */
    pad4(glyf);
    offsets[6] = (uint32_t)glyf->n;
    struct pt c[4] = {{0, 0, 0}, {0, 400, 0}, {400, 400, 0}, {400, 0, 0}};
    simple_glyph(glyf, c, 4, &end3, 1);
    offsets[7] = (uint32_t)glyf->n;
    square(glyf, 0, 550, 100, 650);
    offsets[8] = (uint32_t)glyf->n;
    /* x: one flag with a repeat count */
    put16(glyf, 1);
    put16(glyf, 0), put16(glyf, 0), put16(glyf, 400), put16(glyf, 500);
    put16(glyf, 3), put16(glyf, 0);
    put8(glyf, 0x09), put8(glyf, 3);
    put16(glyf, 0), put16(glyf, 0), put16(glyf, 400), put16(glyf, 0);
    put16(glyf, 0), put16(glyf, 500), put16(glyf, 0), put16(glyf, (unsigned)-500);
    pad4(glyf);
    offsets[9] = (uint32_t)glyf->n;
    square(glyf, 0, 0, 800, 800);
    offsets[10] = (uint32_t)glyf->n;
    square(glyf, 50, 200, 250, 300);
    offsets[11] = (uint32_t)glyf->n;
    square(glyf, 100, 0, 500, 700);
    offsets[12] = (uint32_t)glyf->n;
    square(glyf, 50, 0, 150, 100);
    offsets[13] = (uint32_t)glyf->n;
    square(glyf, 50, 0, 650, 100);
    offsets[14] = (uint32_t)glyf->n;
}

struct mapping { uint32_t cp; unsigned glyph; };
static const struct mapping mappings[] = {
    {0x20, 3}, {0x2d, 10}, {0x2e, 12}, {0x41, 1}, {0x42, 5}, {0x56, 2}, {0x63, 6}, {0x6f, 4},
    {0x78, 8}, {0x301, 7}, {0x416, 11}, {0x2026, 13}, {0x1f600, 9}};

static void build_cmap(struct buf *b, bool with_ellipsis)
{
    /* format 4 segments: 0x41..0x42 goes through the glyph id array */
    struct { unsigned start, end, glyph; bool array; } seg[16];
    int n = 0;
    for (int i = 0; i < GFX_COUNT(mappings); i++) {
        if (mappings[i].cp > 0xffff || mappings[i].cp == 0x42) continue;
        if (mappings[i].cp == 0x2026 && !with_ellipsis) continue;
        seg[n].start = seg[n].end = mappings[i].cp;
        seg[n].glyph = mappings[i].glyph;
        seg[n].array = mappings[i].cp == 0x41;
        if (seg[n].array) seg[n].end = 0x42;
        n++;
    }
    seg[n].start = seg[n].end = 0xffff, seg[n].glyph = 0, seg[n].array = false;
    n++;
    put16(b, 0), put16(b, 2);
    put16(b, 3), put16(b, 1), put32(b, 20);
    size_t second = b->n;
    put16(b, 3), put16(b, 10), put32(b, 0);
    size_t start = b->n;
    put16(b, 4), put16(b, 0), put16(b, 0);
    put16(b, (unsigned)n * 2), put16(b, 0), put16(b, 0), put16(b, 0);
    for (int i = 0; i < n; i++) put16(b, seg[i].end);
    put16(b, 0);
    for (int i = 0; i < n; i++) put16(b, seg[i].start);
    for (int i = 0; i < n; i++) put16(b, seg[i].array ? 0 : (seg[i].glyph - seg[i].start) & 0xffff);
    for (int i = 0; i < n; i++) put16(b, seg[i].array ? (unsigned)(n - i) * 2 : 0);
    put16(b, 1), put16(b, 5);                           /* glyph id array: A, B */
    patch16(b, start + 2, (unsigned)(b->n - start));
    /* format 12 */
    b->p[second + 4] = 0, b->p[second + 5] = 0;
    patch16(b, second + 6, (unsigned)b->n);
    size_t s12 = b->n;
    int groups = 0;
    put16(b, 12), put16(b, 0), put32(b, 0), put32(b, 0), put32(b, 0);
    for (int i = 0; i < GFX_COUNT(mappings); i++) {
        if (mappings[i].cp == 0x2026 && !with_ellipsis) continue;
        put32(b, mappings[i].cp), put32(b, mappings[i].cp), put32(b, mappings[i].glyph);
        groups++;
    }
    patch16(b, s12 + 6, (unsigned)(b->n - s12));
    patch16(b, s12 + 14, (unsigned)groups);
}

static void build_kern(struct buf *b)
{
    put16(b, 0), put16(b, 1);
    put16(b, 0), put16(b, 6 + 8 + 12), put16(b, 0x0001);
    put16(b, 2), put16(b, 12), put16(b, 1), put16(b, 0);
    put16(b, 1), put16(b, 2), put16(b, (unsigned)-100);
    put16(b, 2), put16(b, 1), put16(b, (unsigned)-80);
}

static void build_gpos(struct buf *b)
{
    put32(b, 0x00010000);
    put16(b, 10), put16(b, 12), put16(b, 28);           /* scripts, features, lookups */
    put16(b, 0);                                        /* no scripts */
    /* feature list at 12: one 'kern' feature with lookups 0 and 1 */
    put16(b, 1), put8(b, 'k'), put8(b, 'e'), put8(b, 'r'), put8(b, 'n'), put16(b, 8);
    put16(b, 0), put16(b, 2), put16(b, 0), put16(b, 1);
    /* lookup list at 28 */
    size_t list = b->n;
    put16(b, 2), put16(b, 6), put16(b, 0);
    /* lookup 0: pair adjustment format 1, A V = -100 */
    size_t l0 = b->n;
    put16(b, 2), put16(b, 0), put16(b, 1), put16(b, 8);
    size_t s0 = b->n;
    put16(b, 1), put16(b, 12), put16(b, 0x0004), put16(b, 0), put16(b, 1), put16(b, 18);
    put16(b, 1), put16(b, 1), put16(b, 1);              /* coverage: glyph 1 */
    put16(b, 1), put16(b, 2), put16(b, (unsigned)-100); /* pair set: V */
    (void)s0;
    /* lookup 1: extension to format 2 with classes, V A = -80, V o = -40 */
    size_t l1 = b->n;
    patch16(b, list + 4, (unsigned)(l1 - list));
    (void)l0;
    put16(b, 9), put16(b, 0), put16(b, 1), put16(b, 8);
    put16(b, 1), put16(b, 2), put32(b, 8);
    size_t s1 = b->n;
    put16(b, 2), put16(b, 0), put16(b, 0x0005), put16(b, 0), put16(b, 0), put16(b, 0);
    put16(b, 2), put16(b, 3);
    for (int c1 = 0; c1 < 2; c1++)
        for (int c2 = 0; c2 < 3; c2++) {
            put16(b, 0);                                /* x placement, unused */
            put16(b, c1 == 1 ? (c2 == 1 ? (unsigned)-80 : c2 == 2 ? (unsigned)-40 : 0) : 0);
        }
    patch16(b, s1 + 2, (unsigned)(b->n - s1));
    put16(b, 2), put16(b, 1), put16(b, 2), put16(b, 2), put16(b, 0);    /* coverage: range 2..2 */
    patch16(b, s1 + 8, (unsigned)(b->n - s1));
    put16(b, 1), put16(b, 2), put16(b, 1), put16(b, 1);                 /* class 1: glyph 2 */
    patch16(b, s1 + 10, (unsigned)(b->n - s1));
    put16(b, 2), put16(b, 2), put16(b, 1), put16(b, 1), put16(b, 1), put16(b, 4), put16(b, 4), put16(b, 2);
}

static const uint8_t *build(size_t *size, bool gpos)
{
    static const unsigned advances[14] = {500, 600, 600, 250, 600, 1000, 500, 0, 500, 900, 300, 700, 200, 700};
    struct buf tables[9], out = {NULL, 0, 0};
    const char *tags[9] = {"head", "hhea", "maxp", "OS/2", "hmtx", "cmap", "loca", "glyf", gpos ? "GPOS" : "kern"};
    uint32_t offsets[15];
    memset(tables, 0, sizeof(tables));
    struct buf *b = &tables[0];                         /* head */
    put32(b, 0x00010000), put32(b, 0), put32(b, 0), put32(b, 0x5f0f3cf5);
    put16(b, 0), put16(b, 1000);
    for (int i = 0; i < 16; i++) put8(b, 0);
    put16(b, 0), put16(b, 0), put16(b, 1000), put16(b, 800);
    put16(b, 0), put16(b, 8), put16(b, 2), put16(b, 1), put16(b, 0);
    b = &tables[1];                                     /* hhea */
    put32(b, 0x00010000), put16(b, 800), put16(b, (unsigned)-200), put16(b, 100);
    for (int i = 0; i < 12; i++) put16(b, 0);
    put16(b, 14);
    b = &tables[2];                                     /* maxp */
    put32(b, 0x00010000), put16(b, 14);
    for (int i = 0; i < 13; i++) put16(b, 0);
    b = &tables[3];                                     /* OS/2 version 2 */
    put16(b, 2);
    for (int i = 0; i < 42; i++) put16(b, 0);
    put16(b, 500), put16(b, 700);                       /* sxHeight at 86, sCapHeight at 88 */
    for (int i = 0; i < 3; i++) put16(b, 0);
    b = &tables[4];
    for (int i = 0; i < 14; i++) put16(b, advances[i]), put16(b, 0);
    build_cmap(&tables[5], gpos);
    build_glyf(&tables[7], offsets);
    for (int i = 0; i < 15; i++) put32(&tables[6], offsets[i]);
    if (gpos) build_gpos(&tables[8]);
    else build_kern(&tables[8]);

    put32(&out, 0x00010000), put16(&out, 9), put16(&out, 0), put16(&out, 0), put16(&out, 0);
    size_t at = 12 + 9 * 16;
    for (int i = 0; i < 9; i++) {
        for (int k = 0; k < 4; k++) put8(&out, (unsigned)tags[i][k]);
        put32(&out, 0), put32(&out, (uint32_t)at), put32(&out, (uint32_t)tables[i].n);
        at += (tables[i].n + 3) & ~(size_t)3;
    }
    for (int i = 0; i < 9; i++) {
        for (size_t k = 0; k < tables[i].n; k++) put8(&out, tables[i].p[k]);
        pad4(&out);
        free(tables[i].p);
    }
    *size = out.n;
    return out.p;
}

const uint8_t *test_font_data(size_t *size, bool gpos)
{
    static const uint8_t *data[2];
    static size_t sizes[2];
    if (!data[gpos]) data[gpos] = build(&sizes[gpos], gpos);
    *size = sizes[gpos];
    return data[gpos];
}

/* Fonts of the system image when the tree has them, else common free ones. */
gfx_font *test_real_font(int which)
{
    static const char *const ui[] = {"assets/dist/Fonts/Inter-Regular.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                     "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", NULL};
    static const char *const mono[] = {"assets/dist/Fonts/JetBrainsMono-Regular.ttf",
                                       "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
                                       "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf", NULL};
    const char *dir = getenv("GFX_TEST_FONTS");
    static bool told;
    if (dir) {
        char path[600];
        snprintf(path, sizeof(path), "%s/%s", dir, which ? "JetBrainsMono-Regular.ttf" : "Inter-Regular.ttf");
        gfx_font *f = gfx_font_load(path);
        if (f) return f;
    }
    for (const char *const *p = which ? mono : ui; *p; p++) {
        gfx_font *f = gfx_font_load(*p);
        if (f) return f;
    }
    if (!told) printf("note: no TrueType font found (set GFX_TEST_FONTS), real font tests skipped\n");
    told = true;
    return NULL;
}
