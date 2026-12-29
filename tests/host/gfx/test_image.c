/* DEFLATE, PNG, JPEG, BMP, GIF, QOI: reference files from independent
 * encoders (fixtures.h), files built here byte by byte, and round trips. */
#include "test.h"
#include "fixtures.h"

struct buf { uint8_t *p; size_t n, cap; };
static void put(struct buf *b, const void *data, size_t n)
{
    if (b->n + n > b->cap) {
        b->cap = (b->n + n) * 2 + 64;
        b->p = realloc(b->p, b->cap);
    }
    if (n) memcpy(b->p + b->n, data, n);
    b->n += n;
}
static void put8(struct buf *b, unsigned v) { uint8_t c = (uint8_t)v; put(b, &c, 1); }
static void le16(struct buf *b, unsigned v) { put8(b, v), put8(b, v >> 8); }
static void le32(struct buf *b, uint32_t v) { le16(b, v & 0xffff), le16(b, v >> 16); }
static void be32(struct buf *b, uint32_t v) { put8(b, v >> 24), put8(b, v >> 16), put8(b, v >> 8), put8(b, v); }

static uint32_t premul(unsigned r, unsigned g, unsigned b, unsigned a)
{
    return gfx_premultiply(GFX_RGBA(r, g, b, a));
}

/* --- deflate ---------------------------------------------------------------- */
TEST(image_checksums)
{
    CHECK_EQ(gfx_crc32(0, "123456789", 9), 0xcbf43926);
    CHECK_EQ(gfx_crc32(gfx_crc32(0, "1234", 4), "56789", 5), 0xcbf43926);
    CHECK_EQ(gfx_crc32(0, "", 0), 0);
    CHECK_EQ(gfx_adler32(1, "Wikipedia", 9), 0x11e60398);
    CHECK_EQ(gfx_adler32(gfx_adler32(1, "Wiki", 4), "pedia", 5), 0x11e60398);
    uint8_t big[70000];
    memset(big, 0xff, sizeof(big));                     /* the sums would overflow without the modulo */
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < sizeof(big); i++) a = (a + 255) % 65521, b = (b + a) % 65521;
    CHECK_EQ(gfx_adler32(1, big, sizeof(big)), b << 16 | a);
}

TEST(image_inflate_reference_streams)
{
    size_t n = 0;
    uint8_t *out = gfx_inflate(fx_deflate_dynamic, sizeof(fx_deflate_dynamic), 0, &n);
    CHECK(out && n == sizeof(fx_text) && !memcmp(out, fx_text, n));
    free(out);
    out = gfx_inflate(fx_deflate_fixed, sizeof(fx_deflate_fixed), 100, &n);
    CHECK(out && n == 9 && !memcmp(out, "abcabcabc", 9));
    free(out);
    out = gfx_inflate(fx_deflate_stored, sizeof(fx_deflate_stored), 100, &n);
    CHECK(out && n == 100 && !memcmp(out, fx_text, 100));
    free(out);
    out = gfx_zlib_inflate(fx_zlib, sizeof(fx_zlib), 0, &n);
    CHECK(out && n == sizeof(fx_text) && !memcmp(out, fx_text, n));
    free(out);
    /* the limit is enforced, exactly */
    out = gfx_inflate(fx_deflate_dynamic, sizeof(fx_deflate_dynamic), sizeof(fx_text), &n);
    CHECK(out != NULL);
    free(out);
    CHECK(!gfx_inflate(fx_deflate_dynamic, sizeof(fx_deflate_dynamic), sizeof(fx_text) - 1, &n));
    out = gfx_inflate_exact(fx_deflate_dynamic, sizeof(fx_deflate_dynamic), sizeof(fx_text));
    CHECK(out && !memcmp(out, fx_text, sizeof(fx_text)));
    free(out);
    CHECK(!gfx_inflate_exact(fx_deflate_dynamic, sizeof(fx_deflate_dynamic), sizeof(fx_text) + 1));
    CHECK(!gfx_inflate_exact(fx_deflate_dynamic, sizeof(fx_deflate_dynamic), sizeof(fx_text) - 1));
    CHECK(!gfx_inflate_exact(fx_deflate_stored, sizeof(fx_deflate_stored), 0));
    /* truncated at every length: an error, never a crash or a hang */
    for (size_t len = 0; len < sizeof(fx_deflate_dynamic); len++)
        CHECK(!gfx_inflate(fx_deflate_dynamic, len, 0, &n));
    for (size_t len = 0; len < sizeof(fx_deflate_stored); len++)
        CHECK(!gfx_inflate(fx_deflate_stored, len, 0, &n));
    CHECK(!gfx_inflate(NULL, 10, 0, &n));
    CHECK(!gfx_inflate("\x07", 1, 0, &n));              /* reserved block type */
    CHECK(!gfx_zlib_inflate("\x78\x9c", 2, 0, &n));
    CHECK(!gfx_zlib_inflate("\x79\x9c\x03\x00\x00\x00\x00\x01", 8, 0, &n));
    /* an empty stream is an empty, non-NULL result */
    out = gfx_inflate("\x03\x00", 2, 0, &n);
    CHECK(out && n == 0);
    free(out);
}

TEST(image_inflate_repeated_runs)
{
    uint8_t raw[8193];
    for (int period = 1; period <= 33; ++period) {
        for (int i = 0; i < GFX_COUNT(raw); ++i) raw[i] = (uint8_t)(i % period);
        size_t compressed = 0;
        void *stream = gfx_deflate(raw, sizeof(raw), &compressed);
        void *pixels = gfx_inflate_exact(stream, compressed, sizeof(raw));
        CHECK(pixels && !memcmp(pixels, raw, sizeof(raw)));
        free(pixels);
        free(stream);
    }
}

