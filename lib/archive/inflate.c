/* Streaming decompression as a state machine.  Every state consumes its bits
 * only when all of them are there, so the input may stop anywhere. */
#include <archive/deflate.h>

#include <stdlib.h>
#include <string.h>

#define WINDOW 32768u
#define FAST_BITS 10
#define NEED_INPUT (-1)
#define BAD_CODE (-2)

struct huffman {
    uint16_t fast[1 << FAST_BITS];      /* length << 9 | symbol, 0 = longer code */
    uint16_t count[16];
    uint16_t symbol[288];
};

enum state {
    S_HEADER, S_GZIP_EXTRA_LEN, S_GZIP_EXTRA, S_GZIP_NAME, S_GZIP_COMMENT, S_GZIP_HCRC,
    S_BLOCK, S_STORED_LEN, S_STORED, S_TABLE, S_CODE_LENGTHS, S_LENGTHS, S_REPEAT,
    S_SYMBOL, S_LENGTH_EXTRA, S_DISTANCE, S_DISTANCE_EXTRA, S_MATCH, S_TRAILER, S_TRAILER2,
    S_END, S_ERROR
};

struct arc_inflate {
    enum arc_format format;
    enum state state;
    const char *error;
    uint64_t bits;
    unsigned nbits;
    bool last;
    unsigned header, gzip_flags;
    char name[256];
    uint32_t mtime;
    uint32_t check;
    uint64_t total;
    unsigned nlen, ndist, ncode, have, repeat_symbol;
    uint8_t lengths[320];
    unsigned length, distance, extra;   /* match being copied; stored bytes left */
    struct huffman literal, dist;
    unsigned pos;                       /* in the window */
    uint8_t window[WINDOW];
};

static const uint16_t length_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t length_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3,
    3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t dist_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
    9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static uint32_t reverse_bits(uint32_t v, unsigned n)
{
    uint32_t r = 0;
    while (n--) r = r << 1 | (v & 1), v >>= 1;
    return r;
}

/* Canonical code from lengths; false when it is over-subscribed or has gaps
 * (a single one-bit code is allowed, encoders use it for one distance). */
static bool build(struct huffman *h, const uint8_t *lengths, unsigned n)
{
    uint16_t offset[16], next[16];
    unsigned code = 0, used = 0;
    int left = 1;
    memset(h, 0, sizeof(*h));
    for (unsigned i = 0; i < n; i++) h->count[lengths[i]]++;
    used = n - h->count[0];
    h->count[0] = 0;
    offset[0] = offset[1] = 0;
    next[0] = 0;
    for (unsigned len = 1; len < 16; len++) {
        left = left * 2 - h->count[len];
        if (left < 0) return false;
        code = (code + h->count[len - 1]) << 1;
        next[len] = (uint16_t)code;
        if (len < 15) offset[len + 1] = (uint16_t)(offset[len] + h->count[len]);
    }
    if (left > 0 && !(used <= 1 && h->count[1] == used)) return false;
    for (unsigned i = 0; i < n; i++) {
        unsigned len = lengths[i];
        if (!len) continue;
        h->symbol[offset[len]++] = (uint16_t)i;
        unsigned c = next[len]++;
        if (len <= FAST_BITS)
            for (uint32_t r = reverse_bits(c, len); r < 1 << FAST_BITS; r += 1u << len)
                h->fast[r] = (uint16_t)(len << 9 | i);
    }
    return true;
}

static inline void drop(arc_inflate *s, unsigned n)
{
    s->bits >>= n;
    s->nbits -= n;
}

