/* BMP and QOI decoders. */
#include "internal.h"

static inline uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static inline uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

struct channel { uint32_t mask; int shift, bits; };

static struct channel channel_of(uint32_t mask)
{
    struct channel c = {mask, 0, 0};
    if (!mask) return c;
    while (!(mask >> c.shift & 1)) c.shift++;
    while (c.shift + c.bits < 32 && (mask >> (c.shift + c.bits) & 1)) c.bits++;
    return c;
}

static inline unsigned extract(uint32_t px, struct channel c)
{
    if (!c.bits) return 0;
    uint32_t v = (px >> c.shift) & (c.bits >= 32 ? 0xffffffffu : (1u << c.bits) - 1);
    if (c.bits >= 8) return v >> (c.bits - 8);
    return v * 255 / ((1u << c.bits) - 1);
}

/* RLE8 / RLE4 into one palette index per pixel, bottom-up like the file. */
static void unpack_rle(const uint8_t *p, size_t n, uint8_t *idx, int w, int h, bool rle4)
{
    int x = 0, y = 0;
    size_t i = 0;
    while (i + 2 <= n && y < h) {
        unsigned count = p[i], value = p[i + 1];
        i += 2;
        if (count) {
            for (unsigned k = 0; k < count; k++, x++) {
                unsigned v = rle4 ? (k & 1 ? value & 15 : value >> 4) : value;
                if (x < w) idx[(size_t)y * (size_t)w + x] = (uint8_t)v;
            }
        } else if (value == 0) x = 0, y++;
        else if (value == 1) break;
        else if (value == 2) {
            if (i + 2 > n) break;
            x += p[i], y += p[i + 1];
            i += 2;
        } else {
            size_t bytes = rle4 ? (value + 1) / 2 : value;
            if (i + bytes > n) break;
            for (unsigned k = 0; k < value; k++, x++) {
                unsigned v = rle4 ? (k & 1 ? p[i + k / 2] & 15 : p[i + k / 2] >> 4) : p[i + k];
                if (x < w && y < h) idx[(size_t)y * (size_t)w + x] = (uint8_t)v;
            }
            i += (bytes + 1) & ~(size_t)1;      /* padded to 16 bits */
        }
    }
}

gfx_surface *gfx_bmp_decode(const uint8_t *data, size_t size)
{
    uint32_t palette[256];
    if (size < 26) return gfx_fail("truncated BMP");
    size_t offset = le32(data + 10), header = le32(data + 14);
    int w, h, bpp, compression = 0;
    bool flip = true;
    uint32_t colors = 0;
    if (header == 12) {
        w = (int)le16(data + 18), h = (int)le16(data + 20), bpp = (int)le16(data + 24);
    } else if (header >= 40 && header <= 1024 && size >= 54) {
        int32_t sw = (int32_t)le32(data + 18), sh = (int32_t)le32(data + 22);
        if (sh == INT32_MIN) return gfx_fail("bad BMP header");
        if (sh < 0) flip = false, sh = -sh;
        w = sw, h = sh;
        bpp = (int)le16(data + 28);
        compression = (int)le32(data + 30);
        colors = le32(data + 46);
    } else return gfx_fail("unsupported BMP header");
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)
        return gfx_fail("unsupported BMP depth");
    bool rle = compression == 1 || compression == 2;
    if ((compression == 1 && bpp != 8) || (compression == 2 && bpp != 4)
        || ((compression == 3 || compression == 6) && bpp != 16 && bpp != 32)
        || (compression > 3 && compression != 6))
        return gfx_fail("unsupported BMP compression");
    if (!gfx_image_size_ok(w, h, size, rle ? 128 : bpp < 8 ? 8u / (unsigned)bpp : 1)) return NULL;

    /* channel masks */
    struct channel ch[4] = {channel_of(0x00ff0000), channel_of(0x0000ff00), channel_of(0x000000ff),
                            channel_of(0)};
    if (bpp == 16) ch[0] = channel_of(0x7c00), ch[1] = channel_of(0x03e0), ch[2] = channel_of(0x001f);
    size_t after = 14 + header;
    if (compression == 3 || compression == 6) {
        int n = header >= 56 || compression == 6 ? 4 : 3;
        if (size < 54 + (size_t)n * 4) return gfx_fail("truncated BMP");
        for (int i = 0; i < n; i++) ch[i] = channel_of(le32(data + 54 + i * 4));
        if (header == 40) after += (size_t)n * 4;
    } else if (header >= 56 && bpp == 32 && size >= 70 && le32(data + 66)) {
        ch[3] = channel_of(le32(data + 66));    /* V4/V5 header with an alpha mask */
    }

    /* palette */
    if (bpp <= 8) {
        size_t entry = header == 12 ? 3 : 4;
        uint32_t n = colors && colors <= 256 ? colors : 1u << bpp;
        memset(palette, 0, sizeof(palette));
        for (uint32_t i = 0; i < n && after + (i + 1) * entry <= size; i++) {
            const uint8_t *e = data + after + i * entry;
            palette[i] = 0xff000000u | (uint32_t)e[2] << 16 | (uint32_t)e[1] << 8 | e[0];
        }
    }
    if (offset < 14 + 12 || offset > size) offset = GFX_MIN(after, size);
    const uint8_t *pix = data + offset;
    size_t avail = size - offset;

    gfx_surface *s = gfx_surface_create(w, h);
    if (!s) return gfx_fail("out of memory");
    s->opaque = ch[3].bits == 0;
    if (rle) {
        uint8_t *idx = malloc((size_t)w * (size_t)h);
        if (!idx) {
            gfx_surface_destroy(s);
            return gfx_fail("out of memory");
        }
        memset(idx, 0, (size_t)w * (size_t)h);
        unpack_rle(pix, avail, idx, w, h, compression == 2);
        for (int y = 0; y < h; y++) {
            uint32_t *dst = s->pixels + (size_t)(flip ? h - 1 - y : y) * (size_t)s->stride;
            for (int x = 0; x < w; x++) dst[x] = palette[idx[(size_t)y * (size_t)w + x]];
        }
        free(idx);
        return s;
    }
    size_t stride = (((size_t)w * (size_t)bpp + 31) / 32) * 4;
    for (int y = 0; y < h; y++) {
        uint32_t *dst = s->pixels + (size_t)(flip ? h - 1 - y : y) * (size_t)s->stride;
        if ((size_t)(y + 1) * stride > avail) {
            /* rows missing from a truncated file stay black */
            for (int x = 0; x < w; x++) dst[x] = 0xff000000u;
            continue;
        }
        const uint8_t *row = pix + (size_t)y * stride;
        for (int x = 0; x < w; x++) {
            if (bpp <= 8) {
                unsigned v = bpp == 8 ? row[x]
                    : (row[x * bpp / 8] >> (8 - bpp - (x * bpp & 7))) & ((1u << bpp) - 1);
                dst[x] = palette[v];
            } else if (bpp == 24) {
                dst[x] = 0xff000000u | (uint32_t)row[x * 3 + 2] << 16 | (uint32_t)row[x * 3 + 1] << 8
                         | row[x * 3];
            } else {
                uint32_t px = bpp == 16 ? le16(row + x * 2) : le32(row + x * 4);
                uint32_t c = extract(px, ch[0]) << 16 | extract(px, ch[1]) << 8 | extract(px, ch[2]);
                dst[x] = ch[3].bits ? gfx_premultiply(c | extract(px, ch[3]) << 24) : c | 0xff000000u;
            }
        }
    }
    return s;
}