TEST(image_deflate_round_trip)
{
    static const size_t sizes[] = {0, 1, 2, 3, 4, 257, 258, 259, 4096, 65535, 65536, 65537, 200000};
    for (int kind = 0; kind < 4; kind++)
        for (int i = 0; i < GFX_COUNT(sizes); i++) {
            size_t n = sizes[i], zn = 0, on = 0;
            uint8_t *in = malloc(n + 1);
            for (size_t k = 0; k < n; k++) {
                switch (kind) {
                case 0: in[k] = (uint8_t)test_random(); break;                       /* noise */
                case 1: in[k] = 0; break;                                            /* one long run */
                case 2: in[k] = fx_text[(k * 7 + k / 300) % sizeof(fx_text)]; break; /* text-like */
                default: in[k] = (uint8_t)(test_random() % 4 ? in[k ? k - 1 : 0] : test_random() & 3);
                }
            }
            uint8_t *z = gfx_deflate(in, n, &zn);
            CHECK(z != NULL);
            uint8_t *out = z ? gfx_inflate(z, zn, n ? n : 1, &on) : NULL;
            CHECK(out != NULL);
            if (out) CHECK(on == n && !memcmp(out, in, n));
            if (kind == 0) CHECK(zn <= n + n / 1000 + 16);              /* stored blocks bound the size */
            if (kind == 1 && n >= 4096) CHECK(zn < n / 100 + 32);
            if (kind == 3 && n >= 4096) CHECK(zn < n / 2);
            free(in);
            free(z);
            free(out);
        }
    size_t zn = 0;
    uint8_t *z = gfx_deflate(fx_text, sizeof(fx_text), &zn);
    CHECK(z != NULL);
    /* the reference zlib needs about a quarter; a real match finder gets close */
    CHECK(zn < sizeof(fx_text) / 3);
    if (test_verbose) printf("     %zu bytes of text -> %zu (zlib -9: %zu)\n", sizeof(fx_text), zn, sizeof(fx_deflate_dynamic));
    free(z);
}

/* --- PNG ----------------------------------------------------------------------- */
TEST(image_png_reference_files)
{
    gfx_surface *s = gfx_image_decode(fx_png_rgba, sizeof(fx_png_rgba));
    CHECK(s && s->width == 5 && s->height == 6 && !s->opaque);
    if (s)
        for (int y = 0; y < 6; y++)
            for (int x = 0; x < 5; x++)
                CHECK_EQ(px_at(s, x, y), premul((unsigned)x * 50, (unsigned)y * 40, (unsigned)(x * y * 8),
                                                (unsigned)(255 - x * 20 - y * 10)));
    gfx_surface_destroy(s);
    static const uint32_t palette[4] = {0xffff0000, 0x8000ff00, 0x000000ff, 0xffffffff};
    s = gfx_image_decode(fx_png_pal2_adam7, sizeof(fx_png_pal2_adam7));
    CHECK(s && s->width == 9 && s->height == 9);
    if (s)
        for (int y = 0; y < 9; y++)
            for (int x = 0; x < 9; x++) CHECK_EQ(px_at(s, x, y), gfx_premultiply(palette[(x + 2 * y) % 4]));
    gfx_surface_destroy(s);
    s = gfx_image_decode(fx_png_ga16, sizeof(fx_png_ga16));
    CHECK(s && s->width == 3 && s->height == 2);
    if (s)
        for (int y = 0; y < 2; y++)
            for (int x = 0; x < 3; x++) {
                unsigned g = ((0x1234u * (unsigned)(x + 1)) & 0xffff) >> 8, a = (0xffffu - 0x2000u * (unsigned)y) >> 8;
                CHECK_EQ(px_at(s, x, y), premul(g, g, g, a));
            }
    gfx_surface_destroy(s);
    int w, h;
    const char *fmt;
    CHECK(gfx_image_info(fx_png_rgba, sizeof(fx_png_rgba), &w, &h, &fmt));
    CHECK(w == 5 && h == 6 && !strcmp(fmt, "png"));
}

static void png_chunk(struct buf *b, const char *type, const uint8_t *body, size_t n)
{
    be32(b, (uint32_t)n);
    put(b, type, 4);
    put(b, body, n);
    be32(b, gfx_crc32(gfx_crc32(0, type, 4), body, n));
}

