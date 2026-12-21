/* DEFLATE compression: LZ77 with hash chains and lazy matching, dynamic
 * Huffman codes per block (fixed codes or stored bytes when those are
 * smaller). */
#include "internal.h"

#define WINDOW 32768
#define HASH_BITS 15
#define MIN_MATCH 3
#define MAX_MATCH 258
#define MAX_CHAIN 48
#define NICE_MATCH 96
#define BLOCK_SYMBOLS 32768

struct writer {
    uint8_t *out;
    size_t len, cap;
    uint32_t bits;
    int nbits;
    bool failed;
};

static void put_byte(struct writer *w, unsigned byte)
{
    if (w->len == w->cap) {
        size_t cap = w->cap ? w->cap * 2 : 4096;
        uint8_t *bigger = w->failed || cap < w->cap ? NULL : realloc(w->out, cap);
        if (!bigger) {
            w->failed = true;
            return;
        }
        w->out = bigger;
        w->cap = cap;
    }
    w->out[w->len++] = (uint8_t)byte;
}

static void put_bits(struct writer *w, uint32_t value, int n)      /* n <= 16 */
{
    w->bits |= value << w->nbits;
    w->nbits += n;
    while (w->nbits >= 8) {
        put_byte(w, w->bits & 255);
        w->bits >>= 8;
        w->nbits -= 8;
    }
}

static void flush_bits(struct writer *w)
{
    if (w->nbits) put_byte(w, w->bits & 255);
    w->bits = 0;
    w->nbits = 0;
}

/* --- Huffman code construction ------------------------------------------------ */
struct code { uint16_t code[288]; uint8_t len[288]; };

/* Code lengths for the frequencies, at most `limit` bits.  Lengths come from
 * the classic two-queue merge over the sorted leaves; codes that end up too
 * long are shortened and the Kraft sum is repaired by lengthening others. */
static void code_lengths(const uint32_t *freq, int n, int limit, uint8_t *len)
{
    uint16_t order[288];
    uint32_t weight[2 * 288];
    int16_t parent[2 * 288];
    int used = 0, count[40];
    memset(len, 0, (size_t)n);
    for (int i = 0; i < n; i++)
        if (freq[i]) order[used++] = (uint16_t)i;
    if (used == 0) return;
    if (used == 1) {
        len[order[0]] = 1;
        return;
    }
    for (int i = 1; i < used; i++) {            /* insertion sort: n is small */
        uint16_t v = order[i];
        int k = i;
        for (; k > 0 && freq[order[k - 1]] > freq[v]; k--) order[k] = order[k - 1];
        order[k] = v;
    }
    for (int i = 0; i < used; i++) weight[i] = freq[order[i]];
    /* leaves are 0..used-1, inner nodes follow in creation order, which is
     * also weight order, so both queues are read front to back */
    int leaf = 0, inner = used, nodes = used;
    while (nodes < 2 * used - 1) {
        int pick[2];
        for (int k = 0; k < 2; k++) {
            if (leaf < used && (inner >= nodes || weight[leaf] <= weight[inner])) pick[k] = leaf++;
            else pick[k] = inner++;
        }
        weight[nodes] = weight[pick[0]] + weight[pick[1]];
        parent[pick[0]] = parent[pick[1]] = (int16_t)nodes;
        nodes++;
    }
    memset(count, 0, sizeof(count));
    parent[nodes - 1] = -1;
    for (int i = 0; i < used; i++) {
        int depth = 0;
        for (int p = parent[i]; p >= 0; p = parent[p]) depth++;
        count[depth > limit ? limit : depth]++;
    }
    uint32_t total = 0;
    for (int l = 1; l <= limit; l++) total += (uint32_t)count[l] << (limit - l);
    while (total > 1u << limit) {
        count[limit]--;
        for (int l = limit - 1; l > 0; l--)
            if (count[l]) {
                count[l]--;
                count[l + 1] += 2;
                break;
            }
        total--;
    }
    /* the rarest symbols get the longest codes */
    int at = 0;
    for (int l = limit; l > 0; l--)
        for (int k = 0; k < count[l]; k++) len[order[at++]] = (uint8_t)l;
}

