/* Compression: hash chains with lazy matching, dynamic Huffman codes.  Every
 * block is written in the smallest of the three forms. */
#include <archive/deflate.h>

#include <stdlib.h>
#include <string.h>

#define WINDOW 32768
#define MAX_MATCH 258
#define MIN_MATCH 3
#define LOOKAHEAD (MAX_MATCH + MIN_MATCH + 1)   /* wanted before searching */
#define MAX_DIST (WINDOW - LOOKAHEAD)
#define HASH_BITS 15
#define SYMBOLS 32768                           /* per block */
#define NLIT 286
#define NDIST 30

struct tree {
    uint32_t freq[NLIT];
    uint16_t code[NLIT];
    uint8_t len[NLIT];
};
struct level {
    uint16_t good, lazy, nice, chain;           /* the meaning is that of zlib */
};
static const struct level levels[10] = {
    {0, 0, 0, 0}, {4, 0, 8, 4}, {4, 0, 16, 8}, {4, 4, 32, 32}, {4, 4, 16, 16},
    {8, 16, 32, 32}, {8, 16, 128, 128}, {8, 32, 128, 256}, {32, 128, 258, 1024},
    {32, 258, 258, 4096}};

struct arc_deflate {
    enum arc_format format;
    int level;
    enum { D_HEADER, D_DATA, D_TRAILER, D_DONE } state;
    uint32_t check, mtime;
    uint64_t total;
    char name[256];
    /* The window: text[0..end), next byte to encode at pos. */
    uint8_t text[2 * WINDOW];
    int pos, end, block_start;                  /* block_start < 0: scrolled out */
    uint16_t head[1 << HASH_BITS], prev[WINDOW];
    bool have_literal;                          /* lazy: text[pos - 1] is undecided */
    int prev_length, prev_distance;
    /* Symbols of the current block: distance 0 = literal. */
    unsigned nsym;
    uint16_t sym_dist[SYMBOLS];
    uint8_t sym_lit[SYMBOLS];
    struct tree lit, dist, codes;
    /* Finished output waiting for room. */
    uint64_t bits;
    unsigned nbits;
    size_t out_pos, out_len;
    uint8_t out[SYMBOLS * 6 + 1024];
};

static uint8_t length_code[256], dist_code[512];
static uint16_t length_base[29], dist_base[30];
static const uint8_t length_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3,
    3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint8_t dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
    9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

__attribute__((constructor)) static void make_tables(void)
{
    int length = 0, dist = 0;
    for (int c = 0; c < 28; c++) {
        length_base[c] = (uint16_t)length;
        for (int i = 0; i < 1 << length_extra[c] && length < 256; i++)
            length_code[length++] = (uint8_t)c;
    }
    length_code[255] = 28;                      /* 258 has a code of its own */
    length_base[28] = 255;
    for (int c = 0; c < 30; c++) {
        dist_base[c] = (uint16_t)dist;
        for (int i = 0; i < 1 << dist_extra[c]; i++, dist++)
            dist_code[dist < 256 ? dist : 256 + (dist >> 7)] = (uint8_t)c;
    }
}
static inline int code_of_distance(int d)       /* d = distance - 1 */
{
    return dist_code[d < 256 ? d : 256 + (d >> 7)];
}

arc_deflate *arc_deflate_new(enum arc_format format, int level)
{
    arc_deflate *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->format = format;
    s->level = level < 0 || level > 9 ? 6 : level;
    s->check = format == ARC_ZLIB ? 1 : 0;
    s->prev_length = MIN_MATCH - 1;
    return s;
}
void arc_deflate_free(arc_deflate *s) { free(s); }
void arc_deflate_gzip_header(arc_deflate *s, const char *name, uint32_t mtime)
{
    size_t n = strlen(name);
    if (n >= sizeof(s->name)) n = sizeof(s->name) - 1;
    memcpy(s->name, name, n);
    s->name[n] = 0;
    s->mtime = mtime;
}

/* --- Bits ------------------------------------------------------------------- */
static void put_byte(arc_deflate *s, unsigned v) { s->out[s->out_len++] = (uint8_t)v; }
static inline void put_bits(arc_deflate *s, uint32_t v, unsigned n)
{
    s->bits |= (uint64_t)v << s->nbits;
    s->nbits += n;
    while (s->nbits >= 8) {
        put_byte(s, (unsigned)(s->bits & 255));
        s->bits >>= 8;
        s->nbits -= 8;
    }
}
static void align(arc_deflate *s)
{
    if (s->nbits) put_byte(s, (unsigned)(s->bits & 255));
    s->bits = 0;
    s->nbits = 0;
}
static void put32(arc_deflate *s, uint32_t v)
{
    for (int i = 0; i < 4; i++) put_byte(s, v >> (8 * i) & 255);
}