/* Builds a PNG with random samples and checks every decoded pixel. */
static void png_case(int type, int depth, bool interlace)
{
    static const uint8_t px0[7] = {0, 4, 0, 2, 0, 1, 0}, py0[7] = {0, 0, 4, 0, 2, 0, 1};
    static const uint8_t pdx[7] = {8, 8, 4, 4, 2, 2, 1}, pdy[7] = {8, 8, 8, 4, 4, 2, 2};
    enum { W = 13, H = 11 };
    static const int channels[7] = {1, 0, 3, 1, 2, 0, 4};
    int nch = channels[type];
    uint16_t samples[H][W][4];
    uint8_t palette[256 * 3], trns[256];
    struct buf raw = {NULL, 0, 0}, file = {NULL, 0, 0};
    unsigned max = (1u << depth) - 1;
    bool key = type == 0 || type == 2;                  /* colour key transparency */
    for (int i = 0; i < 256 * 3; i++) palette[i] = (uint8_t)test_random();
    for (int i = 0; i < 256; i++) trns[i] = (uint8_t)test_random();
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            for (int c = 0; c < nch; c++) samples[y][x][c] = (uint16_t)(test_random() & max);
    for (int c = 0; c < nch; c++) samples[3][4][c] = samples[0][0][c];     /* the key appears twice */
    for (int pass = 0; pass < (interlace ? 7 : 1); pass++) {
        int x0 = interlace ? px0[pass] : 0, y0 = interlace ? py0[pass] : 0;
        int dx = interlace ? pdx[pass] : 1, dy = interlace ? pdy[pass] : 1;
        if (x0 >= W) continue;
        for (int y = y0; y < H; y += dy) {
            uint32_t acc = 0;
            int nbits = 0;
            put8(&raw, 0);
            for (int x = x0; x < W; x += dx)
                for (int c = 0; c < nch; c++) {
                    acc = acc << depth | samples[y][x][c];
                    nbits += depth;
                    while (nbits >= 8) put8(&raw, acc >> (nbits - 8)), nbits -= 8;
                }
            if (nbits) put8(&raw, acc << (8 - nbits));
        }
    }
    size_t zn = 0;
    uint8_t *z = gfx_deflate(raw.p, raw.n, &zn);
    struct buf idat = {NULL, 0, 0}, ihdr = {NULL, 0, 0};
    put(&idat, "\x78\x01", 2);
    put(&idat, z, zn);
    be32(&idat, gfx_adler32(1, raw.p, raw.n));
    be32(&ihdr, W), be32(&ihdr, H);
    put8(&ihdr, (unsigned)depth), put8(&ihdr, (unsigned)type), put8(&ihdr, 0), put8(&ihdr, 0), put8(&ihdr, interlace);
    put(&file, "\x89PNG\r\n\x1a\n", 8);
    png_chunk(&file, "IHDR", ihdr.p, ihdr.n);
    png_chunk(&file, "gAMA", (const uint8_t *)"\0\0\xb1\x8f", 4);         /* must be ignored */
    if (type == 3) {
        png_chunk(&file, "PLTE", palette, 3u << depth);
        png_chunk(&file, "tRNS", trns, (size_t)1 << (depth - 1));        /* shorter than the palette */
    } else if (key) {
        uint8_t k[6];
        for (int c = 0; c < nch; c++) k[c * 2] = (uint8_t)(samples[0][0][c] >> 8), k[c * 2 + 1] = (uint8_t)samples[0][0][c];
        png_chunk(&file, "tRNS", k, (size_t)nch * 2);
    }
    /* the data split over two IDAT chunks */
    png_chunk(&file, "IDAT", idat.p, idat.n / 2);
    png_chunk(&file, "IDAT", idat.p + idat.n / 2, idat.n - idat.n / 2);
    png_chunk(&file, "IEND", NULL, 0);

    gfx_surface *s = gfx_image_decode(file.p, file.n);
    if (!s) test_fail(__FILE__, __LINE__, "type %d depth %d interlace %d: %s", type, depth, interlace, gfx_image_error());
    for (int y = 0; s && y < H; y++)
        for (int x = 0; x < W; x++) {
            const uint16_t *v = samples[y][x];
            unsigned c[4] = {0, 0, 0, 255};
#define TO8(v) (depth == 16 ? (unsigned)(v) >> 8 : (unsigned)(v) * 255 / max)
            if (type == 3) {
                c[0] = palette[v[0] * 3], c[1] = palette[v[0] * 3 + 1], c[2] = palette[v[0] * 3 + 2];
                c[3] = v[0] < (1u << (depth - 1)) ? trns[v[0]] : 255;
            } else if (nch <= 2) {
                c[0] = c[1] = c[2] = TO8(v[0]);
                if (nch == 2) c[3] = TO8(v[1]);
            } else {
                c[0] = TO8(v[0]), c[1] = TO8(v[1]), c[2] = TO8(v[2]);
                if (nch == 4) c[3] = TO8(v[3]);
            }
#undef TO8
            if (key && !memcmp(v, samples[0][0], (size_t)nch * 2)) c[3] = 0;
            uint32_t want = premul(c[0], c[1], c[2], c[3]);
            if (px_at(s, x, y) != want) {
                test_fail(__FILE__, __LINE__, "type %d depth %d interlace %d at %d,%d: %08x, expected %08x",
                          type, depth, interlace, x, y, px_at(s, x, y), want);
                y = H;
                break;
            }
        }
    gfx_surface_destroy(s);
    free(z);
    free(raw.p);
    free(idat.p);
    free(ihdr.p);
    free(file.p);
}

TEST(image_png_all_formats)
{
    static const struct { int type, depth; } formats[] = {
        {0, 1}, {0, 2}, {0, 4}, {0, 8}, {0, 16}, {2, 8}, {2, 16}, {3, 1}, {3, 2}, {3, 4}, {3, 8},
        {4, 8}, {4, 16}, {6, 8}, {6, 16}};
    for (int i = 0; i < GFX_COUNT(formats); i++) {
        png_case(formats[i].type, formats[i].depth, false);
        png_case(formats[i].type, formats[i].depth, true);
    }
}

