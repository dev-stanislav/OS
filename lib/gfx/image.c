/* Image files: format detection, loading, shared helpers and the BMP writer. */
#include "internal.h"
#include <stdio.h>

const char *gfx_error_text = "";
const char *gfx_image_error(void) { return gfx_error_text; }

bool gfx_image_size_ok(int width, int height, size_t size, unsigned ratio)
{
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384
        || (int64_t)width * height > 64000000) {
        gfx_error_text = "image dimensions out of range";
        return false;
    }
    /* A file cannot describe more pixels than its bytes can encode. */
    if ((uint64_t)width * (uint64_t)height > (uint64_t)size * ratio + 4096) {
        gfx_error_text = "file too small for its dimensions";
        return false;
    }
    return true;
}

void *gfx_read_file(const char *path, size_t *size, size_t limit)
{
    FILE *f = path ? fopen(path, "rb") : NULL;
    uint8_t *data = NULL;
    size_t len = 0, cap = 0;
    if (!f) return gfx_fail("cannot open file");
    for (;;) {
        if (len == cap) {
            size_t bigger = cap ? cap * 2 : 65536;
            uint8_t *p = bigger > limit + 1 && cap >= limit + 1 ? NULL : realloc(data, bigger);
            if (!p) {
                free(data);
                fclose(f);
                return gfx_fail(cap ? "file too large" : "out of memory");
            }
            data = p;
            cap = bigger;
        }
        size_t n = fread(data + len, 1, cap - len, f);
        if (!n) break;
        len += n;
        if (len > limit) {
            free(data);
            fclose(f);
            return gfx_fail("file too large");
        }
    }
    fclose(f);
    *size = len;
    return data;
}

enum { FMT_NONE, FMT_PNG, FMT_JPEG, FMT_BMP, FMT_GIF, FMT_QOI };

static int detect(const uint8_t *p, size_t size)
{
    if (size >= 8 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8)) return FMT_PNG;
    if (size >= 3 && p[0] == 0xff && p[1] == 0xd8 && p[2] == 0xff) return FMT_JPEG;
    if (size >= 6 && (!memcmp(p, "GIF87a", 6) || !memcmp(p, "GIF89a", 6))) return FMT_GIF;
    if (size >= 4 && !memcmp(p, "qoif", 4)) return FMT_QOI;
    if (size >= 2 && p[0] == 'B' && p[1] == 'M') return FMT_BMP;
    return FMT_NONE;
}

gfx_surface *gfx_image_decode(const void *data, size_t size)
{
    gfx_frame *frames = NULL;
    gfx_surface *s = NULL;
    if (!data) return gfx_fail("no data");
    gfx_error_text = "";
    switch (detect(data, size)) {
    case FMT_PNG: return gfx_png_decode(data, size);
    case FMT_JPEG: return gfx_jpeg_decode(data, size);
    case FMT_BMP: return gfx_bmp_decode(data, size);
    case FMT_QOI: return gfx_qoi_decode(data, size);
    case FMT_GIF: {
        if (gfx_gif_decode(data, size, &frames, 1) < 1) return NULL;
        s = frames[0].surface;
        free(frames);
        return s;
    }
    }
    return gfx_fail("unknown image format");
}

gfx_surface *gfx_image_load(const char *path)
{
    size_t size;
    void *data = gfx_read_file(path, &size, (size_t)256 << 20);
    if (!data) return NULL;
    gfx_surface *s = gfx_image_decode(data, size);
    free(data);
    return s;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | p[2] << 16 | p[1] << 8 | p[0]; }