static void assign_codes(struct code *c, int n)
{
    unsigned next[17], count[17] = {0}, code = 0;
    for (int i = 0; i < n; i++) count[c->len[i]]++;
    count[0] = 0;
    for (int l = 1; l <= 15; l++) {
        code = (code + count[l - 1]) << 1;
        next[l] = code;
    }
    for (int i = 0; i < n; i++) {
        unsigned v = c->len[i] ? next[c->len[i]]++ : 0, rev = 0;
        for (int b = 0; b < c->len[i]; b++) rev |= ((v >> b) & 1) << (c->len[i] - 1 - b);
        c->code[i] = (uint16_t)rev;             /* stored reversed: written LSB first */
    }
}

/* --- symbols -------------------------------------------------------------------- */
static const uint16_t len_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35,
                                      43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
                                      4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t dist_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                       257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                       8193, 12289, 16385, 24577};
static const uint8_t dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
                                       9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static inline int len_symbol(int len)
{
    int s = 28;
    while (len_base[s] > len) s--;
    return s;
}
static inline int dist_symbol(int dist)
{
    int s = 29;
    while (dist_base[s] > dist) s--;
    return s;
}

struct block {
    uint16_t lit[BLOCK_SYMBOLS];        /* literal, or match length when dist != 0 */
    uint16_t dist[BLOCK_SYMBOLS];
    int n;
    uint32_t lfreq[288], dfreq[32];
};

static void write_symbols(struct writer *w, const struct block *b, const struct code *lc,
                          const struct code *dc)
{
    for (int i = 0; i < b->n; i++) {
        if (!b->dist[i]) {
            put_bits(w, lc->code[b->lit[i]], lc->len[b->lit[i]]);
            continue;
        }
        int ls = len_symbol(b->lit[i]), ds = dist_symbol(b->dist[i]);
        put_bits(w, lc->code[257 + ls], lc->len[257 + ls]);
        put_bits(w, (uint32_t)(b->lit[i] - len_base[ls]), len_extra[ls]);
        put_bits(w, dc->code[ds], dc->len[ds]);
        int extra = b->dist[i] - dist_base[ds];
        if (dist_extra[ds] > 8) {       /* put_bits takes 16 bits, keep it simple */
            put_bits(w, (uint32_t)extra & 255, 8);
            put_bits(w, (uint32_t)extra >> 8, dist_extra[ds] - 8);
        } else put_bits(w, (uint32_t)extra, dist_extra[ds]);
    }
    put_bits(w, lc->code[256], lc->len[256]);
}

static uint32_t symbols_cost(const struct block *b, const uint8_t *llen, const uint8_t *dlen)
{
    uint32_t bits = 0;
    for (int i = 0; i < 286; i++) bits += b->lfreq[i] * (llen[i] + (i >= 257 ? len_extra[i - 257] : 0u));
    for (int i = 0; i < 30; i++) bits += b->dfreq[i] * (uint32_t)(dlen[i] + dist_extra[i]);
    return bits;
}