TEST(image_png_encode)
{
    gfx_surface *s = gfx_surface_create(37, 23);
    for (int alpha = 0; alpha < 2; alpha++) {
        for (int y = 0; y < 23; y++)
            for (int x = 0; x < 37; x++)
                s->pixels[y * 37 + x] = premul((unsigned)x * 6, (unsigned)y * 10, (unsigned)(x ^ y) * 5,
                                               alpha ? (unsigned)(x * 7 + y) & 255 : 255);
        void *png = NULL;
        size_t size = 0;
        CHECK(gfx_image_encode_png(s, &png, &size));
        CHECK(size > 60 && !memcmp(png, "\x89PNG\r\n\x1a\n", 8));
        CHECK_EQ(((uint8_t *)png)[25], alpha ? 6 : 2);  /* colour type: alpha only when needed */
        gfx_surface *d = gfx_image_decode(png, size);
        CHECK(d && d->width == 37 && d->height == 23 && d->opaque == !alpha);
        if (d) CHECK_EQ(memcmp(d->pixels, s->pixels, 37 * 23 * 4), 0);
        /* every chunk carries a correct CRC and the stream a correct Adler-32 */
        const uint8_t *p = png;
        for (size_t at = 8; at + 12 <= size;) {
            uint32_t len = (uint32_t)p[at] << 24 | (uint32_t)p[at + 1] << 16 | (uint32_t)p[at + 2] << 8 | p[at + 3];
            uint32_t crc = (uint32_t)p[at + 8 + len] << 24 | (uint32_t)p[at + 9 + len] << 16
                           | (uint32_t)p[at + 10 + len] << 8 | p[at + 11 + len];
            CHECK_EQ(gfx_crc32(0, p + at + 4, len + 4), crc);
            at += 12 + len;
        }
        gfx_surface_destroy(d);
        free(png);
    }
    /* a photo-like gradient compresses well thanks to the row filters */
    gfx_surface *g = gfx_surface_create(256, 64);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 256; x++) g->pixels[y * 256 + x] = premul((unsigned)x, (unsigned)(x + y) & 255, (unsigned)y * 4, 255);
    void *png = NULL;
    size_t size = 0;
    CHECK(gfx_image_encode_png(g, &png, &size));
    CHECK(size < 256 * 64 * 3 / 20);
    if (test_verbose) printf("     256 x 64 gradient: %zu bytes\n", size);
    free(png);
    gfx_surface_destroy(g);
    gfx_surface_destroy(s);
    CHECK(!gfx_image_encode_png(NULL, &png, &size));
}

/* --- BMP ----------------------------------------------------------------------- */
static void bmp_header(struct buf *b, int w, int h, int bpp, int compression, uint32_t colors, size_t offset)
{
    put(b, "BM", 2);
    le32(b, 0), le32(b, 0), le32(b, (uint32_t)offset);
    le32(b, 40), le32(b, (uint32_t)w), le32(b, (uint32_t)h), le16(b, 1), le16(b, (unsigned)bpp);
    le32(b, (uint32_t)compression), le32(b, 0), le32(b, 2835), le32(b, 2835), le32(b, colors), le32(b, 0);
}

