/* GIF: all frames composed to the logical screen, with local palettes,
 * interlacing, transparency and the disposal methods. */
#include "internal.h"

#define MAX_FRAMES 4096
#define MAX_TOTAL_PIXELS (64u << 20)    /* over all frames: 256 MiB of surfaces */

struct gif {
    const uint8_t *p;
    size_t size, pos;
    int w, h;
    uint32_t *canvas;           /* premultiplied */
};

struct lzw {
    struct gif *g;
    /* sub-block reader */
    int block_left;
    bool ended;
    uint32_t bits;
    int nbits;
    /* where decoded pixels go */
    int fx, fy, fw, fh, x, y, pass;
    bool interlaced;
    const uint32_t *palette;
    int transparent;
};

static int next_byte(struct lzw *z)
{
    struct gif *g = z->g;
    if (z->ended) return -1;
    if (!z->block_left) {
        if (g->pos >= g->size || !(z->block_left = g->p[g->pos++])) {
            z->ended = true;
            return -1;
        }
    }
    if (g->pos >= g->size) {
        z->ended = true;
        return -1;
    }
    z->block_left--;
    return g->p[g->pos++];
}

static void put_pixel(struct lzw *z, unsigned index)
{
    static const uint8_t start[4] = {0, 4, 2, 1}, step[4] = {8, 8, 4, 2};
    if (z->y >= z->fh) return;
    int cx = z->fx + z->x, cy = z->fy + z->y;
    if ((int)index != z->transparent && cx < z->g->w && cy < z->g->h)
        z->g->canvas[(size_t)cy * (size_t)z->g->w + cx] = z->palette[index & 255];
    if (++z->x < z->fw) return;
    z->x = 0;
    if (!z->interlaced) {
        z->y++;
        return;
    }
    z->y += step[z->pass];
    while (z->y >= z->fh && z->pass < 3) z->y = start[++z->pass];
}

/* The code table: 16 KiB, kept off the stack. */
struct lzw_table { uint16_t prefix[4096]; uint8_t suffix[4096], stack[4100]; };

/* Decodes the image data that follows the minimum code size byte. */
static void lzw_decode(struct lzw *z, int min_bits, struct lzw_table *t)
{
    uint16_t *prefix = t->prefix;
    uint8_t *suffix = t->suffix, *stack = t->stack;
    int clear = 1 << min_bits, end = clear + 1, next = clear + 2, width = min_bits + 1;
    int prev = -1, first = 0;
    for (int i = 0; i < clear; i++) prefix[i] = 0xffff, suffix[i] = (uint8_t)i;
    for (;;) {
        while (z->nbits < width) {
            int b = next_byte(z);
            if (b < 0) return;
            z->bits |= (uint32_t)b << z->nbits;
            z->nbits += 8;
        }
        int code = (int)(z->bits & ((1u << width) - 1));
        z->bits >>= width;
        z->nbits -= width;
        if (code == clear) {
            next = clear + 2;
            width = min_bits + 1;
            prev = -1;
            continue;
        }
        if (code == end || z->y >= z->fh) return;
        int n = 0, cur = code;
        if (prev < 0) {
            if (code >= clear) return;          /* must start with a literal */
        } else if (code >= next) {
            if (code > next) return;            /* a code that was never defined */
            stack[n++] = (uint8_t)first;        /* the KwKwK case */
            cur = prev;
        }
        while (cur >= clear && n < 4098) {
            stack[n++] = suffix[cur];
            cur = prefix[cur];
        }
        first = cur;
        put_pixel(z, (unsigned)cur);
        while (n) put_pixel(z, stack[--n]);
        if (prev >= 0 && next < 4096) {
            prefix[next] = (uint16_t)prev;
            suffix[next] = (uint8_t)first;
            next++;
            if (next == 1 << width && width < 12) width++;
        }
        prev = code;
    }
}

static void skip_blocks(struct gif *g)
{
    while (g->pos < g->size) {
        unsigned n = g->p[g->pos++];
        if (!n) return;
        g->pos += n;
    }
}

static void read_palette(struct gif *g, uint32_t *pal, int n)
{
    for (int i = 0; i < 256; i++) pal[i] = 0xff000000u;
    for (int i = 0; i < n && g->pos + 3 <= g->size; i++, g->pos += 3)
        pal[i] = 0xff000000u | (uint32_t)g->p[g->pos] << 16 | (uint32_t)g->p[g->pos + 1] << 8
                 | g->p[g->pos + 2];
}

static void free_frames(gfx_frame *frames, int n)
{
    for (int i = 0; i < n; i++) gfx_surface_destroy(frames[i].surface);
    free(frames);
}