/* Emits one block for the symbols in b, which stand for data[0..size). */
static void write_block(struct writer *w, struct block *b, const uint8_t *data, size_t size, bool last)
{
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    struct code lc, dc, cc;
    uint8_t fixed_l[288], fixed_d[32], lens[320], rle[320], rle_extra[320];
    uint32_t cfreq[19] = {0};
    int nrle = 0;

    b->lfreq[256]++;
    /* every tree needs two codes to be a valid prefix code for all decoders */
    if (!b->dfreq[0]) b->dfreq[0] = 1;
    if (!b->dfreq[1]) b->dfreq[1] = 1;
    code_lengths(b->lfreq, 286, 15, lc.len);
    code_lengths(b->dfreq, 30, 15, dc.len);
    int nlit = 286, ndist = 30;
    while (nlit > 257 && !lc.len[nlit - 1]) nlit--;
    while (ndist > 1 && !dc.len[ndist - 1]) ndist--;

    /* run-length code the two length lists as one sequence */
    memcpy(lens, lc.len, (size_t)nlit);
    memcpy(lens + nlit, dc.len, (size_t)ndist);
    for (int i = 0, total = nlit + ndist; i < total;) {
        int run = 1, v = lens[i];
        while (i + run < total && lens[i + run] == v) run++;
        i += run;
        while (run > 0) {
            if (v == 0 && run >= 3) {
                int n = run > 138 ? 138 : run;
                rle[nrle] = n > 10 ? 18 : 17;
                rle_extra[nrle++] = (uint8_t)(n > 10 ? n - 11 : n - 3);
                run -= n;
            } else if (v != 0 && run >= 4) {
                int n = run - 1 > 6 ? 6 : run - 1;
                rle[nrle] = (uint8_t)v, rle_extra[nrle++] = 0;
                rle[nrle] = 16, rle_extra[nrle++] = (uint8_t)(n - 3);
                run -= n + 1;
            } else {
                rle[nrle] = (uint8_t)v, rle_extra[nrle++] = 0;
                run--;
            }
        }
    }
    for (int i = 0; i < nrle; i++) cfreq[rle[i]]++;
    code_lengths(cfreq, 19, 7, cc.len);
    int ncode = 19;
    while (ncode > 4 && !cc.len[order[ncode - 1]]) ncode--;

    uint32_t dynamic = 3 + 14 + (uint32_t)ncode * 3 + symbols_cost(b, lc.len, dc.len);
    for (int i = 0; i < nrle; i++)
        dynamic += cc.len[rle[i]] + (rle[i] == 16 ? 2u : rle[i] == 17 ? 3u : rle[i] == 18 ? 7u : 0u);
    memset(fixed_l, 8, 144);
    memset(fixed_l + 144, 9, 112);
    memset(fixed_l + 256, 7, 24);
    memset(fixed_l + 280, 8, 8);
    memset(fixed_d, 5, 32);
    uint32_t fixed = 3 + symbols_cost(b, fixed_l, fixed_d);
    uint32_t stored = (uint32_t)(size + 5 * (size / 65535 + 1)) * 8 + 8;

    if (stored <= fixed && stored <= dynamic) {
        /* incompressible: copy, in pieces of at most 65535 bytes */
        for (size_t off = 0; off < size || (!size && !off); ) {
            size_t n = size - off > 65535 ? 65535 : size - off;
            put_bits(w, last && off + n == size, 3);
            flush_bits(w);
            put_byte(w, n & 255), put_byte(w, n >> 8);
            put_byte(w, ~n & 255), put_byte(w, (~n >> 8) & 255);
            for (size_t i = 0; i < n; i++) put_byte(w, data[off + i]);
            off += n;
            if (!size) break;
        }
        return;
    }
    if (fixed <= dynamic) {
        memcpy(lc.len, fixed_l, 288);
        memcpy(dc.len, fixed_d, 30);
        assign_codes(&lc, 288);
        assign_codes(&dc, 30);
        put_bits(w, (last ? 1u : 0u) | 1u << 1, 3);
        write_symbols(w, b, &lc, &dc);
        return;
    }
    assign_codes(&lc, 286);
    assign_codes(&dc, 30);
    assign_codes(&cc, 19);
    put_bits(w, (last ? 1u : 0u) | 2u << 1, 3);
    put_bits(w, (uint32_t)(nlit - 257), 5);
    put_bits(w, (uint32_t)(ndist - 1), 5);
    put_bits(w, (uint32_t)(ncode - 4), 4);
    for (int i = 0; i < ncode; i++) put_bits(w, cc.len[order[i]], 3);
    for (int i = 0; i < nrle; i++) {
        put_bits(w, cc.code[rle[i]], cc.len[rle[i]]);
        if (rle[i] == 16) put_bits(w, rle_extra[i], 2);
        else if (rle[i] == 17) put_bits(w, rle_extra[i], 3);
        else if (rle[i] == 18) put_bits(w, rle_extra[i], 7);
    }
    write_symbols(w, b, &lc, &dc);
}

/* --- matching -------------------------------------------------------------------- */
struct matcher {
    const uint8_t *data;
    size_t size;
    uint32_t head[1 << HASH_BITS];      /* position + 1 of the latest occurrence */
    uint32_t prev[WINDOW];              /* the one before, by position & (WINDOW - 1) */
};

static inline uint32_t hash3(const uint8_t *p)
{
    return ((uint32_t)(p[0] | p[1] << 8 | p[2] << 16) * 0x9e3779b1u) >> (32 - HASH_BITS);
}