bool gfx_image_info(const void *data, size_t size, int *width, int *height, const char **format)
{
    static const char *const names[] = {"", "png", "jpeg", "bmp", "gif", "qoi"};
    const uint8_t *p = data;
    int w = 0, h = 0, fmt = p ? detect(p, size) : FMT_NONE;
    switch (fmt) {
    case FMT_PNG:
        if (size < 24 || memcmp(p + 12, "IHDR", 4)) return false;
        if (be32(p + 16) > 0x7fffffff || be32(p + 20) > 0x7fffffff) return false;
        w = (int)be32(p + 16), h = (int)be32(p + 20);
        break;
    case FMT_JPEG:
        if (!gfx_jpeg_info(p, size, &w, &h)) return false;
        break;
    case FMT_BMP: {
        if (size < 26) return false;
        uint32_t header = le32(p + 14);
        if (header == 12) w = p[18] | p[19] << 8, h = p[20] | p[21] << 8;
        else {
            int32_t sw = (int32_t)le32(p + 18), sh = (int32_t)le32(p + 22);
            if (sh == INT32_MIN) return false;
            w = sw, h = sh < 0 ? -sh : sh;
        }
        break;
    }
    case FMT_GIF:
        if (size < 10) return false;
        w = p[6] | p[7] << 8, h = p[8] | p[9] << 8;
        break;
    case FMT_QOI:
        if (size < 14 || be32(p + 4) > 0x7fffffff || be32(p + 8) > 0x7fffffff) return false;
        w = (int)be32(p + 4), h = (int)be32(p + 8);
        break;
    default:
        return false;
    }
    if (w <= 0 || h <= 0) return false;
    if (width) *width = w;
    if (height) *height = h;
    if (format) *format = names[fmt];
    return true;
}

/* All pixels opaque?  Then encoders can drop the alpha channel. */
static bool surface_opaque(const gfx_surface *s)
{
    if (s->opaque) return true;
    for (int y = 0; y < s->height; y++) {
        const uint32_t *row = s->pixels + (size_t)y * (size_t)s->stride;
        for (int x = 0; x < s->width; x++)
            if (row[x] >> 24 != 255) return false;
    }
    return true;
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v), put16(p + 2, v >> 16); }

/* 24-bit BGR, or 32-bit BGRA with a V4 header when there is transparency. */
bool gfx_image_encode_bmp(const gfx_surface *s, void **out, size_t *size)
{
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0 || !out || !size) return false;
    bool alpha = !surface_opaque(s);
    size_t header = alpha ? 14 + 108 : 14 + 40;
    size_t row = alpha ? (size_t)s->width * 4 : ((size_t)s->width * 3 + 3) & ~(size_t)3;
    size_t total = header + row * (size_t)s->height;
    if (total > 0xfffffff0u) return false;
    uint8_t *p = malloc(total);
    if (!p) return false;
    memset(p, 0, header);
    p[0] = 'B', p[1] = 'M';
    put32(p + 2, (uint32_t)total);
    put32(p + 10, (uint32_t)header);
    put32(p + 14, (uint32_t)header - 14);
    put32(p + 18, (uint32_t)s->width);
    put32(p + 22, (uint32_t)s->height);         /* positive: bottom-up */
    put16(p + 26, 1);
    put16(p + 28, alpha ? 32 : 24);
    put32(p + 30, alpha ? 3 : 0);               /* BI_BITFIELDS for the alpha mask */
    put32(p + 34, (uint32_t)(row * (size_t)s->height));
    put32(p + 38, 2835), put32(p + 42, 2835);   /* 72 dpi */
    if (alpha) {
        put32(p + 54, 0x00ff0000), put32(p + 58, 0x0000ff00);
        put32(p + 62, 0x000000ff), put32(p + 66, 0xff000000);
        memcpy(p + 70, "BGRs", 4);              /* sRGB */
    }
    for (int y = 0; y < s->height; y++) {
        const uint32_t *src = s->pixels + (size_t)(s->height - 1 - y) * (size_t)s->stride;
        uint8_t *d = p + header + (size_t)y * row;
        if (!alpha) memset(d + row - 4, 0, 4);
        for (int x = 0; x < s->width; x++) {
            uint32_t c = alpha ? gfx_unpremultiply(src[x]) : src[x];
            *d++ = (uint8_t)c, *d++ = (uint8_t)(c >> 8), *d++ = (uint8_t)(c >> 16);
            if (alpha) *d++ = (uint8_t)(c >> 24);
        }
    }
    *out = p;
    *size = total;
    return true;
}