TEST(image_bmp)
{
    struct buf b = {NULL, 0, 0};
    gfx_surface *s;
    /* 24 bits, bottom-up, rows padded to four bytes: 3 x 2 */
    bmp_header(&b, 3, 2, 24, 0, 0, 54);
    for (int y = 1; y >= 0; y--) {
        for (int x = 0; x < 3; x++) put8(&b, (unsigned)(x * 10)), put8(&b, (unsigned)(y * 100)), put8(&b, (unsigned)(200 + x));
        put8(&b, 0xee), put8(&b, 0xee), put8(&b, 0xee);
    }
    s = gfx_image_decode(b.p, b.n);
    CHECK(s && s->width == 3 && s->height == 2 && s->opaque);
    if (s)
        for (int y = 0; y < 2; y++)
            for (int x = 0; x < 3; x++)
                CHECK_EQ(px_at(s, x, y), GFX_RGB(200 + x, y * 100, x * 10));
    gfx_surface_destroy(s);
    /* 32 bits, top-down (negative height); the fourth byte is not alpha */
    b.n = 0;
    bmp_header(&b, 2, 2, 32, 0, 0, 54);
    b.p[22] = 0xfe, b.p[23] = b.p[24] = b.p[25] = 0xff;
    for (int i = 0; i < 4; i++) put8(&b, (unsigned)i), put8(&b, 50), put8(&b, 60), put8(&b, 0);
    s = gfx_image_decode(b.p, b.n);
    CHECK(s && s->height == 2 && s->opaque);
    if (s) {
        CHECK_EQ(px_at(s, 0, 0), GFX_RGB(60, 50, 0));
        CHECK_EQ(px_at(s, 1, 1), GFX_RGB(60, 50, 3));
    }
    gfx_surface_destroy(s);
    /* 16 bits: 5-5-5 by default, 5-6-5 with bit fields */
    b.n = 0;
    bmp_header(&b, 2, 1, 16, 0, 0, 54);
    le16(&b, 31u << 10 | 0u << 5 | 15), le16(&b, 0x7fff);
    s = gfx_image_decode(b.p, b.n);
    CHECK(s != NULL);
    if (s) {
        CHECK_EQ(px_at(s, 0, 0), GFX_RGB(255, 0, 15 * 255 / 31));
        CHECK_EQ(px_at(s, 1, 0), 0xffffffff);
    }
    gfx_surface_destroy(s);
    b.n = 0;
    bmp_header(&b, 2, 1, 16, 3, 0, 66);
    le32(&b, 0xf800), le32(&b, 0x07e0), le32(&b, 0x001f);
    le16(&b, 0x07e0), le16(&b, 0xf81f);
    s = gfx_image_decode(b.p, b.n);
    CHECK(s != NULL);
    if (s) {
        CHECK_EQ(px_at(s, 0, 0), GFX_RGB(0, 255, 0));
        CHECK_EQ(px_at(s, 1, 0), GFX_RGB(255, 0, 255));
    }
    gfx_surface_destroy(s);
    /* palettes: 8, 4 and 1 bit */
    for (int bpp = 8; bpp >= 1; bpp = bpp == 8 ? 4 : bpp == 4 ? 1 : 0) {
        int colors = 1 << bpp, w = 9;
        b.n = 0;
        bmp_header(&b, w, 1, bpp, 0, 0, 54 + (size_t)colors * 4);
        for (int i = 0; i < colors; i++) put8(&b, (unsigned)i), put8(&b, (unsigned)(255 - i)), put8(&b, (unsigned)(i * 7)), put8(&b, 0);
        uint8_t row[12] = {0};
        for (int x = 0; x < w; x++) {
            unsigned v = (unsigned)(x * 5 + 1) % (unsigned)colors;
            if (bpp == 8) row[x] = (uint8_t)v;
            else row[x * bpp / 8] |= (uint8_t)(v << (8 - bpp - (x * bpp) % 8));
        }
        put(&b, row, (((size_t)w * (size_t)bpp + 31) / 32) * 4);
        s = gfx_image_decode(b.p, b.n);
        CHECK(s != NULL);
        for (int x = 0; s && x < w; x++) {
            unsigned v = (unsigned)(x * 5 + 1) % (unsigned)colors;
            CHECK_EQ(px_at(s, x, 0), GFX_RGB(v * 7, 255 - v, v));
        }
        gfx_surface_destroy(s);
    }
    /* RLE8: runs, literal runs with padding, end of line, delta, end of bitmap */
    b.n = 0;
    bmp_header(&b, 6, 3, 8, 1, 4, 54 + 16);
    static const uint8_t pal[16] = {0, 0, 0, 0, 0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 0};
    static const uint8_t rle[] = {4, 1, 2, 2, 0, 0,             /* bottom row: 1 1 1 1 2 2 */
                                  0, 3, 3, 2, 1, 0, 0, 0,       /* middle: literal 3 2 1, then end of line */
                                  0, 2, 2, 0, 3, 3, 0, 1};      /* top: skip two, three 3s */
    put(&b, pal, 16);
    put(&b, rle, sizeof(rle));
    s = gfx_image_decode(b.p, b.n);
    CHECK(s != NULL);
    if (s) {
        static const uint32_t c[4] = {0xff000000, 0xffff0000, 0xff00ff00, 0xff0000ff};
        static const uint8_t want[3][6] = {{0, 0, 3, 3, 3, 0}, {3, 2, 1, 0, 0, 0}, {1, 1, 1, 1, 2, 2}};
        for (int y = 0; y < 3; y++)
            for (int x = 0; x < 6; x++) CHECK_EQ(px_at(s, x, y), c[want[y][x]]);
    }
    gfx_surface_destroy(s);
    /* the old OS/2 header with three byte palette entries */
    b.n = 0;
    put(&b, "BM", 2);
    le32(&b, 0), le32(&b, 0), le32(&b, 26 + 6);
    le32(&b, 12), le16(&b, 2), le16(&b, 1), le16(&b, 1), le16(&b, 1);
    put(&b, "\x10\x20\x30\x40\x50\x60", 6);
    put(&b, "\x40\0\0\0", 4);
    s = gfx_image_decode(b.p, b.n);
    CHECK(s != NULL);
    if (s) {
        CHECK_EQ(px_at(s, 0, 0), GFX_RGB(0x30, 0x20, 0x10));
        CHECK_EQ(px_at(s, 1, 0), GFX_RGB(0x60, 0x50, 0x40));
    }
    gfx_surface_destroy(s);
    free(b.p);
}

TEST(image_bmp_encode)
{
    gfx_surface *s = gfx_surface_create(7, 5);
    for (int alpha = 0; alpha < 2; alpha++) {
        for (int i = 0; i < 35; i++)
            s->pixels[i] = premul((unsigned)i * 7, (unsigned)(255 - i * 3), (unsigned)i, alpha ? (unsigned)(i * 7 + 10) : 255);
        void *bmp = NULL;
        size_t size = 0;
        int w, h;
        const char *fmt;
        CHECK(gfx_image_encode_bmp(s, &bmp, &size));
        CHECK(gfx_image_info(bmp, size, &w, &h, &fmt) && w == 7 && h == 5 && !strcmp(fmt, "bmp"));
        gfx_surface *d = gfx_image_decode(bmp, size);
        CHECK(d && d->opaque == !alpha);
        if (d) CHECK_EQ(memcmp(d->pixels, s->pixels, 35 * 4), 0);
        gfx_surface_destroy(d);
        free(bmp);
    }
    gfx_surface_destroy(s);
}

