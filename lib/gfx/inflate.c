/* DEFLATE decompression (RFC 1951) and the checksums that go with it. */
#include "internal.h"

#define FAST_BITS 10
#define MAX_BITS 15

struct huffman {
    uint16_t fast[1 << FAST_BITS];      /* symbol << 4 | length, 0 = longer code */
    uint16_t count[MAX_BITS + 1];
    uint16_t symbol[288];               /* symbols ordered by code */
};

struct inflater {
    const uint8_t *in, *end;
    uint32_t bits;
    int nbits;
    size_t overrun;             /* zero bytes fed after the end of the input */
    uint8_t *out;
    size_t len, cap, max;
    bool failed;
};

static bool build(struct huffman *h, const uint8_t *lengths, int n)
{
    uint16_t offs[MAX_BITS + 2], next[MAX_BITS + 1];
    int left = 1;
    memset(h->count, 0, sizeof(h->count));
    memset(h->fast, 0, sizeof(h->fast));
    for (int i = 0; i < n; i++) h->count[lengths[i]]++;
    h->count[0] = 0;
    for (int len = 1; len <= MAX_BITS; len++) {
        left = left * 2 - h->count[len];
        if (left < 0) return false;             /* more codes than the length allows */
    }
    offs[1] = 0;
    for (int len = 1; len <= MAX_BITS; len++) offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
    for (int i = 0; i < n; i++)
        if (lengths[i]) h->symbol[offs[lengths[i]]++] = (uint16_t)i;
    /* canonical codes, bit-reversed because the stream is read LSB first */
    unsigned code = 0;
    for (int len = 1; len <= MAX_BITS; len++) {
        next[len] = (uint16_t)code;
        code = (code + h->count[len]) << 1;
    }
    for (int i = 0; i < n; i++) {
        int len = lengths[i];
        if (!len || len > FAST_BITS) continue;
        unsigned c = next[len]++, rev = 0;
        for (int b = 0; b < len; b++) rev |= ((c >> b) & 1) << (len - 1 - b);
        for (unsigned k = rev; k < (1u << FAST_BITS); k += 1u << len)
            h->fast[k] = (uint16_t)(i << 4 | len);
    }
    return true;
}

static inline void refill(struct inflater *s)
{
    while (s->nbits <= 24) {
        uint32_t byte = 0;
        if (s->in < s->end) byte = *s->in++;
        else s->overrun++;
        s->bits |= byte << s->nbits;
        s->nbits += 8;
    }
}

static inline uint32_t take(struct inflater *s, int n)
{
    refill(s);
    uint32_t v = s->bits & ((1u << n) - 1);
    s->bits >>= n;
    s->nbits -= n;
    return v;
}

static int decode(struct inflater *s, const struct huffman *h)
{
    refill(s);
    unsigned e = h->fast[s->bits & ((1 << FAST_BITS) - 1)];
    if (e) {
        s->bits >>= e & 15;
        s->nbits -= (int)(e & 15);
        return (int)(e >> 4);
    }
    /* long code: walk the canonical code one bit at a time */
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAX_BITS; len++) {
        code |= (int)(s->bits & 1);
        s->bits >>= 1;
        s->nbits--;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static bool room(struct inflater *s, size_t n)
{
    if (n <= s->cap - s->len) return true;
    if (n > s->max - s->len) return false;
    size_t cap = s->cap * 2;
    if (cap < s->len + n) cap = s->len + n;
    if (cap > s->max) cap = s->max;
    uint8_t *bigger = realloc(s->out, cap ? cap : 1);
    if (!bigger) return false;
    s->out = bigger;
    s->cap = cap;
    return true;
}

static const uint16_t len_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35,
                                      43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
                                      4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t dist_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                       257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                       8193, 12289, 16385, 24577};
static const uint8_t dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
                                       9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static bool block(struct inflater *s, const struct huffman *lit, const struct huffman *dist)
{
    for (;;) {
        int sym = decode(s, lit);
        if (sym < 0 || s->overrun > 4) return false;
        if (sym < 256) {
            if (s->len == s->cap && !room(s, 1)) return false;
            s->out[s->len++] = (uint8_t)sym;
            continue;
        }
        if (sym == 256) return true;
        if (sym > 285) return false;
        size_t len = len_base[sym - 257] + take(s, len_extra[sym - 257]);
        int d = decode(s, dist);
        if (d < 0 || d > 29) return false;
        size_t distance = dist_base[d] + take(s, dist_extra[d]);
        if (distance > s->len || !room(s, len)) return false;
        uint8_t *to = s->out + s->len;
        const uint8_t *from = to - distance;
        s->len += len;
        if (distance >= len) memcpy(to, from, len);
        else if (distance == 1) memset(to, *from, len);
        else if (len >= 32) {
            /* The prefix grows with each copy. Never read beyond the
             * already decoded prefix or pass overlapping spans to memcpy. */
            while (len) {
                size_t count = GFX_MIN(distance, len);
                memcpy(to, from, count);
                to += count;
                distance += count;
                len -= count;
            }
        } else while (len--) *to++ = *from++;
    }
}

