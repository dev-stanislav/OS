/* Baseline JPEG encoder: JFIF, standard Huffman tables, 4:2:0 chroma below
 * quality 90 and 4:4:4 from there on.  Transparent pixels are put on white. */
#include "internal.h"

static const uint8_t zigzag[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

/* Tables K.1 to K.6 of the JPEG standard. */
static const uint8_t quant_luma[64] = {
    16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55,
    14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
    18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
static const uint8_t quant_chroma[64] = {
    17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
    24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};
static const uint8_t dc_luma_bits[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t dc_chroma_bits[16] = {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
static const uint8_t dc_values[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t ac_luma_bits[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d};
static const uint8_t ac_luma_values[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
    0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0,
    0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
    0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
    0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5,
    0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
    0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
    0xf9, 0xfa};
static const uint8_t ac_chroma_bits[16] = {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77};
static const uint8_t ac_chroma_values[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
    0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0,
    0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
    0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
    0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
    0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
    0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5,
    0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
    0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
    0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
    0xf9, 0xfa};

struct codes { uint16_t code[256]; uint8_t size[256]; };

struct enc {
    uint8_t *out;
    size_t len, cap;
    bool failed;
    uint32_t bits;
    int nbits;
    uint8_t q[2][64];           /* natural order */
    struct codes dc[2], ac[2];
};

static void put(struct enc *e, unsigned byte)
{
    if (e->len == e->cap) {
        size_t cap = e->cap ? e->cap * 2 : 8192;
        uint8_t *bigger = e->failed ? NULL : realloc(e->out, cap);
        if (!bigger) {
            e->failed = true;
            return;
        }
        e->out = bigger;
        e->cap = cap;
    }
    e->out[e->len++] = (uint8_t)byte;
}
static void put2(struct enc *e, unsigned v) { put(e, v >> 8), put(e, v & 255); }
static void put_n(struct enc *e, const uint8_t *p, int n) { for (int i = 0; i < n; i++) put(e, p[i]); }

static void put_bits(struct enc *e, unsigned value, int n)
{
    e->bits |= (uint32_t)value << (32 - e->nbits - n);
    e->nbits += n;
    while (e->nbits >= 8) {
        unsigned byte = e->bits >> 24;
        put(e, byte);
        if (byte == 0xff) put(e, 0);            /* stuffing */
        e->bits <<= 8;
        e->nbits -= 8;
    }
}

static void make_codes(struct codes *c, const uint8_t bits[16], const uint8_t *values)
{
    unsigned code = 0;
    int k = 0;
    memset(c, 0, sizeof(*c));
    for (int len = 1; len <= 16; len++, code <<= 1)
        for (int i = 0; i < bits[len - 1]; i++, k++) {
            c->code[values[k]] = (uint16_t)code++;
            c->size[values[k]] = (uint8_t)len;
        }
}

/* Forward DCT, the same factorisation as the decoder, output scaled by 8. */
static void fdct_1d(const int32_t in[8], int32_t out[8], int shift_even, int shift_odd)
{
#define K(x) ((int32_t)((x) * 8192 + 0.5))
#define DESCALE(v, n) (((v) + (1 << ((n) - 1))) >> (n))
    int32_t t0 = in[0] + in[7], t7 = in[0] - in[7], t1 = in[1] + in[6], t6 = in[1] - in[6];
    int32_t t2 = in[2] + in[5], t5 = in[2] - in[5], t3 = in[3] + in[4], t4 = in[3] - in[4];
    int32_t t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
    out[0] = shift_even < 0 ? (t10 + t11) * (1 << -shift_even) : DESCALE(t10 + t11, shift_even);
    out[4] = shift_even < 0 ? (t10 - t11) * (1 << -shift_even) : DESCALE(t10 - t11, shift_even);
    int32_t z1 = (t12 + t13) * K(0.541196100);
    out[2] = DESCALE(z1 + t13 * K(0.765366865), shift_odd);
    out[6] = DESCALE(z1 - t12 * K(1.847759065), shift_odd);
    int32_t a = t4 + t7, b = t5 + t6, c = t4 + t6, d = t5 + t7, z5 = (c + d) * K(1.175875602);
    t4 *= K(0.298631336), t5 *= K(2.053119869), t6 *= K(3.072711026), t7 *= K(1.501321110);
    a *= -K(0.899976223), b *= -K(2.562915447);
    c = c * -K(1.961570560) + z5, d = d * -K(0.390180644) + z5;
    out[7] = DESCALE(t4 + a + c, shift_odd);
    out[5] = DESCALE(t5 + b + d, shift_odd);
    out[3] = DESCALE(t6 + b + c, shift_odd);
    out[1] = DESCALE(t7 + a + d, shift_odd);
#undef K
#undef DESCALE
}

static inline int category(int v)
{
    int n = 0;
    for (v = v < 0 ? -v : v; v; v >>= 1) n++;
    return n;
}

/* Transforms, quantises and codes one block of samples (level shifted). */
static void encode_block(struct enc *e, const int16_t *px, int table, int *pred)
{
    int32_t ws[64], col[8], res[8];
    int16_t q[64];
    for (int r = 0; r < 8; r++) {
        int32_t in[8];
        for (int i = 0; i < 8; i++) in[i] = px[r * 8 + i];
        fdct_1d(in, ws + r * 8, -2, 11);
    }
    for (int i = 0; i < 8; i++) {
        for (int r = 0; r < 8; r++) col[r] = ws[r * 8 + i];
        fdct_1d(col, res, 2, 15);
        for (int r = 0; r < 8; r++) ws[r * 8 + i] = res[r];
    }
    for (int i = 0; i < 64; i++) {
        int v = ws[zigzag[i]], d = e->q[table][zigzag[i]] * 8;
        q[i] = (int16_t)(v < 0 ? -((-v + d / 2) / d) : (v + d / 2) / d);
    }
    int diff = q[0] - *pred, n = category(diff);
    *pred = q[0];
    put_bits(e, e->dc[table].code[n], e->dc[table].size[n]);
    if (n) put_bits(e, (unsigned)(diff < 0 ? diff - 1 : diff) & ((1u << n) - 1), n);
    int run = 0, last = 63;
    while (last > 0 && !q[last]) last--;
    for (int i = 1; i <= last; i++) {
        if (!q[i]) {
            run++;
            continue;
        }
        for (; run >= 16; run -= 16) put_bits(e, e->ac[table].code[0xf0], e->ac[table].size[0xf0]);
        n = category(q[i]);
        int sym = run << 4 | n;
        put_bits(e, e->ac[table].code[sym], e->ac[table].size[sym]);
        put_bits(e, (unsigned)(q[i] < 0 ? q[i] - 1 : q[i]) & ((1u << n) - 1), n);
        run = 0;
    }
    if (last < 63) put_bits(e, e->ac[table].code[0], e->ac[table].size[0]);
}

static void table_segment(struct enc *e, int id, const uint8_t bits[16], const uint8_t *values, int n)
{
    put2(e, 0xffc4);
    put2(e, (unsigned)(19 + n));
    put(e, (unsigned)id);
    put_n(e, bits, 16);
    put_n(e, values, n);
}

bool gfx_image_encode_jpeg(const gfx_surface *s, int quality, void **out, size_t *size)
{
    struct enc *e;
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0 || s->width > 65535
        || s->height > 65535 || !out || !size || !(e = malloc(sizeof(*e))))
        return false;
    memset(e, 0, sizeof(*e));
    quality = GFX_CLAMP(quality, 1, 100);
    int scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
    for (int i = 0; i < 64; i++) {
        int l = (quant_luma[i] * scale + 50) / 100, c = (quant_chroma[i] * scale + 50) / 100;
        e->q[0][i] = (uint8_t)GFX_CLAMP(l, 1, 255);
        e->q[1][i] = (uint8_t)GFX_CLAMP(c, 1, 255);
    }
    make_codes(&e->dc[0], dc_luma_bits, dc_values);
    make_codes(&e->dc[1], dc_chroma_bits, dc_values);
    make_codes(&e->ac[0], ac_luma_bits, ac_luma_values);
    make_codes(&e->ac[1], ac_chroma_bits, ac_chroma_values);
    int sub = quality >= 90 ? 1 : 2, mcu = 8 * sub, w = s->width, h = s->height;

    static const uint8_t jfif[] = {0xff, 0xd8, 0xff, 0xe0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0,
                                   0, 1, 0, 1, 0, 0};
    put_n(e, jfif, sizeof(jfif));
    for (int t = 0; t < 2; t++) {
        put2(e, 0xffdb);
        put2(e, 67);
        put(e, (unsigned)t);
        for (int i = 0; i < 64; i++) put(e, e->q[t][zigzag[i]]);
    }
    put2(e, 0xffc0);
    put2(e, 17);
    put(e, 8);
    put2(e, (unsigned)h);
    put2(e, (unsigned)w);
    put(e, 3);
    put(e, 1), put(e, (unsigned)(sub << 4 | sub)), put(e, 0);
    put(e, 2), put(e, 0x11), put(e, 1);
    put(e, 3), put(e, 0x11), put(e, 1);
    table_segment(e, 0x00, dc_luma_bits, dc_values, 12);
    table_segment(e, 0x10, ac_luma_bits, ac_luma_values, 162);
    table_segment(e, 0x01, dc_chroma_bits, dc_values, 12);
    table_segment(e, 0x11, ac_chroma_bits, ac_chroma_values, 162);
    static const uint8_t sos[] = {0xff, 0xda, 0, 12, 3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0};
    put_n(e, sos, sizeof(sos));

    int pred[3] = {0, 0, 0};
    for (int my = 0; my < h; my += mcu)
        for (int mx = 0; mx < w; mx += mcu) {
            int16_t y[16 * 16], cb[16 * 16], cr[16 * 16], block[64];
            /* colour conversion of the MCU; edges repeat the last pixel */
            for (int r = 0; r < mcu; r++) {
                const uint32_t *row = s->pixels + (size_t)GFX_MIN(my + r, h - 1) * (size_t)s->stride;
                for (int c = 0; c < mcu; c++) {
                    uint32_t p = row[GFX_MIN(mx + c, w - 1)];
                    int a = s->opaque ? 255 : (int)(p >> 24);
                    int R = (int)(p >> 16 & 255) + 255 - a, G = (int)(p >> 8 & 255) + 255 - a;
                    int B = (int)(p & 255) + 255 - a;
                    R = GFX_MIN(R, 255), G = GFX_MIN(G, 255), B = GFX_MIN(B, 255);
                    y[r * 16 + c] = (int16_t)(((19595 * R + 38470 * G + 7471 * B + 32768) >> 16) - 128);
                    cb[r * 16 + c] = (int16_t)((-11059 * R - 21709 * G + 32768 * B + 32768) >> 16);
                    cr[r * 16 + c] = (int16_t)((32768 * R - 27439 * G - 5329 * B + 32768) >> 16);
                }
            }
            for (int by = 0; by < sub; by++)
                for (int bx = 0; bx < sub; bx++) {
                    for (int i = 0; i < 64; i++) block[i] = y[(by * 8 + i / 8) * 16 + bx * 8 + i % 8];
                    encode_block(e, block, 0, &pred[0]);
                }
            for (int k = 0; k < 2; k++) {
                const int16_t *src = k ? cr : cb;
                for (int i = 0; i < 64; i++) {
                    int r = i / 8 * sub, c = i % 8 * sub;
                    block[i] = sub == 1 ? src[r * 16 + c]
                        : (int16_t)((src[r * 16 + c] + src[r * 16 + c + 1] + src[(r + 1) * 16 + c]
                                     + src[(r + 1) * 16 + c + 1] + 2) >> 2);
                }
                encode_block(e, block, 1, &pred[1 + k]);
            }
        }
    if (e->nbits) put_bits(e, (1u << (8 - e->nbits)) - 1, 8 - e->nbits);    /* pad with ones */
    put2(e, 0xffd9);
    bool ok = !e->failed;
    if (ok) {
        *out = e->out;
        *size = e->len;
    } else free(e->out);
    free(e);
    return ok;
}