int gfx_gif_decode(const uint8_t *data, size_t size, gfx_frame **out, int max_frames)
{
    struct gif g = {data, size, 13, 0, 0, NULL};
    uint32_t global[256], local[256], *backup = NULL;
    gfx_frame *frames = NULL;
    int count = 0, cap = 0, delay = 100, transparent = -1, disposal = 0;
    *out = NULL;
    if (size < 13 || (memcmp(data, "GIF87a", 6) && memcmp(data, "GIF89a", 6))) {
        gfx_fail("not a GIF");
        return -1;
    }
    g.w = data[6] | data[7] << 8;
    g.h = data[8] | data[9] << 8;
    /* LZW codes expand to at most a few thousand pixels each */
    if (!gfx_image_size_ok(g.w, g.h, size, 1400)) return -1;
    read_palette(&g, global, data[10] & 0x80 ? 2 << (data[10] & 7) : 0);
    size_t pixels = (size_t)g.w * (size_t)g.h;
    struct lzw_table *table = malloc(sizeof(*table));
    if (!table || !(g.canvas = malloc(pixels * 4))) {
        free(table);
        gfx_fail("out of memory");
        return -1;
    }
    memset(g.canvas, 0, pixels * 4);

    while (g.pos < size && count < max_frames) {
        unsigned kind = data[g.pos++];
        if (kind == 0x3b) break;
        if (kind == 0x21) {
            if (g.pos + 6 <= size && data[g.pos] == 0xf9 && data[g.pos + 1] >= 4) {
                unsigned packed = data[g.pos + 2];
                disposal = (packed >> 2) & 7;
                delay = (data[g.pos + 3] | data[g.pos + 4] << 8) * 10;
                if (delay < 20) delay = 100;    /* what browsers do with "as fast as possible" */
                transparent = packed & 1 ? data[g.pos + 5] : -1;
            }
            g.pos++;
            skip_blocks(&g);
            continue;
        }
        if (kind != 0x2c) continue;             /* garbage between blocks: resynchronise */
        if (g.pos + 9 > size) break;
        const uint8_t *d = data + g.pos;
        struct lzw z;
        memset(&z, 0, sizeof(z));
        z.g = &g;
        z.fx = d[0] | d[1] << 8, z.fy = d[2] | d[3] << 8;
        z.fw = d[4] | d[5] << 8, z.fh = d[6] | d[7] << 8;
        z.interlaced = (d[8] & 0x40) != 0;
        z.palette = global;
        z.transparent = transparent;
        g.pos += 9;
        if (d[8] & 0x80) {
            read_palette(&g, local, 2 << (d[8] & 7));
            z.palette = local;
        }
        if (g.pos >= size) break;
        int min_bits = data[g.pos++];
        if (disposal == 3) {
            if (!backup) backup = malloc(pixels * 4);
            if (backup) memcpy(backup, g.canvas, pixels * 4);
        }
        if (min_bits >= 1 && min_bits <= 8 && z.fw > 0 && z.fh > 0) lzw_decode(&z, min_bits, table);
        if (!z.ended) {                         /* the decoder stopped early: skip the rest */
            g.pos += (size_t)z.block_left;
            skip_blocks(&g);
        }

        if ((size_t)(count + 1) * pixels > MAX_TOTAL_PIXELS && count > 0) break;
        if (count == cap) {
            int bigger = cap ? cap * 2 : 4;
            gfx_frame *f = realloc(frames, (size_t)bigger * sizeof(*f));
            if (!f) break;
            frames = f;
            cap = bigger;
        }
        gfx_surface *s = gfx_surface_create(g.w, g.h);
        if (!s) break;
        memcpy(s->pixels, g.canvas, pixels * 4);
        frames[count].surface = s;
        frames[count].delay_ms = delay;
        count++;

        int x0 = GFX_MIN(z.fx, g.w), y0 = GFX_MIN(z.fy, g.h);
        int x1 = GFX_MIN(z.fx + z.fw, g.w), y1 = GFX_MIN(z.fy + z.fh, g.h);
        if (disposal == 2)
            for (int y = y0; y < y1; y++) memset(g.canvas + (size_t)y * (size_t)g.w + x0, 0, (size_t)(x1 - x0) * 4);
        else if (disposal == 3 && backup) memcpy(g.canvas, backup, pixels * 4);
        delay = 100, transparent = -1, disposal = 0;
        if (count >= MAX_FRAMES) break;
    }
    free(g.canvas);
    free(backup);
    free(table);
    if (!count) {
        free_frames(frames, 0);
        gfx_fail("GIF without image");
        return -1;
    }
    *out = frames;
    return count;
}

int gfx_gif_frames(const void *data, size_t size, gfx_frame **frames)
{
    if (!data || !frames) return -1;
    return gfx_gif_decode(data, size, frames, MAX_FRAMES);
}