static bool dynamic_block(struct inflater *s, struct huffman *lit, struct huffman *dist)
{
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    uint8_t lengths[320];
    int nlit = (int)take(s, 5) + 257, ndist = (int)take(s, 5) + 1, ncode = (int)take(s, 4) + 4;
    if (nlit > 286 || ndist > 30) return false;
    memset(lengths, 0, 19);
    for (int i = 0; i < ncode; i++) lengths[order[i]] = (uint8_t)take(s, 3);
    if (!build(lit, lengths, 19)) return false;         /* borrowed for the length code */
    for (int i = 0; i < nlit + ndist;) {
        int sym = decode(s, lit), repeat, value = 0;
        if (sym < 0 || s->overrun > 4) return false;
        if (sym < 16) {
            lengths[i++] = (uint8_t)sym;
            continue;
        }
        if (sym == 16) {
            if (!i) return false;
            value = lengths[i - 1];
            repeat = 3 + (int)take(s, 2);
        } else if (sym == 17) repeat = 3 + (int)take(s, 3);
        else repeat = 11 + (int)take(s, 7);
        if (i + repeat > nlit + ndist) return false;
        while (repeat--) lengths[i++] = (uint8_t)value;
    }
    if (!lengths[256]) return false;                    /* no way to end the block */
    return build(dist, lengths + nlit, ndist) && build(lit, lengths, nlit);
}

static void *inflate_stream(const void *data, size_t size, size_t max_output, size_t *out_size, bool exact)
{
    struct inflater s;
    struct huffman *lit = data ? malloc(2 * sizeof(*lit)) : NULL, *dist = lit ? lit + 1 : NULL;
    bool last = false, ok = lit != NULL;
    memset(&s, 0, sizeof(s));
    if (!ok) return NULL;
    s.in = data;
    s.end = s.in + size;
    s.max = max_output ? max_output : (size_t)256 << 20;
    ok = room(&s, exact ? s.max : GFX_MIN(s.max, GFX_MAX(size * 3, (size_t)4096)));
    while (ok && !last) {
        last = take(&s, 1);
        switch (take(&s, 2)) {
        case 0: {               /* stored: whole bytes follow a length and its complement */
            take(&s, s.nbits & 7);
            uint32_t len = take(&s, 16), nlen = take(&s, 16);
            /* give the bytes still in the bit buffer back */
            while (s.nbits >= 8 && s.overrun) s.nbits -= 8, s.overrun--;
            s.in -= s.nbits / 8;
            s.bits = 0;
            s.nbits = 0;
            ok = len == (nlen ^ 0xffff) && !s.overrun && (size_t)(s.end - s.in) >= len && room(&s, len);
            if (ok) {
                memcpy(s.out + s.len, s.in, len);
                s.len += len;
                s.in += len;
            }
            break;
        }
        case 1: {
            uint8_t lengths[320];
            memset(lengths, 8, 144);
            memset(lengths + 144, 9, 112);
            memset(lengths + 256, 7, 24);
            memset(lengths + 280, 8, 8);
            memset(lengths + 288, 5, 32);
            ok = build(lit, lengths, 288) && build(dist, lengths + 288, 30) && block(&s, lit, dist);
            break;
        }
        case 2:
            ok = dynamic_block(&s, lit, dist) && block(&s, lit, dist);
            break;
        default:
            ok = false;
        }
        /* reading zeros past the end is only fine for the few look-ahead bits */
        if (s.overrun > 4 || (s.overrun && (size_t)s.nbits < s.overrun * 8)) ok = false;
    }
    free(lit);
    if (!ok || (exact && s.len != s.max)) {
        free(s.out);
        return NULL;
    }
    if (out_size) *out_size = s.len;
    return s.out ? s.out : malloc(1);
}

void *gfx_inflate(const void *data, size_t size, size_t max_output, size_t *out_size)
{
    return inflate_stream(data, size, max_output, out_size, false);
}

void *gfx_inflate_exact(const void *data, size_t size, size_t output_size)
{
    if (!output_size) return NULL;
    return inflate_stream(data, size, output_size, NULL, true);
}

void *gfx_zlib_inflate(const void *data, size_t size, size_t max_output, size_t *out_size)
{
    const uint8_t *p = data;
    if (size < 6 || (p[0] & 15) != 8 || (p[0] << 8 | p[1]) % 31 || (p[1] & 0x20)) return NULL;
    /* the Adler-32 trailer is not checked: a damaged image still shows */
    return gfx_inflate(p + 2, size - 2, max_output, out_size);
}

uint32_t gfx_crc32(uint32_t crc, const void *data, size_t size)
{
    static uint32_t table[256];
    const uint8_t *p = data;
    if (!table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ c >> 1 : c >> 1;
            table[i] = c;
        }
    crc = ~crc;
    while (size--) crc = table[(crc ^ *p++) & 255] ^ crc >> 8;
    return ~crc;
}

uint32_t gfx_adler32(uint32_t adler, const void *data, size_t size)
{
    const uint8_t *p = data;
    uint32_t a = adler & 0xffff, b = adler >> 16;
    while (size) {
        size_t n = size < 5552 ? size : 5552;   /* largest run without overflow */
        size -= n;
        while (n--) a += *p++, b += a;
        a %= 65521;
        b %= 65521;
    }
    return b << 16 | a;
}
