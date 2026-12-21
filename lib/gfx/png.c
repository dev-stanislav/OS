/* PNG: every colour type and bit depth, Adam7 interlacing, tRNS; and a writer
 * with adaptive filters.  gAMA and the other ancillary chunks are ignored. */
#include "internal.h"

static inline uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

struct png {
    int w, h, depth, type, interlace, channels, bpp;    /* bpp in bits */
    uint32_t palette[256];      /* straight 0xAARRGGBB */
    int npalette;
    bool has_key;
    uint16_t key[3];
};

static inline int paeth(int a, int b, int c)
{
    int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

/* Undoes the filter of one row in place; prev is the row above or NULL. */
static bool unfilter(uint8_t *row, const uint8_t *prev, size_t n, size_t bpp, int filter)
{
    switch (filter) {
    case 0:
        return true;
    case 1:
        for (size_t i = bpp; i < n; i++) row[i] = (uint8_t)(row[i] + row[i - bpp]);
        return true;
    case 2:
        if (prev) for (size_t i = 0; i < n; i++) row[i] = (uint8_t)(row[i] + prev[i]);
        return true;
    case 3:
        for (size_t i = 0; i < n; i++) {
            int a = i >= bpp ? row[i - bpp] : 0, b = prev ? prev[i] : 0;
            row[i] = (uint8_t)(row[i] + ((a + b) >> 1));
        }
        return true;
    case 4:
        for (size_t i = 0; i < n; i++) {
            int a = i >= bpp ? row[i - bpp] : 0, b = prev ? prev[i] : 0;
            int c = i >= bpp && prev ? prev[i - bpp] : 0;
            row[i] = (uint8_t)(row[i] + paeth(a, b, c));
        }
        return true;
    }
    return false;
}

static inline uint32_t premul(unsigned r, unsigned g, unsigned b, unsigned a)
{
    if (a == 255) return 0xff000000u | r << 16 | g << 8 | b;
    return a << 24 | gfx_div255(r * a) << 16 | gfx_div255(g * a) << 8 | gfx_div255(b * a);
}

/* Sample i of a row with `depth` bits per sample, as stored (not scaled). */
static inline unsigned sample(const uint8_t *row, size_t i, int depth)
{
    if (depth == 8) return row[i];
    if (depth == 16) return (unsigned)row[i * 2] << 8 | row[i * 2 + 1];
    size_t bit = i * (size_t)depth;
    return (row[bit >> 3] >> (8 - depth - (int)(bit & 7))) & ((1u << depth) - 1);
}

/* Converts one unfiltered row of `n` pixels to dst[x0 + i * step]. */
static void convert(const struct png *p, const uint8_t *row, int n, uint32_t *dst, int x0, int step)
{
    int depth = p->depth, shift = depth == 16 ? 8 : 0;
    unsigned scale = depth < 8 ? 255u / ((1u << depth) - 1) : 1;
    /* the two formats nearly every file uses */
    if (depth == 8 && p->type == 6) {
        for (int i = 0; i < n; i++, row += 4) dst[x0 + i * step] = premul(row[0], row[1], row[2], row[3]);
        return;
    }
    if (depth == 8 && p->type == 2 && !p->has_key) {
        for (int i = 0; i < n; i++, row += 3)
            dst[x0 + i * step] = 0xff000000u | (uint32_t)row[0] << 16 | (uint32_t)row[1] << 8 | row[2];
        return;
    }
    for (int i = 0; i < n; i++) {
        size_t s = (size_t)i * (size_t)p->channels;
        unsigned r, g, b, a = 255;
        switch (p->type) {
        case 0: {
            unsigned v = sample(row, s, depth);
            if (p->has_key && v == p->key[0]) a = 0;
            r = g = b = (v >> shift) * scale;
            break;
        }
        case 2: {
            unsigned vr = sample(row, s, depth), vg = sample(row, s + 1, depth);
            unsigned vb = sample(row, s + 2, depth);
            if (p->has_key && vr == p->key[0] && vg == p->key[1] && vb == p->key[2]) a = 0;
            r = vr >> shift, g = vg >> shift, b = vb >> shift;
            break;
        }
        case 3: {
            uint32_t c = p->palette[sample(row, s, depth) & 255];
            r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255, a = c >> 24;
            break;
        }
        case 4:
            r = g = b = sample(row, s, depth) >> shift;
            a = sample(row, s + 1, depth) >> shift;
            break;
        default:
            r = sample(row, s, depth) >> shift, g = sample(row, s + 1, depth) >> shift;
            b = sample(row, s + 2, depth) >> shift, a = sample(row, s + 3, depth) >> shift;
            break;
        }
        dst[x0 + i * step] = premul(r, g, b, a);
    }
}

gfx_surface *gfx_png_decode(const uint8_t *data, size_t size)
{
    static const uint8_t px0[7] = {0, 4, 0, 2, 0, 1, 0}, py0[7] = {0, 0, 4, 0, 2, 0, 1};
    static const uint8_t pdx[7] = {8, 8, 4, 4, 2, 2, 1}, pdy[7] = {8, 8, 8, 4, 4, 2, 2};
    struct png p;
    uint8_t *idat = NULL, *raw = NULL;
    size_t idat_len = 0, pos = 8;
    bool seen_ihdr = false, has_trns = false;
    gfx_surface *s = NULL;
    memset(&p, 0, sizeof(p));
    for (int i = 0; i < 256; i++) p.palette[i] = 0xff000000u;

    /* first pass over the chunks: header, palette, transparency, data size */
    for (size_t at = pos; at + 12 <= size;) {
        uint32_t len = be32(data + at);
        const uint8_t *type = data + at + 4, *body = data + at + 8;
        if (len > size - at - 12) break;                /* truncated: use what is there */
        if (!memcmp(type, "IHDR", 4) && len >= 13 && !seen_ihdr) {
            uint32_t w = be32(body), h = be32(body + 4);
            if (w > 0x7fffffff || h > 0x7fffffff) return gfx_fail("bad PNG header");
            p.w = (int)w, p.h = (int)h;
            p.depth = body[8], p.type = body[9], p.interlace = body[12];
            if (body[10] || body[11] || p.interlace > 1) return gfx_fail("unsupported PNG variant");
            seen_ihdr = true;
        } else if (!seen_ihdr) return gfx_fail("PNG without header");
        else if (!memcmp(type, "PLTE", 4)) {
            p.npalette = (int)GFX_MIN(len / 3, 256u);
            for (int i = 0; i < p.npalette; i++)
                p.palette[i] = (p.palette[i] & 0xff000000u) | (uint32_t)body[i * 3] << 16
                               | (uint32_t)body[i * 3 + 1] << 8 | body[i * 3 + 2];
        } else if (!memcmp(type, "tRNS", 4)) {
            has_trns = true;
            if (p.type == 3)
                for (uint32_t i = 0; i < len && i < 256; i++)
                    p.palette[i] = (p.palette[i] & 0x00ffffffu) | (uint32_t)body[i] << 24;
            else if (p.type == 0 && len >= 2) p.has_key = true, p.key[0] = (uint16_t)(body[0] << 8 | body[1]);
            else if (p.type == 2 && len >= 6) {
                p.has_key = true;
                for (int i = 0; i < 3; i++) p.key[i] = (uint16_t)(body[i * 2] << 8 | body[i * 2 + 1]);
            }
        } else if (!memcmp(type, "IDAT", 4)) idat_len += len;
        else if (!memcmp(type, "IEND", 4)) break;
        at += 12 + (size_t)len;
    }
    if (!seen_ihdr) return gfx_fail("PNG without header");
    static const uint8_t channels[7] = {1, 0, 3, 1, 2, 0, 4};
    bool depth_ok = p.depth == 8 || (p.depth == 16 && p.type != 3)
        || ((p.depth == 1 || p.depth == 2 || p.depth == 4) && (p.type == 0 || p.type == 3));
    if (p.type > 6 || !channels[p.type] || !depth_ok) return gfx_fail("bad PNG colour type");
    p.channels = channels[p.type];
    p.bpp = p.channels * p.depth;
    /* deflate expands at most 1032 times */
    if (!gfx_image_size_ok(p.w, p.h, idat_len, 1032u * 8 / (unsigned)p.bpp)) return NULL;
    if (!idat_len) return gfx_fail("PNG without image data");

    /* size of the unfiltered data: every row has a filter byte */
    size_t expected = 0;
    int passes = p.interlace ? 7 : 1;
    for (int k = 0; k < passes; k++) {
        int pw = p.interlace ? (p.w - px0[k] + pdx[k] - 1) / pdx[k] : p.w;
        int ph = p.interlace ? (p.h - py0[k] + pdy[k] - 1) / pdy[k] : p.h;
        if (pw > 0 && ph > 0) expected += (size_t)ph * (1 + ((size_t)pw * (size_t)p.bpp + 7) / 8);
    }
    if (!(idat = malloc(idat_len))) return gfx_fail("out of memory");
    size_t got = 0;
    for (size_t at = pos; at + 12 <= size;) {
        uint32_t len = be32(data + at);
        if (len > size - at - 12) break;
        if (!memcmp(data + at + 4, "IDAT", 4)) memcpy(idat + got, data + at + 8, len), got += len;
        else if (!memcmp(data + at + 4, "IEND", 4)) break;
        at += 12 + (size_t)len;
    }
    size_t raw_len = 0;
    uint8_t *inflated = gfx_zlib_inflate(idat, got, expected, &raw_len);
    free(idat);
    if (!inflated) return gfx_fail("damaged PNG data");
    /* a short stream leaves the rest of the picture empty */
    if (!(raw = malloc(expected ? expected : 1))) {
        free(inflated);
        return gfx_fail("out of memory");
    }
    memset(raw, 0, expected);
    memcpy(raw, inflated, GFX_MIN(raw_len, expected));
    free(inflated);
    if (!(s = gfx_surface_create(p.w, p.h))) {
        free(raw);
        return gfx_fail("out of memory");
    }

    size_t bytes_pp = (size_t)GFX_MAX(1, p.bpp / 8), at = 0;
    for (int k = 0; k < passes; k++) {
        int x0 = p.interlace ? px0[k] : 0, y0 = p.interlace ? py0[k] : 0;
        int dx = p.interlace ? pdx[k] : 1, dy = p.interlace ? pdy[k] : 1;
        int pw = (p.w - x0 + dx - 1) / dx, ph = (p.h - y0 + dy - 1) / dy;
        if (pw <= 0 || ph <= 0) continue;
        size_t row_bytes = ((size_t)pw * (size_t)p.bpp + 7) / 8;
        const uint8_t *prev = NULL;
        for (int y = 0; y < ph; y++) {
            uint8_t *row = raw + at + 1;
            if (!unfilter(row, prev, row_bytes, bytes_pp, raw[at])) {
                free(raw);
                gfx_surface_destroy(s);
                return gfx_fail("damaged PNG data");
            }
            convert(&p, row, pw, s->pixels + (size_t)(y0 + y * dy) * (size_t)s->stride, x0, dx);
            prev = row;
            at += 1 + row_bytes;
        }
    }
    free(raw);
    s->opaque = !(p.type == 4 || p.type == 6 || has_trns);
    return s;
}

/* --- writer ---------------------------------------------------------------------- */
struct sink { uint8_t *p; size_t len, cap; bool failed; };

static void sink_put(struct sink *s, const void *data, size_t n)
{
    if (s->len + n > s->cap) {
        size_t cap = GFX_MAX(s->cap * 2, s->len + n + 1024);
        uint8_t *bigger = s->failed ? NULL : realloc(s->p, cap);
        if (!bigger) {
            s->failed = true;
            return;
        }
        s->p = bigger;
        s->cap = cap;
    }
    memcpy(s->p + s->len, data, n);
    s->len += n;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
}

static void chunk(struct sink *s, const char *type, const uint8_t *body, size_t len)
{
    uint8_t head[8], tail[4];
    put_be32(head, (uint32_t)len);
    memcpy(head + 4, type, 4);
    uint32_t crc = gfx_crc32(gfx_crc32(0, type, 4), body, len);
    put_be32(tail, crc);
    sink_put(s, head, 8);
    sink_put(s, body, len);
    sink_put(s, tail, 4);
}

static inline uint32_t magnitude(uint8_t v) { return v < 128 ? v : 256u - v; }

/* Writes the residuals of one filter type and returns the sum of their
 * magnitudes, the usual guess at how well the row will compress.  One plain
 * loop per type, so the compiler can vectorise them. */
static uint32_t filter_row(int type, uint8_t *o, const uint8_t *cur, const uint8_t *prev, size_t n, size_t bpp)
{
    uint32_t sum = 0;
    size_t head = n < bpp ? n : bpp;
    switch (type) {
    case 0:
        for (size_t i = 0; i < n; i++) sum += magnitude(o[i] = cur[i]);
        break;
    case 1:
        for (size_t i = 0; i < head; i++) sum += magnitude(o[i] = cur[i]);
        for (size_t i = bpp; i < n; i++) sum += magnitude(o[i] = (uint8_t)(cur[i] - cur[i - bpp]));
        break;
    case 2:
        for (size_t i = 0; i < n; i++) sum += magnitude(o[i] = (uint8_t)(cur[i] - prev[i]));
        break;
    case 3:
        for (size_t i = 0; i < head; i++) sum += magnitude(o[i] = (uint8_t)(cur[i] - (prev[i] >> 1)));
        for (size_t i = bpp; i < n; i++)
            sum += magnitude(o[i] = (uint8_t)(cur[i] - ((cur[i - bpp] + prev[i]) >> 1)));
        break;
    default:
        for (size_t i = 0; i < head; i++) sum += magnitude(o[i] = (uint8_t)(cur[i] - prev[i]));
        for (size_t i = bpp; i < n; i++)
            sum += magnitude(o[i] = (uint8_t)(cur[i] - paeth(cur[i - bpp], prev[i], prev[i - bpp])));
        break;
    }
    return sum;
}

bool gfx_image_encode_png(const gfx_surface *s, void **out, size_t *size)
{
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0 || !out || !size) return false;
    bool alpha = false;
    if (!s->opaque)
        for (int y = 0; y < s->height && !alpha; y++)
            for (int x = 0; x < s->width; x++)
                if (s->pixels[(size_t)y * (size_t)s->stride + x] >> 24 != 255) {
                    alpha = true;
                    break;
                }
    size_t bpp = alpha ? 4 : 3, row = (size_t)s->width * bpp;
    if ((row + 1) > 0xfffffff0u / (size_t)s->height) return false;
    uint8_t *raw = malloc((row + 1) * (size_t)s->height), *lines = malloc(row * 7);
    struct sink sink = {NULL, 0, 0, false};
    uint8_t *z = NULL;
    bool ok = false;
    if (!raw || !lines) goto done;
    uint8_t *cur = lines, *prev = lines + row, *cand = lines + row * 2;
    memset(prev, 0, row);
    for (int y = 0; y < s->height; y++) {
        const uint32_t *src = s->pixels + (size_t)y * (size_t)s->stride;
        for (int x = 0; x < s->width; x++) {
            uint32_t c = alpha ? gfx_unpremultiply(src[x]) : src[x];
            uint8_t *d = cur + (size_t)x * bpp;
            d[0] = (uint8_t)(c >> 16), d[1] = (uint8_t)(c >> 8), d[2] = (uint8_t)c;
            if (alpha) d[3] = (uint8_t)(c >> 24);
        }
        /* try all five filters, keep the one with the smallest residuals */
        int best = 0;
        uint32_t best_sum = 0xffffffffu;
        for (int f = 0; f < 5; f++) {
            uint32_t sum = filter_row(f, cand + (size_t)f * row, cur, prev, row, bpp);
            if (sum < best_sum) best_sum = sum, best = f;
        }
        uint8_t *dst = raw + (size_t)y * (row + 1);
        dst[0] = (uint8_t)best;
        memcpy(dst + 1, cand + (size_t)best * row, row);
        uint8_t *t = cur; cur = prev; prev = t;
    }
    size_t raw_len = (row + 1) * (size_t)s->height, zlen = 0;
    if (!(z = gfx_deflate(raw, raw_len, &zlen))) goto done;
    uint8_t ihdr[13], zhead[2] = {0x78, 0x9c}, adler[4];
    put_be32(ihdr, (uint32_t)s->width);
    put_be32(ihdr + 4, (uint32_t)s->height);
    ihdr[8] = 8, ihdr[9] = alpha ? 6 : 2, ihdr[10] = ihdr[11] = ihdr[12] = 0;
    sink_put(&sink, "\x89PNG\r\n\x1a\n", 8);
    chunk(&sink, "IHDR", ihdr, 13);
    /* one IDAT: zlib header, deflate stream, Adler-32 */
    uint8_t head[8], tail[4];
    put_be32(head, (uint32_t)(zlen + 6));
    memcpy(head + 4, "IDAT", 4);
    put_be32(adler, gfx_adler32(1, raw, raw_len));
    uint32_t crc = gfx_crc32(0, "IDAT", 4);
    crc = gfx_crc32(crc, zhead, 2);
    crc = gfx_crc32(crc, z, zlen);
    crc = gfx_crc32(crc, adler, 4);
    put_be32(tail, crc);
    sink_put(&sink, head, 8);
    sink_put(&sink, zhead, 2);
    sink_put(&sink, z, zlen);
    sink_put(&sink, adler, 4);
    sink_put(&sink, tail, 4);
    chunk(&sink, "IEND", (const uint8_t *)"", 0);
    ok = !sink.failed && zlen < 0xfffffff0u;
done:
    free(raw);
    free(lines);
    free(z);
    if (!ok) {
        free(sink.p);
        return false;
    }
    *out = sink.p;
    *size = sink.len;
    return true;
}