static inline int decode(arc_inflate *s, const struct huffman *h)
{
    unsigned entry = h->fast[s->bits & ((1 << FAST_BITS) - 1)];
    if (entry) {
        unsigned len = entry >> 9;
        if (len > s->nbits) return NEED_INPUT;
        drop(s, len);
        return (int)(entry & 511);
    }
    int code = 0, first = 0, index = 0;
    for (unsigned len = 1; len < 16; len++) {
        if (len > s->nbits) return NEED_INPUT;
        code |= (int)(s->bits >> (len - 1) & 1);
        int count = h->count[len];
        if (code - count < first) {
            drop(s, len);
            return h->symbol[index + (code - first)];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return BAD_CODE;
}

arc_inflate *arc_inflate_new(enum arc_format format)
{
    arc_inflate *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->format = format;
    arc_inflate_next(s);
    return s;
}
void arc_inflate_free(arc_inflate *s) { free(s); }
size_t arc_inflate_pending(const arc_inflate *s) { return s->nbits / 8; }
int arc_inflate_peek(const arc_inflate *s) { return s->nbits >= 8 ? (int)(s->bits & 255) : -1; }
void arc_inflate_next(arc_inflate *s)
{
    s->state = s->format == ARC_RAW ? S_BLOCK : S_HEADER;
    s->error = "";
    s->last = false;
    s->header = s->gzip_flags = 0;
    s->name[0] = 0;
    s->mtime = 0;
    s->check = s->format == ARC_ZLIB ? 1 : 0;
    s->total = 0;
    s->pos = 0;
    drop(s, s->nbits & 7);
}
const char *arc_inflate_error(const arc_inflate *s) { return s->error; }
uint64_t arc_inflate_total(const arc_inflate *s) { return s->total; }
const char *arc_inflate_name(const arc_inflate *s) { return s->name; }
uint32_t arc_inflate_mtime(const arc_inflate *s) { return s->mtime; }

static int fail(arc_inflate *s, const char *why)
{
    s->state = S_ERROR;
    s->error = why;
    return ARC_ERROR;
}

static void fixed_tables(arc_inflate *s)
{
    uint8_t l[288];
    memset(l, 8, 144);
    memset(l + 144, 9, 112);
    memset(l + 256, 7, 24);
    memset(l + 280, 8, 8);
    build(&s->literal, l, 288);
    memset(l, 5, 32);
    build(&s->dist, l, 32);             /* 30 and 31 are refused when used */
}

/* Takes n bits (n <= 32) or leaves the function: more input is needed. */
#define TAKE(var, n) do { \
        unsigned n_ = (n); \
        if (s->nbits < n_) goto need_input; \
        (var) = (uint32_t)(s->bits & ((1ull << n_) - 1)); \
        drop(s, n_); \
    } while (0)

int arc_inflate_run(arc_inflate *s, const uint8_t **in, size_t *in_left, uint8_t **out,
                    size_t *out_left)
{
    const uint8_t *src = *in, *src_end = src + *in_left;
    uint8_t *dst = *out, *dst_end = dst + *out_left, *checked = dst;
    int result = ARC_OK;
    uint32_t v;

    for (;;) {
        while (s->nbits <= 56 && src < src_end) {
            s->bits |= (uint64_t)*src++ << s->nbits;
            s->nbits += 8;
        }
        switch (s->state) {
        case S_HEADER:
            if (s->format == ARC_ZLIB) {
                TAKE(v, 16);
                if ((v & 15) != 8 || (v >> 4 & 15) > 7 || ((v & 255) << 8 | v >> 8) % 31) {
                    result = fail(s, "not a zlib stream");
                    goto out;
                }
                if (v & 0x2000) { result = fail(s, "preset dictionary"); goto out; }
                s->state = S_BLOCK;
                break;
            }
            /* gzip: 10 bytes, taken in three steps */
            if (s->header == 0) {
                TAKE(v, 32);
                if ((v & 0xFFFF) != 0x8B1F) { result = fail(s, "not a gzip stream"); goto out; }
                if ((v >> 16 & 255) != 8) { result = fail(s, "unknown compression"); goto out; }
                s->gzip_flags = v >> 24;
                if (s->gzip_flags & 0xE0) { result = fail(s, "unknown gzip flags"); goto out; }
                s->header = 1;
            } else if (s->header == 1) {
                TAKE(v, 32);
                s->mtime = v;
                s->header = 2;
            } else {
                TAKE(v, 16);
                s->state = S_GZIP_EXTRA_LEN;
                s->have = 0;
            }
            break;
        case S_GZIP_EXTRA_LEN:
            if (s->gzip_flags & 4) {
                TAKE(v, 16);
                s->extra = v;
            } else {
                s->extra = 0;
            }
            s->state = S_GZIP_EXTRA;
            break;
        case S_GZIP_EXTRA:
            if (s->extra) {
                TAKE(v, 8);
                s->extra--;
            } else {
                s->state = S_GZIP_NAME;
            }
            break;
        case S_GZIP_NAME:
        case S_GZIP_COMMENT:
            if (s->gzip_flags & (s->state == S_GZIP_NAME ? 8 : 16)) {
                TAKE(v, 8);
                if (s->state == S_GZIP_NAME && s->have < sizeof(s->name) - 1) {
                    s->name[s->have++] = (char)v;
                    s->name[s->have] = 0;
                }
                if (v) break;
            }
            s->state = s->state == S_GZIP_NAME ? S_GZIP_COMMENT : S_GZIP_HCRC;
            break;
        case S_GZIP_HCRC:
            if (s->gzip_flags & 2) TAKE(v, 16);
            s->state = S_BLOCK;
            break;

        case S_BLOCK:
            if (s->last) {
                drop(s, s->nbits & 7);
                s->state = s->format == ARC_RAW ? S_END : S_TRAILER;
                break;
            }
            TAKE(v, 3);
            s->last = v & 1;
            switch (v >> 1) {
            case 0:
                drop(s, s->nbits & 7);
                s->state = S_STORED_LEN;
                break;
            case 1:
                fixed_tables(s);
                s->state = S_SYMBOL;
                break;
            case 2:
                s->state = S_TABLE;
                break;
            default:
                result = fail(s, "invalid block type");
                goto out;
            }
            break;
        case S_STORED_LEN:
            TAKE(v, 32);
            if ((v & 0xFFFF) != (~v >> 16 & 0xFFFF)) {
                result = fail(s, "invalid stored block");
                goto out;
            }
            s->extra = v & 0xFFFF;
            s->state = S_STORED;
            break;
        case S_STORED: {
            if (!s->extra) { s->state = S_BLOCK; break; }
            if (dst == dst_end) goto out;
            if (s->nbits) {             /* bytes that were read ahead */
                TAKE(v, 8);
                s->window[s->pos++ & (WINDOW - 1)] = *dst++ = (uint8_t)v;
                s->extra--;
                s->total++;
                break;
            }
            size_t n = s->extra;
            if (n > (size_t)(src_end - src)) n = (size_t)(src_end - src);
            if (n > (size_t)(dst_end - dst)) n = (size_t)(dst_end - dst);
            unsigned at = s->pos & (WINDOW - 1);
            if (n > WINDOW - at) n = WINDOW - at;
            if (!n) goto need_input;
            memcpy(s->window + at, src, n);
            memcpy(dst, src, n);
            src += n;
            dst += n;
            s->pos += (unsigned)n;
            s->total += n;
            s->extra -= (unsigned)n;
            break;
        }
        case S_TABLE:
            TAKE(v, 14);
            s->nlen = (v & 31) + 257;
            s->ndist = (v >> 5 & 31) + 1;
            s->ncode = (v >> 10) + 4;
            if (s->nlen > 286 || s->ndist > 30) {
                result = fail(s, "too many codes");
                goto out;
            }
            s->have = 0;
            memset(s->lengths, 0, sizeof(s->lengths));
            s->state = S_CODE_LENGTHS;
            break;
        case S_CODE_LENGTHS: {
            static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3,
                                              13, 2, 14, 1, 15};
            if (s->have < s->ncode) {
                TAKE(v, 3);
                s->lengths[order[s->have++]] = (uint8_t)v;
                break;
            }
            if (!build(&s->literal, s->lengths, 19)) {
                result = fail(s, "invalid code lengths");
                goto out;
            }
            s->have = 0;
            memset(s->lengths, 0, sizeof(s->lengths));
            s->state = S_LENGTHS;
            break;
        }
        case S_LENGTHS: {
            if (s->have == s->nlen + s->ndist) {
                if (!s->lengths[256]) { result = fail(s, "no end code"); goto out; }
                if (!build(&s->dist, s->lengths + s->nlen, s->ndist) ||
                    !build(&s->literal, s->lengths, s->nlen)) {
                    result = fail(s, "invalid Huffman code");
                    goto out;
                }
                s->state = S_SYMBOL;
                break;
            }
            int symbol = decode(s, &s->literal);
            if (symbol == NEED_INPUT) goto need_input;
            if (symbol < 0) { result = fail(s, "invalid code"); goto out; }
            if (symbol < 16) {
                s->lengths[s->have++] = (uint8_t)symbol;
            } else {
                s->repeat_symbol = (unsigned)symbol;
                s->state = S_REPEAT;
            }
            break;
        }
        case S_REPEAT: {
            unsigned kind = s->repeat_symbol - 16;
            TAKE(v, kind == 0 ? 2 : kind == 1 ? 3 : 7);
            unsigned n = v + (kind == 2 ? 11 : 3);
            if ((kind == 0 && !s->have) || s->have + n > s->nlen + s->ndist) {
                result = fail(s, "invalid length repeat");
                goto out;
            }
            uint8_t value = kind == 0 ? s->lengths[s->have - 1] : 0;
            while (n--) s->lengths[s->have++] = value;
            s->state = S_LENGTHS;
            break;
        }

        case S_SYMBOL: {
            if (dst == dst_end) goto out;
            int symbol = decode(s, &s->literal);
            if (symbol == NEED_INPUT) goto need_input;
            if (symbol < 0) { result = fail(s, "invalid code"); goto out; }
            if (symbol < 256) {
                s->window[s->pos++ & (WINDOW - 1)] = *dst++ = (uint8_t)symbol;
                s->total++;
                break;
            }
            if (symbol == 256) { s->state = S_BLOCK; break; }
            if (symbol > 285) { result = fail(s, "invalid length code"); goto out; }
            s->length = (unsigned)symbol - 257;
            s->state = S_LENGTH_EXTRA;
        }   /* fall through */
        case S_LENGTH_EXTRA:
            TAKE(v, length_extra[s->length]);
            s->length = length_base[s->length] + v;
            s->state = S_DISTANCE;
            /* fall through */
        case S_DISTANCE: {
            int symbol = decode(s, &s->dist);
            if (symbol == NEED_INPUT) goto need_input;
            if (symbol < 0 || symbol > 29) {
                result = fail(s, "invalid distance code");
                goto out;
            }
            s->distance = (unsigned)symbol;
            s->state = S_DISTANCE_EXTRA;
        }   /* fall through */
        case S_DISTANCE_EXTRA:
            TAKE(v, dist_extra[s->distance]);
            s->distance = dist_base[s->distance] + v;
            if (s->distance > s->total) { result = fail(s, "distance too far back"); goto out; }
            s->state = S_MATCH;
            /* fall through */
        case S_MATCH: {
            size_t n = s->length;
            if (n > (size_t)(dst_end - dst)) n = (size_t)(dst_end - dst);
            s->length -= (unsigned)n;
            s->total += n;
            unsigned to = s->pos, from = to - s->distance;
            s->pos += (unsigned)n;
            while (n--) {
                uint8_t c = s->window[from++ & (WINDOW - 1)];
                s->window[to++ & (WINDOW - 1)] = *dst++ = c;
            }
            if (s->length) goto out;
            s->state = S_SYMBOL;
            break;
        }

        case S_TRAILER:
            TAKE(v, 32);
            if (s->format == ARC_GZIP) {
                s->check = arc_crc32(s->check, checked, (size_t)(dst - checked));
            } else {
                s->check = arc_adler32(s->check, checked, (size_t)(dst - checked));
                v = v >> 24 | (v >> 8 & 0xFF00) | (v & 0xFF00) << 8 | v << 24;
            }
            checked = dst;
            if (v != s->check) { result = fail(s, "checksum mismatch"); goto out; }
            s->state = s->format == ARC_GZIP ? S_TRAILER2 : S_END;
            break;
        case S_TRAILER2:
            TAKE(v, 32);
            if (v != (uint32_t)s->total) { result = fail(s, "length mismatch"); goto out; }
            s->state = S_END;
            break;
        case S_END:
            result = ARC_END;
            goto out;
        case S_ERROR:
            result = ARC_ERROR;
            goto out;
        }
    }
need_input:
    /* The bit buffer holds more than any state needs, so the input is empty. */
out:
    if (s->format == ARC_GZIP)
        s->check = arc_crc32(s->check, checked, (size_t)(dst - checked));
    else if (s->format == ARC_ZLIB)
        s->check = arc_adler32(s->check, checked, (size_t)(dst - checked));
    *in = src;
    *in_left = (size_t)(src_end - src);
    *out = dst;
    *out_left = (size_t)(dst_end - dst);
    return result;
}