/* --- QOI ----------------------------------------------------------------------- */
TEST(image_qoi)
{
    struct buf b = {NULL, 0, 0};
    put(&b, "qoif", 4);
    be32(&b, 4), be32(&b, 3), put8(&b, 4), put8(&b, 0);
    put8(&b, 0xfe), put8(&b, 10), put8(&b, 20), put8(&b, 30);   /* RGB */
    put8(&b, 0xc0 | 1);                                         /* run of 2 more */
    put8(&b, 0x40 | 3 << 4 | 2 << 2 | 0);                       /* diff +1 0 -2 */
    put8(&b, 0xff), put8(&b, 1), put8(&b, 2), put8(&b, 3), put8(&b, 128);  /* RGBA */
    put8(&b, 0x80 | 40), put8(&b, 10 << 4 | 5);                 /* luma: dg +8, dr-dg +2, db-dg -3 */
    put8(&b, (10 * 3 + 20 * 5 + 30 * 7 + 255 * 11) & 63);       /* index: the first pixel again */
    put8(&b, 0xc0 | 4);                                         /* run of 5: the rest */
    put(&b, "\0\0\0\0\0\0\0\1", 8);
    gfx_surface *s = gfx_image_decode(b.p, b.n);
    CHECK(s && s->width == 4 && s->height == 3 && !s->opaque);
    if (s) {
        CHECK_EQ(px_at(s, 0, 0), GFX_RGB(10, 20, 30));
        CHECK_EQ(px_at(s, 2, 0), GFX_RGB(10, 20, 30));
        CHECK_EQ(px_at(s, 3, 0), GFX_RGB(11, 20, 28));
        CHECK_EQ(px_at(s, 0, 1), premul(1, 2, 3, 128));
        CHECK_EQ(px_at(s, 1, 1), premul(11, 10, 8, 128));
        CHECK_EQ(px_at(s, 2, 1), GFX_RGB(10, 20, 30));
        CHECK_EQ(px_at(s, 3, 2), GFX_RGB(10, 20, 30));
    }
    gfx_surface_destroy(s);
    int w, h;
    const char *fmt;
    CHECK(gfx_image_info(b.p, b.n, &w, &h, &fmt) && w == 4 && h == 3 && !strcmp(fmt, "qoi"));
    b.p[12] = 3;                                        /* RGB only: alpha is ignored */
    s = gfx_image_decode(b.p, b.n);
    CHECK(s && s->opaque);
    if (s) CHECK_EQ(px_at(s, 0, 1), GFX_RGB(1, 2, 3));
    gfx_surface_destroy(s);
    free(b.p);
}

/* --- GIF ----------------------------------------------------------------------- */
TEST(image_gif)
{
    const uint32_t red = 0xffff0000, green = 0xff00ff00, blue = 0xff0000ff;
    gfx_frame *frames = NULL;
    int n = gfx_gif_frames(fx_gif, sizeof(fx_gif), &frames);
    CHECK_EQ(n, 4);
    if (n != 4) return;
    CHECK(frames[0].delay_ms == 100 && frames[1].delay_ms == 200 && frames[2].delay_ms == 100
          && frames[3].delay_ms == 50);
    for (int f = 0; f < 4; f++) {
        gfx_surface *s = frames[f].surface;
        CHECK(s && s->width == 8 && s->height == 6);
        for (int y = 0; y < 6; y++)
            for (int x = 0; x < 8; x++) {
                bool in2 = x >= 2 && x < 6 && y >= 1 && y < 5;
                uint32_t want = red;
                /* frame 2: an interlaced checker with transparent holes */
                if (f == 1 && in2 && !((x - 2 + y - 1) & 1)) want = green;
                /* its area is cleared afterwards (disposal: background) */
                if (f >= 2 && in2) want = 0;
                /* frame 3 has its own palette and is removed again (disposal: previous) */
                if (f == 2 && x >= 6 && y >= 4) want = (x - 6 + y - 4) & 1 ? 0xffffff00 : 0xffffffff;
                if (f == 3 && x == 0 && y == 0) want = blue;
                if (px_at(s, x, y) != want)
                    test_fail(__FILE__, __LINE__, "frame %d at %d,%d: %08x, expected %08x", f, x, y, px_at(s, x, y), want);
            }
        gfx_surface_destroy(s);
    }
    free(frames);
    gfx_surface *first = gfx_image_decode(fx_gif, sizeof(fx_gif));
    CHECK(first && px_at(first, 3, 3) == red);
    gfx_surface_destroy(first);
    int w, h;
    const char *fmt;
    CHECK(gfx_image_info(fx_gif, sizeof(fx_gif), &w, &h, &fmt) && w == 8 && h == 6 && !strcmp(fmt, "gif"));
    CHECK_EQ(gfx_gif_frames("GIF89a", 6, &frames), -1);
    CHECK_EQ(gfx_gif_frames(fx_png_rgba, sizeof(fx_png_rgba), &frames), -1);
}

/* --- JPEG ---------------------------------------------------------------------- */
/* What make_fixtures.py drew: a grey ramp and four flat blocks. */
static void jpeg_expect(int x, int y, int rgb[3])
{
    static const int flat[2][2][3] = {{{220, 40, 40}, {40, 180, 60}}, {{50, 70, 220}, {230, 210, 50}}};
    if (x < 16) rgb[0] = rgb[1] = rgb[2] = 16 + x * 8 + y * 3;
    else memcpy(rgb, flat[y / 16][(x - 16) / 16], sizeof(int) * 3);
}

static void jpeg_check(const char *name, const uint8_t *data, size_t size, bool grey, int orientation)
{
    gfx_surface *s = gfx_image_decode(data, size);
    int w = orientation == 6 ? 32 : 48, h = orientation == 6 ? 48 : 32, iw, ih, worst = 0;
    const char *fmt;
    if (!s) {
        test_fail(__FILE__, __LINE__, "%s: %s", name, gfx_image_error());
        return;
    }
    CHECK(s->width == w && s->height == h && s->opaque);
    CHECK(gfx_image_info(data, size, &iw, &ih, &fmt) && iw == w && ih == h && !strcmp(fmt, "jpeg"));
    for (int y = 0; y < s->height && s->width == w && s->height == h; y++)
        for (int x = 0; x < s->width; x++) {
            /* orientation 6: the stored picture is turned a quarter clockwise */
            int ox = orientation == 6 ? y : x, oy = orientation == 6 ? 31 - x : y, want[3];
            /* flat areas away from the borders between them, where chroma blends */
            bool inner = ox < 16 ? ox < 13 : ((ox - 16) % 16 >= 3 && (ox - 16) % 16 <= 12 && oy % 16 >= 3 && oy % 16 <= 12);
            if (!inner) continue;
            jpeg_expect(ox, oy, want);
            uint32_t p = px_at(s, x, y);
            int got[3] = {(int)(p >> 16 & 255), (int)(p >> 8 & 255), (int)(p & 255)};
            if (grey) {
                int l = (want[0] * 299 + want[1] * 587 + want[2] * 114 + 500) / 1000;
                want[0] = want[1] = want[2] = l;
            }
            for (int k = 0; k < 3; k++) worst = GFX_MAX(worst, abs(got[k] - want[k]));
        }
    if (worst > 4) test_fail(__FILE__, __LINE__, "%s: off by %d levels", name, worst);
    if (test_verbose) printf("     %-22s worst error %d\n", name, worst);
    gfx_surface_destroy(s);
}