/* --- Huffman codes ------------------------------------------------------------ */
static void assign_codes(struct tree *t, int n)
{
    unsigned count[16] = {0}, next[16], code = 0;
    for (int i = 0; i < n; i++) count[t->len[i]]++;
    count[0] = 0;
    for (int l = 1; l < 16; l++) next[l] = code = (code + count[l - 1]) << 1;
    for (int i = 0; i < n; i++) {
        unsigned v = t->len[i] ? next[t->len[i]]++ : 0, r = 0;
        for (int b = 0; b < t->len[i]; b++) r = r << 1 | (v & 1), v >>= 1;
        t->code[i] = (uint16_t)r;
    }
}

static int by_frequency(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

/* Optimal lengths by the two-queue method, then shortened to `limit`. */
static void make_tree(struct tree *t, int n, int limit)
{
    uint32_t item[NLIT];                        /* frequency << 9 | symbol */
    uint32_t weight[2 * NLIT];
    uint16_t parent[2 * NLIT];
    uint8_t depth[2 * NLIT];
    unsigned count[33] = {0};
    int used = 0;

    /* Decoders want at least two codes. */
    for (int i = 0; i < n; i++) used += t->freq[i] != 0;
    for (int i = 0; used < 2; i++)
        if (!t->freq[i]) t->freq[i] = 1, used++;
    used = 0;
    for (int i = 0; i < n; i++) {
        t->len[i] = 0;
        if (t->freq[i]) item[used++] = t->freq[i] << 9 | (uint32_t)i;
    }
    qsort(item, (size_t)used, sizeof(item[0]), by_frequency);
    for (int i = 0; i < used; i++) weight[i] = item[i] >> 9;
    int leaf = 0, node = used, last = 2 * used - 1;
    for (int k = used; k < last; k++) {
        uint32_t sum = 0;
        for (int j = 0; j < 2; j++) {
            int pick = leaf < used && (node >= k || weight[leaf] <= weight[node]) ? leaf++ : node++;
            sum += weight[pick];
            parent[pick] = (uint16_t)k;
        }
        weight[k] = sum;
    }
    depth[last - 1] = 0;
    for (int i = last - 2; i >= 0; i--) {
        depth[i] = (uint8_t)(depth[parent[i]] + 1);     /* < 32: 32768 symbols a block */
        if (i < used) count[depth[i] > limit ? limit : depth[i]]++;
    }
    uint32_t space = 0;
    for (int l = 1; l <= limit; l++) space += count[l] << (limit - l);
    while (space > 1u << limit) {               /* lengthen a shorter code */
        count[limit]--;
        for (int l = limit - 1; l > 0; l--)
            if (count[l]) {
                count[l]--;
                count[l + 1] += 2;
                break;
            }
        space--;
    }
    for (int l = limit, i = 0; l > 0; l--)      /* the rarest get the longest */
        for (unsigned c = count[l]; c; c--) t->len[item[i++] & 511] = (uint8_t)l;
    assign_codes(t, n);
}

/* --- Blocks --------------------------------------------------------------------- */
static void write_symbols(arc_deflate *s, const struct tree *lit, const struct tree *dist)
{
    for (unsigned i = 0; i < s->nsym; i++) {
        unsigned d = s->sym_dist[i], c = s->sym_lit[i];
        if (!d) {
            put_bits(s, lit->code[c], lit->len[c]);
            continue;
        }
        int lc = length_code[c], dc = code_of_distance((int)d - 1);
        put_bits(s, lit->code[257 + lc], lit->len[257 + lc]);
        put_bits(s, c - length_base[lc], length_extra[lc]);
        put_bits(s, dist->code[dc], dist->len[dc]);
        put_bits(s, d - 1 - dist_base[dc], dist_extra[dc]);
    }
    put_bits(s, lit->code[256], lit->len[256]);
}

static uint64_t cost(const struct tree *t, const uint8_t *len, int n, const uint8_t *extra,
                     int first)
{
    uint64_t bits = 0;
    for (int i = 0; i < n; i++)
        bits += (uint64_t)t->freq[i] * (len[i] + (i >= first ? extra[i - first] : 0u));
    return bits;
}

/* Run-length codes of the code lengths; with emit = false only counts them. */
static void send_lengths(arc_deflate *s, const uint8_t *len, int n, bool emit)
{
    struct tree *t = &s->codes;
    for (int i = 0; i < n;) {
        int run = 1, value = len[i];
        while (i + run < n && len[i + run] == value) run++;
        i += run;
        if (value) {
            if (emit) put_bits(s, t->code[value], t->len[value]);
            else t->freq[value]++;
            run--;
        }
        while (run) {
            int kind = -1, take = 1, base = 0;
            if (run >= 3) {
                kind = value ? 16 : run <= 10 ? 17 : 18;
                base = kind == 18 ? 11 : 3;
                int most = kind == 16 ? 6 : kind == 17 ? 10 : 138;
                take = run < most ? run : most;
            }
            int symbol = kind < 0 ? value : kind;
            if (emit) {
                put_bits(s, t->code[symbol], t->len[symbol]);
                if (kind >= 0) put_bits(s, (uint32_t)(take - base), kind == 16 ? 2 : kind == 17 ? 3 : 7);
            } else {
                t->freq[symbol]++;
            }
            run -= take;
        }
    }
}

static void flush_block(arc_deflate *s, bool last)
{
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1,
                                      15};
    static const uint8_t code_extra[3] = {2, 3, 7};
    int raw = s->pos - s->block_start - s->have_literal;
    uint64_t stored = s->block_start < 0 || raw > 65535 ? UINT64_MAX : ((uint64_t)raw + 5) * 8;

    if (s->level == 0) {
        s->lit.freq[256] = 0;
    } else {
        uint8_t fixed_lit[NLIT], fixed_dist[NDIST], both[NLIT + NDIST];
        s->lit.freq[256] = 1;
        make_tree(&s->lit, NLIT, 15);
        make_tree(&s->dist, NDIST, 15);
        int nlit = NLIT, ndist = NDIST, ncode = 19;
        while (nlit > 257 && !s->lit.len[nlit - 1]) nlit--;
        while (ndist > 1 && !s->dist.len[ndist - 1]) ndist--;
        memcpy(both, s->lit.len, (size_t)nlit);
        memcpy(both + nlit, s->dist.len, (size_t)ndist);
        memset(s->codes.freq, 0, sizeof(s->codes.freq));
        send_lengths(s, both, nlit + ndist, false);
        make_tree(&s->codes, 19, 7);
        while (ncode > 4 && !s->codes.len[order[ncode - 1]]) ncode--;
        uint64_t dynamic = 17 + 3 * (unsigned)ncode + cost(&s->codes, s->codes.len, 19, code_extra, 16) +
                           cost(&s->lit, s->lit.len, NLIT, length_extra, 257) +
                           cost(&s->dist, s->dist.len, NDIST, dist_extra, 0);
        for (int i = 0; i < NLIT; i++) fixed_lit[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        memset(fixed_dist, 5, sizeof(fixed_dist));
        uint64_t fixed = 3 + cost(&s->lit, fixed_lit, NLIT, length_extra, 257) +
                         cost(&s->dist, fixed_dist, NDIST, dist_extra, 0);
        if (stored > dynamic || stored > fixed) {
            stored = UINT64_MAX;
            if (fixed <= dynamic) {
                struct tree lit, dist;
                for (int i = 0; i < NLIT; i++) lit.len[i] = fixed_lit[i];
                for (int i = 0; i < NDIST; i++) dist.len[i] = 5;
                assign_codes(&lit, NLIT);
                assign_codes(&dist, NDIST);
                put_bits(s, last | 1 << 1, 3);
                write_symbols(s, &lit, &dist);
            } else {
                put_bits(s, last | 2 << 1, 3);
                put_bits(s, (uint32_t)(nlit - 257), 5);
                put_bits(s, (uint32_t)(ndist - 1), 5);
                put_bits(s, (uint32_t)(ncode - 4), 4);
                for (int i = 0; i < ncode; i++) put_bits(s, s->codes.len[order[i]], 3);
                send_lengths(s, both, nlit + ndist, true);
                write_symbols(s, &s->lit, &s->dist);
            }
        }
    }
    if (stored != UINT64_MAX) {
        put_bits(s, last, 3);
        align(s);
        put_byte(s, raw & 255);
        put_byte(s, raw >> 8 & 255);
        put_byte(s, ~raw & 255);
        put_byte(s, ~raw >> 8 & 255);
        memcpy(s->out + s->out_len, s->text + s->block_start, (size_t)raw);
        s->out_len += (size_t)raw;
    }
    s->block_start += raw;
    s->nsym = 0;
    memset(s->lit.freq, 0, sizeof(s->lit.freq));
    memset(s->dist.freq, 0, sizeof(s->dist.freq));
}

/* --- Matching --------------------------------------------------------------------- */
static inline unsigned hash_at(const uint8_t *p)
{
    uint32_t v = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
    return v * 0x9E3779B1u >> (32 - HASH_BITS);
}

/* Position 0 doubles as "none": a match there is never used. */
static inline int insert(arc_deflate *s, int pos)
{
    unsigned h = hash_at(s->text + pos);
    int candidate = s->head[h];
    s->prev[pos & (WINDOW - 1)] = (uint16_t)candidate;
    s->head[h] = (uint16_t)pos;
    return candidate;
}

static int longest_match(arc_deflate *s, int candidate, int best, int available, int *distance)
{
    const struct level *l = &levels[s->level];
    const uint8_t *here = s->text + s->pos;
    int chain = best >= l->good ? l->chain / 4 : l->chain;
    int most = available < MAX_MATCH ? available : MAX_MATCH;
    int oldest = s->pos > MAX_DIST ? s->pos - MAX_DIST : 0;
    if (best >= most) return best;
    while (candidate > oldest && chain-- > 0) {
        const uint8_t *p = s->text + candidate;
        if (p[best] == here[best] && p[0] == here[0] && p[1] == here[1]) {
            int n = 2;
            while (n < most && p[n] == here[n]) n++;
            if (n > best) {
                best = n;
                *distance = s->pos - candidate;
                if (n >= l->nice || n >= most) break;
            }
        }
        candidate = s->prev[candidate & (WINDOW - 1)];
    }
    return best;
}

static void add_literal(arc_deflate *s, uint8_t c)
{
    s->sym_dist[s->nsym] = 0;
    s->sym_lit[s->nsym++] = c;
    s->lit.freq[c]++;
}
static void add_match(arc_deflate *s, int length, int distance)
{
    s->sym_dist[s->nsym] = (uint16_t)distance;
    s->sym_lit[s->nsym++] = (uint8_t)(length - MIN_MATCH);
    s->lit.freq[257 + length_code[length - MIN_MATCH]]++;
    s->dist.freq[code_of_distance(distance - 1)]++;
}

/* Encodes until the input runs low (false) or a block should be written (true). */
static bool encode(arc_deflate *s, bool finish)
{
    int lazy = levels[s->level].lazy;
    for (;;) {
        int available = s->end - s->pos;
        if (available < LOOKAHEAD && !finish) return false;
        if (!available) break;
        if (s->nsym >= SYMBOLS - 2) return true;
        if (s->level == 0) {
            int n = 65535 - (s->pos - s->block_start);
            if (!n) return true;
            s->pos += n < available ? n : available;
            continue;
        }
        int candidate = available >= MIN_MATCH ? insert(s, s->pos) : 0;
        int length = MIN_MATCH - 1, distance = 0;
        if (candidate && (s->prev_length < MIN_MATCH || s->prev_length <= lazy)) {
            length = longest_match(s, candidate, s->have_literal ? s->prev_length : MIN_MATCH - 1,
                                   available, &distance);
            /* A far three-byte match costs more than three literals. */
            if (!distance || (length == MIN_MATCH && distance > 4096)) length = MIN_MATCH - 1;
        }
        if (s->have_literal && s->prev_length >= MIN_MATCH && length <= s->prev_length) {
            /* The match at pos - 1 wins; it covers prev_length - 1 bytes from here. */
            add_match(s, s->prev_length, s->prev_distance);
            int stop = s->pos + s->prev_length - 1;
            while (++s->pos < stop)
                if (s->end - s->pos >= MIN_MATCH) insert(s, s->pos);
            s->have_literal = false;
            s->prev_length = MIN_MATCH - 1;
            continue;
        }
        if (s->have_literal) add_literal(s, s->text[s->pos - 1]);
        s->have_literal = true;
        s->prev_length = length;
        s->prev_distance = distance;
        s->pos++;
    }
    if (s->have_literal) {
        s->have_literal = false;
        if (s->prev_length >= MIN_MATCH) add_match(s, s->prev_length, s->prev_distance);
        else add_literal(s, s->text[s->pos - 1]);
    }
    return true;
}

static void slide(arc_deflate *s)
{
    memmove(s->text, s->text + WINDOW, (size_t)(s->end - WINDOW));
    s->pos -= WINDOW;
    s->end -= WINDOW;
    s->block_start -= WINDOW;
    for (int i = 0; i < 1 << HASH_BITS; i++)
        s->head[i] = s->head[i] > WINDOW ? (uint16_t)(s->head[i] - WINDOW) : 0;
    for (int i = 0; i < WINDOW; i++)
        s->prev[i] = s->prev[i] > WINDOW ? (uint16_t)(s->prev[i] - WINDOW) : 0;
}

static void write_header(arc_deflate *s)
{
    if (s->format == ARC_ZLIB) {
        put_byte(s, 0x78);
        put_byte(s, s->level < 5 ? 0x01 : s->level == 9 ? 0xDA : 0x9C);
    } else if (s->format == ARC_GZIP) {
        put_byte(s, 0x1F);
        put_byte(s, 0x8B);
        put_byte(s, 8);
        put_byte(s, s->name[0] ? 8 : 0);
        put32(s, s->mtime);
        put_byte(s, s->level == 9 ? 2 : s->level == 1 ? 4 : 0);
        put_byte(s, 3);                         /* Unix */
        if (s->name[0]) {
            size_t n = strlen(s->name) + 1;
            memcpy(s->out + s->out_len, s->name, n);
            s->out_len += n;
        }
    }
}

int arc_deflate_run(arc_deflate *s, const uint8_t **in, size_t *in_left, uint8_t **out,
                    size_t *out_left, bool finish)
{
    for (;;) {
        size_t n = s->out_len - s->out_pos;
        if (n > *out_left) n = *out_left;
        memcpy(*out, s->out + s->out_pos, n);
        *out += n;
        *out_left -= n;
        s->out_pos += n;
        if (s->out_pos < s->out_len) return ARC_OK;
        s->out_pos = s->out_len = 0;

        if (s->state == D_DONE) return ARC_END;
        if (s->state == D_HEADER) {
            write_header(s);
            s->state = D_DATA;
            continue;
        }
        if (s->state == D_TRAILER) {
            align(s);
            if (s->format == ARC_GZIP) {
                put32(s, s->check);
                put32(s, (uint32_t)s->total);
            } else if (s->format == ARC_ZLIB) {
                put32(s, __builtin_bswap32(s->check));
            }
            s->state = D_DONE;
            continue;
        }

        if (s->pos >= 2 * WINDOW - LOOKAHEAD) {
            if (s->level == 0 && s->pos > s->block_start) {
                flush_block(s, false);          /* stored blocks need their text */
                slide(s);
                continue;
            }
            slide(s);
        }
        size_t room = (size_t)(2 * WINDOW - s->end);
        n = *in_left < room ? *in_left : room;
        if (n) {
            memcpy(s->text + s->end, *in, n);
            if (s->format == ARC_GZIP) s->check = arc_crc32(s->check, *in, n);
            else if (s->format == ARC_ZLIB) s->check = arc_adler32(s->check, *in, n);
            s->total += n;
            s->end += (int)n;
            *in += n;
            *in_left -= n;
        }
        bool all = finish && !*in_left;
        if (encode(s, all)) {
            bool last = all && s->pos == s->end && !s->have_literal;
            flush_block(s, last);
            if (last) s->state = D_TRAILER;
        } else if (!*in_left) {
            return ARC_OK;
        }
    }
}

bool arc_compress(enum arc_format format, int level, const void *data, size_t size,
                  uint8_t **out, size_t *out_size)
{
    arc_deflate *s = arc_deflate_new(format, level);
    const uint8_t *in = data;
    size_t capacity = size / 2 + 1024, used = 0;
    uint8_t *buf = s ? malloc(capacity + 1) : NULL;
    int result = ARC_OK;
    while (buf) {
        uint8_t *to = buf + used;
        size_t room = capacity - used;
        result = arc_deflate_run(s, &in, &size, &to, &room, true);
        used = (size_t)(to - buf);
        if (result != ARC_OK) break;
        uint8_t *bigger = realloc(buf, capacity * 2 + 1);
        if (!bigger) break;
        buf = bigger;
        capacity *= 2;
    }
    arc_deflate_free(s);
    if (!buf || result != ARC_END) {
        free(buf);
        return false;
    }
    buf[used] = 0;
    *out = buf;
    *out_size = used;
    return true;
}