bool arc_decompress(enum arc_format format, const void *data, size_t size, size_t limit,
                    uint8_t **out, size_t *out_size)
{
    arc_inflate *s = arc_inflate_new(format);
    const uint8_t *in = data;
    size_t capacity = size < limit / 4 ? size * 4 + 256 : limit, used = 0;
    if (capacity > limit) capacity = limit;
    uint8_t *buf = s ? malloc(capacity + 1) : NULL;
    int result = ARC_OK;
    while (buf) {
        uint8_t *to = buf + used;
        size_t room = capacity - used;
        result = arc_inflate_run(s, &in, &size, &to, &room);
        used = (size_t)(to - buf);
        if (result != ARC_OK || room) break;
        if (capacity == limit) {
            /* full: the stream may still end exactly here */
            uint8_t extra, *e = &extra;
            size_t one = 1;
            result = arc_inflate_run(s, &in, &size, &e, &one);
            if (!one) result = ARC_ERROR;
            break;
        }
        size_t grown = capacity < limit / 2 ? capacity * 2 : limit;
        uint8_t *bigger = realloc(buf, grown + 1);
        if (!bigger) { result = ARC_ERROR; break; }
        buf = bigger;
        capacity = grown;
    }
    arc_inflate_free(s);
    if (!buf || result != ARC_END) {
        free(buf);
        return false;
    }
    buf[used] = 0;
    *out = buf;
    *out_size = used;
    return true;
}