TEST(image_jpeg_reference_files)
{
    jpeg_check("4:4:4", fx_jpeg_444, sizeof(fx_jpeg_444), false, 1);
    jpeg_check("4:2:2", fx_jpeg_422, sizeof(fx_jpeg_422), false, 1);
    jpeg_check("4:2:0", fx_jpeg_420, sizeof(fx_jpeg_420), false, 1);
    jpeg_check("grey", fx_jpeg_grey, sizeof(fx_jpeg_grey), true, 1);
    jpeg_check("progressive", fx_jpeg_progressive, sizeof(fx_jpeg_progressive), false, 1);
    jpeg_check("restart markers", fx_jpeg_restart, sizeof(fx_jpeg_restart), false, 1);
    jpeg_check("progressive + restart", fx_jpeg_prog_restart, sizeof(fx_jpeg_prog_restart), false, 1);
    jpeg_check("EXIF orientation 6", fx_jpeg_orient6, sizeof(fx_jpeg_orient6), false, 6);
    gfx_surface *s = gfx_image_decode(fx_jpeg_cmyk, sizeof(fx_jpeg_cmyk));
    CHECK(s && s->width == 16);
    if (s) {
        uint32_t p = px_at(s, 8, 8);
        CHECK((p >> 16 & 255) >= 250 && (p >> 8 & 255) <= 6 && (p & 255) <= 6);
    }
    gfx_surface_destroy(s);
}

static double psnr(const gfx_surface *a, const gfx_surface *b)
{
    double sum = 0;
    for (int y = 0; y < a->height; y++)
        for (int x = 0; x < a->width; x++)
            for (int k = 0; k < 24; k += 8) {
                double d = (double)(px_at(a, x, y) >> k & 255) - (double)(px_at(b, x, y) >> k & 255);
                sum += d * d;
            }
    double mse = sum / (a->width * a->height * 3.0);
    return mse > 0 ? 10 * log10(255.0 * 255.0 / mse) : 99;
}

TEST(image_jpeg_encode)
{
    /* odd size: partial blocks on both sides */
    gfx_surface *s = gfx_surface_create(83, 61);
    for (int y = 0; y < 61; y++)
        for (int x = 0; x < 83; x++) {
            double r = 128 + 100 * sin(x * 0.11) * cos(y * 0.07), g = 128 + 90 * sin((x + y) * 0.05);
            double b = 40 + x * 2 + y * 0.5;
            s->pixels[y * 83 + x] = GFX_RGB((int)r, (int)g, (int)GFX_MIN(b, 255.0));
        }
    static const struct { int quality; double min_psnr; } cases[] = {{95, 38}, {85, 33}, {50, 28}, {5, 18}};
    size_t last = 1 << 30;
    for (int i = 0; i < GFX_COUNT(cases); i++) {
        void *jpg = NULL;
        size_t size = 0;
        CHECK(gfx_image_encode_jpeg(s, cases[i].quality, &jpg, &size));
        CHECK(size < last);                             /* lower quality, smaller file */
        last = size;
        gfx_surface *d = gfx_image_decode(jpg, size);
        CHECK(d && d->width == 83 && d->height == 61);
        if (d) {
            double q = psnr(s, d);
            if (q < cases[i].min_psnr) test_fail(__FILE__, __LINE__, "quality %d: PSNR %.1f dB", cases[i].quality, q);
            if (test_verbose) printf("     quality %3d: %5zu bytes, PSNR %.1f dB\n", cases[i].quality, size, q);
        }
        gfx_surface_destroy(d);
        free(jpg);
    }
    /* transparency is flattened onto white; a flat picture stays flat */
    gfx_clear(s, gfx_rect_make(0, 0, 83, 61), 0);
    void *jpg = NULL;
    size_t size = 0;
    CHECK(gfx_image_encode_jpeg(s, 90, &jpg, &size));
    gfx_surface *d = gfx_image_decode(jpg, size);
    CHECK(d != NULL);
    if (d) {
        CHECK_EQ(px_at(d, 0, 0), 0xffffffff);
        CHECK_EQ(px_at(d, 82, 60), 0xffffffff);
    }
    gfx_surface_destroy(d);
    free(jpg);
    gfx_surface_destroy(s);
}

/* --- hostile input ------------------------------------------------------------ */
static void decode_everything(const uint8_t *data, size_t size)
{
    gfx_frame *frames = NULL;
    int w, h;
    const char *fmt;
    gfx_surface_destroy(gfx_image_decode(data, size));
    gfx_image_info(data, size, &w, &h, &fmt);
    int n = gfx_gif_frames(data, size, &frames);
    for (int i = 0; i < n; i++) gfx_surface_destroy(frames[i].surface);
    free(frames);
}