static inline void insert(struct matcher *m, size_t pos)
{
    if (pos + MIN_MATCH > m->size) return;
    uint32_t h = hash3(m->data + pos);
    m->prev[pos & (WINDOW - 1)] = m->head[h];
    m->head[h] = (uint32_t)pos + 1;
}

/* Longest match for pos among the chained candidates; pos is not inserted yet. */
static int find_match(const struct matcher *m, size_t pos, int best, int *dist)
{
    const uint8_t *data = m->data, *cur = data + pos;
    int limit = (int)GFX_MIN((size_t)MAX_MATCH, m->size - pos), chain = MAX_CHAIN;
    if (limit < MIN_MATCH || limit <= best) return 0;
    for (uint32_t c = m->head[hash3(cur)]; c && chain-- > 0; c = m->prev[(c - 1) & (WINDOW - 1)]) {
        size_t cand = c - 1;
        if (cand >= pos || pos - cand > WINDOW - 262) break;    /* chain left the window */
        const uint8_t *p = data + cand;
        if (best >= MIN_MATCH && p[best] != cur[best]) continue;
        int len = 0;
        while (len + 8 <= limit) {              /* eight bytes at a time (little endian) */
            uint64_t a, b;
            memcpy(&a, p + len, 8);
            memcpy(&b, cur + len, 8);
            if (a != b) {
                len += __builtin_ctzll(a ^ b) >> 3;
                goto compared;
            }
            len += 8;
        }
        while (len < limit && p[len] == cur[len]) len++;
    compared:
        if (len > best) {
            best = len;
            *dist = (int)(pos - cand);
            if (len >= NICE_MATCH || len == limit) break;
        }
    }
    return best >= MIN_MATCH ? best : 0;
}

static void emit(struct block *b, int lit, int dist)
{
    b->lit[b->n] = (uint16_t)lit;
    b->dist[b->n++] = (uint16_t)dist;
    if (dist) b->lfreq[257 + len_symbol(lit)]++, b->dfreq[dist_symbol(dist)]++;
    else b->lfreq[lit]++;
}

void *gfx_deflate(const void *data, size_t size, size_t *out_size)
{
    struct writer w;
    struct matcher *m = malloc(sizeof(*m));
    struct block *b = malloc(sizeof(*b));
    memset(&w, 0, sizeof(w));
    if (!m || !b || (!data && size) || size > 0xfffffff0u) {
        free(m);
        free(b);
        return NULL;
    }
    memset(m->head, 0, sizeof(m->head));
    memset(m->prev, 0, sizeof(m->prev));
    m->data = data;
    m->size = size;
    size_t pos = 0, block_start = 0;
    b->n = 0;
    memset(b->lfreq, 0, sizeof(b->lfreq));
    memset(b->dfreq, 0, sizeof(b->dfreq));
    while (pos < size) {
        int dist = 0, len = find_match(m, pos, MIN_MATCH - 1, &dist);
        if (len) {
            /* lazy: a longer match one byte later beats this one */
            int dist2 = 0, len2 = 0;
            insert(m, pos);
            if (len < NICE_MATCH && pos + 1 < size) len2 = find_match(m, pos + 1, len, &dist2);
            if (len2 > len) {
                emit(b, m->data[pos], 0);
                pos++;
            } else {
                /* very distant short matches cost more than three literals */
                if (len == MIN_MATCH && dist > 4096) emit(b, m->data[pos], 0), pos++;
                else {
                    emit(b, len, dist);
                    for (int i = 1; i < len; i++) insert(m, pos + (size_t)i);
                    pos += (size_t)len;
                }
            }
        } else {
            insert(m, pos);
            emit(b, m->data[pos], 0);
            pos++;
        }
        if (b->n >= BLOCK_SYMBOLS - 1) {
            write_block(&w, b, m->data + block_start, pos - block_start, pos >= size);
            block_start = pos;
            b->n = 0;
            memset(b->lfreq, 0, sizeof(b->lfreq));
            memset(b->dfreq, 0, sizeof(b->dfreq));
            if (pos >= size) goto done;
        }
    }
    write_block(&w, b, m->data + block_start, pos - block_start, true);
done:
    flush_bits(&w);
    free(m);
    free(b);
    if (w.failed) {
        free(w.out);
        return NULL;
    }
    if (out_size) *out_size = w.len;
    return w.out;
}