/* --- QOI -------------------------------------------------------------------------- */
gfx_surface *gfx_qoi_decode(const uint8_t *data, size_t size)
{
    if (size < 14) return gfx_fail("truncated QOI");
    uint32_t w = (uint32_t)data[4] << 24 | (uint32_t)data[5] << 16 | (uint32_t)data[6] << 8 | data[7];
    uint32_t h = (uint32_t)data[8] << 24 | (uint32_t)data[9] << 16 | (uint32_t)data[10] << 8 | data[11];
    int channels = data[12];
    if (w > 16384 || h > 16384 || (channels != 3 && channels != 4)) return gfx_fail("bad QOI header");
    if (!gfx_image_size_ok((int)w, (int)h, size, 62)) return NULL;
    gfx_surface *s = gfx_surface_create((int)w, (int)h);
    if (!s) return gfx_fail("out of memory");
    uint8_t index[64][4], px[4] = {0, 0, 0, 255};
    size_t pos = 14, total = (size_t)w * h;
    int run = 0;
    memset(index, 0, sizeof(index));
    for (size_t i = 0; i < total; i++) {
        if (run > 0) run--;
        else if (pos < size) {
            unsigned b = data[pos++];
            if (b == 0xfe && pos + 3 <= size) {
                px[0] = data[pos], px[1] = data[pos + 1], px[2] = data[pos + 2];
                pos += 3;
            } else if (b == 0xff && pos + 4 <= size) {
                memcpy(px, data + pos, 4);
                pos += 4;
            } else if (b >> 6 == 0) memcpy(px, index[b], 4);
            else if (b >> 6 == 1) {
                px[0] = (uint8_t)(px[0] + ((b >> 4) & 3) - 2);
                px[1] = (uint8_t)(px[1] + ((b >> 2) & 3) - 2);
                px[2] = (uint8_t)(px[2] + (b & 3) - 2);
            } else if (b >> 6 == 2 && pos < size) {
                unsigned b2 = data[pos++];
                int dg = (int)(b & 63) - 32;
                px[0] = (uint8_t)(px[0] + dg - 8 + (int)(b2 >> 4));
                px[1] = (uint8_t)(px[1] + dg);
                px[2] = (uint8_t)(px[2] + dg - 8 + (int)(b2 & 15));
            } else if (b >> 6 == 3 && b < 0xfe) run = (int)(b & 63);
            memcpy(index[(px[0] * 3 + px[1] * 5 + px[2] * 7 + px[3] * 11) & 63], px, 4);
        }
        unsigned a = channels == 4 ? px[3] : 255;
        s->pixels[(i / w) * (size_t)s->stride + i % w] =
            gfx_premultiply(a << 24 | (uint32_t)px[0] << 16 | (uint32_t)px[1] << 8 | px[2]);
    }
    s->opaque = channels == 3;
    return s;
}