TEST(image_truncated_files)
{
    static const struct { const uint8_t *p; size_t n; } files[] = {
        {fx_png_rgba, sizeof(fx_png_rgba)}, {fx_png_pal2_adam7, sizeof(fx_png_pal2_adam7)},
        {fx_png_ga16, sizeof(fx_png_ga16)}, {fx_gif, sizeof(fx_gif)}, {fx_jpeg_444, sizeof(fx_jpeg_444)},
        {fx_jpeg_420, sizeof(fx_jpeg_420)}, {fx_jpeg_progressive, sizeof(fx_jpeg_progressive)},
        {fx_jpeg_prog_restart, sizeof(fx_jpeg_prog_restart)}, {fx_jpeg_orient6, sizeof(fx_jpeg_orient6)},
        {fx_jpeg_cmyk, sizeof(fx_jpeg_cmyk)}};
    for (int i = 0; i < GFX_COUNT(files); i++)
        for (size_t len = 0; len < files[i].n; len += len < 700 ? 1 : 7) {
            /* an exact-size heap copy lets the sanitizer catch any read past the end */
            uint8_t *copy = malloc(len ? len : 1);
            memcpy(copy, files[i].p, len);
            decode_everything(copy, len);
            free(copy);
        }
}

TEST(image_absurd_headers)
{
    struct buf b = {NULL, 0, 0};
    /* PNG that claims 16384 x 16384 with a few bytes of data */
    uint8_t ihdr[13] = {0, 0, 0x40, 0, 0, 0, 0x40, 0, 8, 6, 0, 0, 0};
    put(&b, "\x89PNG\r\n\x1a\n", 8);
    png_chunk(&b, "IHDR", ihdr, 13);
    png_chunk(&b, "IDAT", (const uint8_t *)"\x78\x9c\x03\x00\x00\x00\x00\x01", 8);
    png_chunk(&b, "IEND", NULL, 0);
    CHECK(!gfx_image_decode(b.p, b.n));
    CHECK(strlen(gfx_image_error()) > 0);
    ihdr[0] = 0x7f, ihdr[4] = 0x7f;                     /* and two thousand million squared */
    b.n = 0;
    put(&b, "\x89PNG\r\n\x1a\n", 8);
    png_chunk(&b, "IHDR", ihdr, 13);
    png_chunk(&b, "IEND", NULL, 0);
    CHECK(!gfx_image_decode(b.p, b.n));
    /* BMP, GIF, QOI and JPEG headers of the same kind */
    b.n = 0;
    bmp_header(&b, 16000, 4000, 24, 0, 0, 54);
    CHECK(!gfx_image_decode(b.p, b.n));
    b.n = 0;
    bmp_header(&b, 16000, 4000, 8, 1, 0, 54);
    CHECK(!gfx_image_decode(b.p, b.n));
    b.n = 0;
    bmp_header(&b, 0x7fffffff, 0x7fffffff, 32, 0, 0, 54);
    CHECK(!gfx_image_decode(b.p, b.n));
    b.n = 0;
    static const char gif[] = "GIF89a\xff\xff\xff\xff\x00\x00\x00,\0\0\0\0\xff\xff\xff\xff\x00\x02\x02\x4c\x01\x00;";
    put(&b, gif, sizeof(gif) - 1);
    CHECK(!gfx_image_decode(b.p, b.n));
    b.n = 0;
    static const char qoi[] = "qoif\0\0\x40\0\0\0\x40\0\x04\0\xfd\0\0\0\0\0\0\0\1";
    put(&b, qoi, sizeof(qoi) - 1);
    CHECK(!gfx_image_decode(b.p, b.n));
    uint8_t *jpg = malloc(sizeof(fx_jpeg_444));
    memcpy(jpg, fx_jpeg_444, sizeof(fx_jpeg_444));
    for (size_t i = 0; i + 9 < sizeof(fx_jpeg_444); i++)
        if (jpg[i] == 0xff && jpg[i + 1] == 0xc0) {
            jpg[i + 5] = jpg[i + 7] = 0x3f, jpg[i + 6] = jpg[i + 8] = 0xff;     /* 16383 x 16383 */
            break;
        }
    CHECK(!gfx_image_decode(jpg, sizeof(fx_jpeg_444)));
    free(jpg);
    CHECK(!gfx_image_decode(NULL, 0));
    CHECK(!gfx_image_decode("", 0));
    CHECK(!gfx_image_decode("hello, world", 12));
    CHECK(!strcmp(gfx_image_error(), "unknown image format"));
    CHECK(!gfx_image_load("/nonexistent/picture.png"));
    CHECK(!gfx_image_info("BM", 2, NULL, NULL, NULL));
    CHECK(!gfx_image_info(NULL, 0, NULL, NULL, NULL));
    free(b.p);
}

TEST(image_load_from_file)
{
    /* through a real file: write, load, compare */
    gfx_surface *s = gfx_surface_create(20, 10);
    char path[256];
    const char *dir = getenv("TMPDIR");
    snprintf(path, sizeof(path), "%s/gfx-test-%u.png", dir ? dir : "/tmp", test_random());
    for (int i = 0; i < 200; i++) s->pixels[i] = premul((unsigned)i, 100, 200, (unsigned)(55 + i));
    void *png = NULL;
    size_t size = 0;
    CHECK(gfx_image_encode_png(s, &png, &size));
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(png, 1, size, f);
        fclose(f);
        gfx_surface *d = gfx_image_load(path);
        CHECK(d != NULL);
        if (d) CHECK_EQ(memcmp(d->pixels, s->pixels, 800), 0);
        gfx_surface_destroy(d);
        remove(path);
    }
    free(png);
    gfx_surface_destroy(s);
}
