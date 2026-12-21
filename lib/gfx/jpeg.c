/* JPEG decoder: baseline and progressive Huffman, 8 bits, grey / YCbCr / RGB
 * / CMYK, any sampling factors, restart markers, EXIF orientation.
 *
 * The file is untrusted: lengths and table indices are checked, coefficient
 * arithmetic wraps instead of overflowing, and the work spent on scans is
 * bounded so that a small file cannot keep the decoder busy for long. */
#include "internal.h"

static const uint8_t zigzag[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

struct huff {
    bool defined;
    uint8_t fast_len[512], fast_sym[512];       /* by the next 9 bits */
    uint32_t maxcode[18];                       /* left aligned to 16 bits */
    int delta[17];
    uint8_t values[256];
};

struct component {
    int id, h, v, tq, td, ta;
    int bw, bh;                 /* blocks per row / column, whole MCUs */
    int nbw, nbh;               /* blocks that hold real pixels */
    int pred;
    int16_t *coef;              /* progressive: all blocks */
    uint8_t *plane;             /* bw * 8 by bh * 8 samples */
};

struct jpeg {
    const uint8_t *data;
    size_t size, pos;
    int w, h, ncomp, hmax, vmax, mcux, mcuy;
    bool progressive, have_frame;
    struct component comp[4];
    uint16_t qt[4][64];
    bool qt_defined[4];
    struct huff dc[4], ac[4];
    int restart;
    int adobe;                  /* transform from APP14, -1 without it */
    int orientation;
    /* entropy decoder */
    uint32_t bits;
    int nbits, dry;             /* dry: zero bytes fed after the data ended */
    bool stopped;               /* at a marker */
    int eobrun;
    int64_t budget;             /* blocks that scans may still visit */
};

/* --- bits ---------------------------------------------------------------------- */
static void fill(struct jpeg *j)
{
    while (j->nbits <= 24) {
        uint32_t byte = 0;
        if (!j->stopped && j->pos < j->size) {
            byte = j->data[j->pos];
            if (byte == 0xff) {
                unsigned next = j->pos + 1 < j->size ? j->data[j->pos + 1] : 0xd9;
                if (next == 0) j->pos += 2;             /* stuffed zero */
                else j->stopped = true, byte = 0;       /* a marker ends the data */
            } else j->pos++;
        } else j->stopped = true;
        if (j->stopped) j->dry++;
        j->bits |= byte << (24 - j->nbits);
        j->nbits += 8;
    }
}

static inline int get_bits(struct jpeg *j, int n)
{
    if (!n) return 0;
    if (j->nbits < n) fill(j);
    int v = (int)(j->bits >> (32 - n));
    j->bits <<= n;
    j->nbits -= n;
    return v;
}

/* n bits as a signed value in the JPEG "extend" coding */
static inline int receive(struct jpeg *j, int n)
{
    if (!n) return 0;
    int v = get_bits(j, n);
    return v < 1 << (n - 1) ? v - (1 << n) + 1 : v;
}

static bool huff_build(struct huff *h, const uint8_t counts[16], const uint8_t *values, int n)
{
    uint8_t sizes[256];
    int k = 0;
    unsigned code = 0;
    memset(h, 0, sizeof(*h));
    memcpy(h->values, values, (size_t)n);
    for (int len = 1; len <= 16; len++)
        for (int i = 0; i < counts[len - 1]; i++) sizes[k++] = (uint8_t)len;
    k = 0;
    for (int len = 1; len <= 16; len++) {
        h->delta[len] = k - (int)code;
        for (; k < n && sizes[k] == len; k++, code++) {
            if (code >= 1u << len) return false;        /* more codes than fit */
            if (len <= 9)
                for (unsigned f = code << (9 - len), e = f + (1u << (9 - len)); f < e; f++)
                    h->fast_len[f] = (uint8_t)len, h->fast_sym[f] = values[k];
        }
        h->maxcode[len] = code << (16 - len);
        code <<= 1;
    }
    h->maxcode[17] = 0xffffffffu;
    h->defined = true;
    return true;
}

static int huff_decode(struct jpeg *j, const struct huff *h)
{
    if (j->nbits < 16) fill(j);
    unsigned look = j->bits >> 23;
    int len = h->fast_len[look];
    if (len) {
        j->bits <<= len;
        j->nbits -= len;
        return h->fast_sym[look];
    }
    uint32_t top = j->bits >> 16;
    for (len = 10; len <= 16 && top >= h->maxcode[len]; len++) {}
    if (len > 16) return -1;
    int index = (int)(j->bits >> (32 - len)) + h->delta[len];
    j->bits <<= len;
    j->nbits -= len;
    return h->values[index & 255];
}

/* --- inverse DCT ------------------------------------------------------------------ */
/* The usual 13-bit fixed point factorisation (Loeffler, Ligtenberg, Moschytz).
 * All arithmetic is unsigned so that absurd coefficients wrap around instead
 * of being undefined; valid data never comes near the limits. */
typedef uint32_t u32;
#define FIX(x) ((u32)(int32_t)((x) * 8192 + ((x) < 0 ? -0.5 : 0.5)))
#define SAR(x, n) ((u32)((int32_t)(x) >> (n)))

static inline void idct_1d(u32 s0, u32 s1, u32 s2, u32 s3, u32 s4, u32 s5, u32 s6, u32 s7, u32 out[8])
{
    u32 z1 = (s2 + s6) * FIX(0.541196100);
    u32 t2 = z1 + s6 * FIX(-1.847759065), t3 = z1 + s2 * FIX(0.765366865);
    u32 t0 = (s0 + s4) << 13, t1 = (s0 - s4) << 13;
    u32 e0 = t0 + t3, e3 = t0 - t3, e1 = t1 + t2, e2 = t1 - t2;
    u32 a = s7 + s1, b = s5 + s3, c = s7 + s3, d = s5 + s1, z5 = (c + d) * FIX(1.175875602);
    u32 o0 = s7 * FIX(0.298631336), o1 = s5 * FIX(2.053119869);
    u32 o2 = s3 * FIX(3.072711026), o3 = s1 * FIX(1.501321110);
    a *= FIX(-0.899976223), b *= FIX(-2.562915447);
    c = c * FIX(-1.961570560) + z5, d = d * FIX(-0.390180644) + z5;
    o0 += a + c, o1 += b + d, o2 += b + c, o3 += a + d;
    out[0] = e0 + o3, out[7] = e0 - o3;
    out[1] = e1 + o2, out[6] = e1 - o2;
    out[2] = e2 + o1, out[5] = e2 - o1;
    out[3] = e3 + o0, out[4] = e3 - o0;
}

static inline uint8_t clamp8(int32_t v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

static void idct_block(const int16_t *coef, const uint16_t *q, uint8_t *out, int stride)
{
    u32 ws[64], t[8];
    for (int i = 0; i < 8; i++) {
        const int16_t *c = coef + i;
        const uint16_t *k = q + i;
#define C(n) ((u32)(int32_t)c[n * 8] * k[n * 8])
        if (!(c[8] | c[16] | c[24] | c[32] | c[40] | c[48] | c[56])) {
            u32 dc = C(0) << 2;                 /* constant column */
            for (int r = 0; r < 8; r++) ws[r * 8 + i] = dc;
            continue;
        }
        idct_1d(C(0), C(1), C(2), C(3), C(4), C(5), C(6), C(7), t);
#undef C
        for (int r = 0; r < 8; r++) ws[r * 8 + i] = SAR(t[r] + (1u << 10), 11);
    }
    for (int r = 0; r < 8; r++) {
        const u32 *w = ws + r * 8;
        idct_1d(w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], t);
        /* descale by 13 + 2 + 3 bits and move the range from -128.. to 0.. */
        for (int i = 0; i < 8; i++)
            out[i] = clamp8((int32_t)(t[i] + (1u << 17) + (128u << 18)) >> 18);
        out += stride;
    }
}

/* --- entropy coded blocks ------------------------------------------------------------ */
static inline int16_t to_coef(int v) { return (int16_t)GFX_CLAMP(v, -32768, 32767); }

static bool block_baseline(struct jpeg *j, struct component *c, int16_t *b)
{
    const struct huff *dc = &j->dc[c->td], *ac = &j->ac[c->ta];
    int t = huff_decode(j, dc);
    if (t < 0 || t > 15) return false;
    c->pred = (int16_t)(c->pred + receive(j, t));
    b[0] = (int16_t)c->pred;
    for (int k = 1; k < 64;) {
        int rs = huff_decode(j, ac);
        if (rs < 0) return false;
        int r = rs >> 4, s = rs & 15;
        if (!s) {
            if (r != 15) break;
            k += 16;
            continue;
        }
        k += r;
        if (k > 63) return false;
        b[zigzag[k++]] = to_coef(receive(j, s));
    }
    return true;
}

struct scan { int ss, se, ah, al; };

static bool block_dc(struct jpeg *j, struct component *c, int16_t *b, const struct scan *s)
{
    if (s->ah) {
        if (get_bits(j, 1)) b[0] = (int16_t)(b[0] | 1 << s->al);
        return true;
    }
    int t = huff_decode(j, &j->dc[c->td]);
    if (t < 0 || t > 15) return false;
    c->pred = (int16_t)(c->pred + receive(j, t));
    b[0] = (int16_t)((unsigned)c->pred << s->al);
    return true;
}

static bool block_ac(struct jpeg *j, struct component *c, int16_t *b, const struct scan *s)
{
    const struct huff *ac = &j->ac[c->ta];
    if (!s->ah) {
        if (j->eobrun) {
            j->eobrun--;
            return true;
        }
        for (int k = s->ss; k <= s->se;) {
            int rs = huff_decode(j, ac);
            if (rs < 0) return false;
            int r = rs >> 4, n = rs & 15;
            if (!n) {
                if (r < 15) {
                    j->eobrun = (1 << r) - 1 + get_bits(j, r);
                    break;
                }
                k += 16;
                continue;
            }
            k += r;
            if (k > 63) return false;
            b[zigzag[k++]] = (int16_t)((unsigned)receive(j, n) << s->al);
        }
        return true;
    }
    /* Refinement: one more bit for coefficients that are already non-zero,
     * and new coefficients of magnitude one, counted in zero-history slots. */
    int bit = 1 << s->al, k = s->ss;
    if (!j->eobrun) {
        while (k <= s->se) {
            int rs = huff_decode(j, ac), value = 0;
            if (rs < 0) return false;
            int r = rs >> 4, n = rs & 15;
            if (!n) {
                if (r < 15) {
                    j->eobrun = (1 << r) + get_bits(j, r);      /* includes this block */
                    break;
                }
            } else {
                if (n != 1) return false;
                value = get_bits(j, 1) ? bit : -bit;
            }
            for (; k <= s->se; k++) {
                int16_t *p = &b[zigzag[k]];
                if (*p) {
                    if (get_bits(j, 1) && !(*p & bit)) *p = (int16_t)(*p + (*p > 0 ? bit : -bit));
                } else if (r-- == 0) {
                    if (value) *p = (int16_t)value;
                    k++;
                    break;
                }
            }
        }
    }
    if (j->eobrun) {
        j->eobrun--;
        for (; k <= s->se; k++) {
            int16_t *p = &b[zigzag[k]];
            if (*p && get_bits(j, 1) && !(*p & bit)) *p = (int16_t)(*p + (*p > 0 ? bit : -bit));
        }
    }
    return true;
}

/* Restart marker: byte align, expect RSTn, reset the predictions. */
static void restart(struct jpeg *j)
{
    j->bits = 0;
    j->nbits = 0;
    j->eobrun = 0;
    for (int i = 0; i < j->ncomp; i++) j->comp[i].pred = 0;
    /* the reader stops in front of a marker; skip fill bytes before it */
    while (j->pos + 1 < j->size && j->data[j->pos] == 0xff && j->data[j->pos + 1] == 0xff) j->pos++;
    if (j->pos + 1 < j->size && j->data[j->pos] == 0xff && (j->data[j->pos + 1] & 0xf8) == 0xd0) {
        j->pos += 2;
        j->stopped = false;
        j->dry = 0;
    }
}

static bool decode_scan(struct jpeg *j, struct component **list, int n, const struct scan *s)
{
    int16_t tmp[64];
    j->bits = 0;
    j->nbits = 0;
    j->dry = 0;
    j->stopped = false;
    j->eobrun = 0;
    for (int i = 0; i < n; i++) list[i]->pred = 0;
    int mw = n == 1 ? list[0]->nbw : j->mcux, mh = n == 1 ? list[0]->nbh : j->mcuy;
    int count = 0;
    for (int my = 0; my < mh; my++)
        for (int mx = 0; mx < mw; mx++) {
            if (j->restart && count && count % j->restart == 0) restart(j);
            count++;
            for (int i = 0; i < n; i++) {
                struct component *c = list[i];
                int bh = n == 1 ? 1 : c->h, bv = n == 1 ? 1 : c->v;
                for (int v = 0; v < bv; v++)
                    for (int h = 0; h < bh; h++) {
                        int bx = n == 1 ? mx : mx * c->h + h, by = n == 1 ? my : my * c->v + v;
                        bool ok;
                        if (j->budget-- <= 0) return false;
                        if (j->progressive) {
                            int16_t *b = c->coef + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64;
                            ok = s->ss == 0 ? block_dc(j, c, b, s) : block_ac(j, c, b, s);
                        } else {
                            memset(tmp, 0, sizeof(tmp));
                            ok = block_baseline(j, c, tmp);
                            idct_block(tmp, j->qt[c->tq],
                                       c->plane + ((size_t)by * 8 * (size_t)c->bw + (size_t)bx) * 8,
                                       c->bw * 8);
                        }
                        /* damaged data: keep what was decoded so far */
                        if (!ok || j->dry > 16) return true;
                    }
            }
        }
    return true;
}

/* --- markers ---------------------------------------------------------------------------- */
static inline unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }

static void parse_exif(struct jpeg *j, const uint8_t *p, size_t n)
{
    if (n < 14 || memcmp(p, "Exif\0\0", 6)) return;
    p += 6, n -= 6;
    bool le = p[0] == 'I' && p[1] == 'I';
    if (!le && !(p[0] == 'M' && p[1] == 'M')) return;
#define R16(o) (le ? (unsigned)(p[o] | p[(o) + 1] << 8) : be16(p + (o)))
#define R32(o) (le ? R16(o) | (uint32_t)R16((o) + 2) << 16 : (uint32_t)R16(o) << 16 | R16((o) + 2))
    if (R16(2) != 42) return;
    size_t ifd = R32(4);
    if (ifd > n - 2 || ifd < 8) return;
    unsigned entries = R16(ifd);
    for (unsigned i = 0; i < entries && ifd + 2 + (size_t)(i + 1) * 12 <= n; i++) {
        size_t e = ifd + 2 + (size_t)i * 12;
        if (R16(e) == 0x0112 && R16(e + 2) == 3) {
            unsigned v = R16(e + 8);
            if (v >= 1 && v <= 8) j->orientation = (int)v;
            return;
        }
    }
#undef R16
#undef R32
}

static const char *parse_frame(struct jpeg *j, const uint8_t *p, size_t n, bool progressive)
{
    if (j->have_frame) return "JPEG with several frames";
    if (n < 6 || p[0] != 8) return "unsupported JPEG precision";
    j->h = (int)be16(p + 1), j->w = (int)be16(p + 3);
    j->ncomp = p[5];
    if ((j->ncomp != 1 && j->ncomp != 3 && j->ncomp != 4) || n < 6 + (size_t)j->ncomp * 3)
        return "unsupported JPEG components";
    for (int i = 0; i < j->ncomp; i++) {
        struct component *c = &j->comp[i];
        c->id = p[6 + i * 3];
        c->h = p[7 + i * 3] >> 4, c->v = p[7 + i * 3] & 15;
        c->tq = p[8 + i * 3];
        if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4 || c->tq > 3) return "bad JPEG frame";
        j->hmax = GFX_MAX(j->hmax, c->h), j->vmax = GFX_MAX(j->vmax, c->v);
    }
    /* every block costs at least a bit or two of entropy coded data */
    if (!gfx_image_size_ok(j->w, j->h, j->size, 600)) return gfx_error_text;
    j->mcux = (j->w + j->hmax * 8 - 1) / (j->hmax * 8);
    j->mcuy = (j->h + j->vmax * 8 - 1) / (j->vmax * 8);
    int64_t blocks = 0;
    for (int i = 0; i < j->ncomp; i++) {
        struct component *c = &j->comp[i];
        c->bw = j->mcux * c->h, c->bh = j->mcuy * c->v;
        c->nbw = ((j->w * c->h + j->hmax - 1) / j->hmax + 7) / 8;
        c->nbh = ((j->h * c->v + j->vmax - 1) / j->vmax + 7) / 8;
        size_t nblocks = (size_t)c->bw * (size_t)c->bh;
        blocks += (int64_t)nblocks;
        if (!(c->plane = malloc(nblocks * 64))) return "out of memory";
        memset(c->plane, 128, nblocks * 64);
        if (progressive) {
            if (!(c->coef = malloc(nblocks * 64 * sizeof(int16_t)))) return "out of memory";
            memset(c->coef, 0, nblocks * 64 * sizeof(int16_t));
        }
    }
    j->budget = blocks * 40 + 1024;
    j->progressive = progressive;
    j->have_frame = true;
    return NULL;
}

static const char *parse_tables(struct jpeg *j, unsigned marker, const uint8_t *p, size_t n)
{
    if (marker == 0xdb) {                       /* quantisation */
        while (n >= 1) {
            int wide = p[0] >> 4, id = p[0] & 15;
            size_t need = 1 + (wide ? 128 : 64);
            if (id > 3 || wide > 1 || n < need) return "bad JPEG quantisation table";
            for (int i = 0; i < 64; i++)
                j->qt[id][zigzag[i]] = (uint16_t)(wide ? be16(p + 1 + i * 2) : p[1 + i]);
            j->qt_defined[id] = true;
            p += need, n -= need;
        }
    } else if (marker == 0xc4) {                /* Huffman */
        while (n >= 17) {
            int cls = p[0] >> 4, id = p[0] & 15, total = 0;
            for (int i = 0; i < 16; i++) total += p[1 + i];
            if (cls > 1 || id > 3 || total > 256 || n < 17 + (size_t)total) return "bad JPEG Huffman table";
            if (!huff_build(cls ? &j->ac[id] : &j->dc[id], p + 1, p + 17, total))
                return "bad JPEG Huffman table";
            p += 17 + total, n -= 17 + (size_t)total;
        }
    } else if (marker == 0xdd && n >= 2) j->restart = (int)be16(p);
    return NULL;
}

static const char *parse_scan(struct jpeg *j, const uint8_t *p, size_t n)
{
    struct component *list[4];
    struct scan s;
    if (!j->have_frame) return "JPEG scan without frame";
    int ns = n ? p[0] : 0;
    if (ns < 1 || ns > j->ncomp || n < 4 + (size_t)ns * 2) return "bad JPEG scan";
    for (int i = 0; i < ns; i++) {
        struct component *c = NULL;
        for (int k = 0; k < j->ncomp; k++)
            if (j->comp[k].id == p[1 + i * 2]) c = &j->comp[k];
        for (int k = 0; k < i; k++)
            if (list[k] == c) c = NULL;
        if (!c) return "bad JPEG scan";
        c->td = p[2 + i * 2] >> 4, c->ta = p[2 + i * 2] & 15;
        if (c->td > 3 || c->ta > 3) return "bad JPEG scan";
        list[i] = c;
    }
    s.ss = p[1 + ns * 2], s.se = p[2 + ns * 2];
    s.ah = p[3 + ns * 2] >> 4, s.al = p[3 + ns * 2] & 15;
    if (j->progressive) {
        if (s.ss > s.se || s.se > 63 || s.ah > 13 || s.al > 13 || (s.ss == 0 && s.se != 0)
            || (s.ss > 0 && ns != 1))
            return "bad JPEG scan";
    } else s.ss = 0, s.se = 63, s.ah = s.al = 0;
    for (int i = 0; i < ns; i++) {
        bool need_dc = !j->progressive || (s.ss == 0 && !s.ah), need_ac = !j->progressive || s.ss > 0;
        if ((need_dc && !j->dc[list[i]->td].defined) || (need_ac && !j->ac[list[i]->ta].defined))
            return "JPEG scan without Huffman table";
        if (!j->progressive && !j->qt_defined[list[i]->tq]) return "JPEG without quantisation table";
    }
    return decode_scan(j, list, ns, &s) ? NULL : "JPEG with too many scans";
}

/* --- output ------------------------------------------------------------------------------ */
/* One row of a component at full resolution: linear interpolation in both
 * directions with sample centres aligned the way JFIF defines them. */
static const uint8_t *component_row(const struct jpeg *j, const struct component *c, int y,
                                    uint8_t *buf)
{
    int pw = c->bw * 8, w = j->w;
    int cw = (j->w * c->h + j->hmax - 1) / j->hmax, ch = (j->h * c->v + j->vmax - 1) / j->vmax;
    if (c->h == j->hmax && c->v == j->vmax) return c->plane + (size_t)y * (size_t)pw;
    /* source position in 1/256 samples: (y + 0.5) * v / vmax - 0.5 */
    int sy = ((2 * y + 1) * c->v * 128) / j->vmax - 128;
    sy = GFX_CLAMP(sy, 0, (ch - 1) * 256);
    int y0 = sy >> 8, fy = sy & 255, y1 = GFX_MIN(y0 + 1, ch - 1);
    const uint8_t *r0 = c->plane + (size_t)y0 * (size_t)pw, *r1 = c->plane + (size_t)y1 * (size_t)pw;
    /* exact for the usual factors; thirds need the division per pixel */
    bool exact = c->h * 256 % j->hmax == 0;
    int step = c->h * 256 / j->hmax, sx = step / 2 - 128, limit = (cw - 1) * 256;
    for (int x = 0; x < w; x++, sx += step) {
        if (!exact) sx = ((2 * x + 1) * c->h * 128) / j->hmax - 128;
        int cx = sx < 0 ? 0 : sx > limit ? limit : sx;
        int x0 = cx >> 8, fx = cx & 255, x1 = x0 + 1 < cw ? x0 + 1 : x0;
        int top = r0[x0] * (256 - fx) + r0[x1] * fx, bottom = r1[x0] * (256 - fx) + r1[x1] * fx;
        buf[x] = (uint8_t)((top * (256 - fy) + bottom * fy + 32768) >> 16);
    }
    return buf;
}

static gfx_surface *output(struct jpeg *j)
{
    gfx_surface *s = gfx_surface_create(j->w, j->h);
    uint8_t *rows = malloc((size_t)j->w * 4);
    if (!s || !rows) {
        gfx_surface_destroy(s);
        free(rows);
        return gfx_fail("out of memory");
    }
    if (j->progressive)
        for (int i = 0; i < j->ncomp; i++) {
            struct component *c = &j->comp[i];
            if (!j->qt_defined[c->tq]) continue;
            for (int by = 0; by < c->bh; by++)
                for (int bx = 0; bx < c->bw; bx++)
                    idct_block(c->coef + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64, j->qt[c->tq],
                               c->plane + ((size_t)by * 8 * (size_t)c->bw + (size_t)bx) * 8, c->bw * 8);
        }
    /* 3 components are YCbCr unless Adobe says RGB; 4 are (Y)CCK, inverted */
    bool ycc = j->ncomp == 3 ? j->adobe != 0 : j->ncomp == 4 && j->adobe == 2;
    for (int y = 0; y < j->h; y++) {
        const uint8_t *p[4] = {NULL, NULL, NULL, NULL};
        uint32_t *dst = s->pixels + (size_t)y * (size_t)s->stride;
        for (int i = 0; i < j->ncomp; i++)
            p[i] = component_row(j, &j->comp[i], y, rows + (size_t)i * (size_t)j->w);
        for (int x = 0; x < j->w; x++) {
            int r, g, b;
            if (j->ncomp == 1) r = g = b = p[0][x];
            else if (ycc) {
                int yy = p[0][x] << 16, cb = p[1][x] - 128, cr = p[2][x] - 128;
                r = (yy + 91881 * cr + 32768) >> 16;
                g = (yy - 22554 * cb - 46802 * cr + 32768) >> 16;
                b = (yy + 116130 * cb + 32768) >> 16;
                r = GFX_CLAMP(r, 0, 255), g = GFX_CLAMP(g, 0, 255), b = GFX_CLAMP(b, 0, 255);
            } else r = p[0][x], g = p[1][x], b = p[2][x];
            if (j->ncomp == 4) {
                unsigned k = p[3][x];
                if (ycc) r = 255 - r, g = 255 - g, b = 255 - b;
                r = (int)gfx_div255((unsigned)r * k), g = (int)gfx_div255((unsigned)g * k);
                b = (int)gfx_div255((unsigned)b * k);
            }
            dst[x] = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
        }
    }
    free(rows);
    s->opaque = true;
    return s;
}

/* EXIF orientations 2..8: mirror and/or rotate into a new surface. */
static gfx_surface *orient(gfx_surface *s, int o)
{
    if (o < 2 || o > 8) return s;
    bool swap = o >= 5;
    int w = s->width, h = s->height;
    gfx_surface *d = gfx_surface_create(swap ? h : w, swap ? w : h);
    if (!d) return s;                           /* better unrotated than nothing */
    for (int y = 0; y < d->height; y++)
        for (int x = 0; x < d->width; x++) {
            int sx, sy;
            switch (o) {
            case 2: sx = w - 1 - x, sy = y; break;
            case 3: sx = w - 1 - x, sy = h - 1 - y; break;
            case 4: sx = x, sy = h - 1 - y; break;
            case 5: sx = y, sy = x; break;
            case 6: sx = y, sy = h - 1 - x; break;
            case 7: sx = w - 1 - y, sy = h - 1 - x; break;
            default: sx = w - 1 - y, sy = x; break;
            }
            d->pixels[(size_t)y * (size_t)d->stride + x] = s->pixels[(size_t)sy * (size_t)s->stride + sx];
        }
    d->opaque = s->opaque;
    gfx_surface_destroy(s);
    return d;
}

/* Walks the markers; with `info` it stops at the frame header. */
static const char *parse(struct jpeg *j, bool info)
{
    int scans = 0;
    j->pos = 2;
    j->adobe = -1;
    j->orientation = 1;
    while (j->pos + 4 <= j->size) {
        if (j->data[j->pos] != 0xff) {          /* garbage or entropy data: find a marker */
            j->pos++;
            continue;
        }
        unsigned marker = j->data[j->pos + 1];
        if (marker == 0xff) { j->pos++; continue; }
        j->pos += 2;
        if (marker == 0xd9) break;
        if (marker == 0 || marker == 1 || (marker >= 0xd0 && marker <= 0xd8)) continue;
        size_t len = be16(j->data + j->pos);
        if (len < 2 || len > j->size - j->pos) {
            if (j->have_frame) break;           /* show what was decoded */
            return "truncated JPEG";
        }
        const uint8_t *body = j->data + j->pos + 2;
        size_t n = len - 2;
        const char *err = NULL;
        j->pos += len;
        if (marker == 0xc0 || marker == 0xc1 || marker == 0xc2) {
            if (info) {
                if (n < 6) return "truncated JPEG";
                j->h = (int)be16(body + 1), j->w = (int)be16(body + 3);
                j->have_frame = true;
                return NULL;                    /* EXIF, if any, came first */
            }
            err = parse_frame(j, body, n, marker == 0xc2);
        } else if (marker == 0xe1) parse_exif(j, body, n);
        else if (info) continue;
        else if (marker == 0xdb || marker == 0xc4 || marker == 0xdd) err = parse_tables(j, marker, body, n);
        else if (marker == 0xee && n >= 12 && !memcmp(body, "Adobe", 5)) j->adobe = body[11];
        else if (marker == 0xda) {
            if (++scans > 256) return "JPEG with too many scans";
            err = parse_scan(j, body, n);
        } else if ((marker >= 0xc3 && marker <= 0xcf) && marker != 0xc4 && marker != 0xc8 && marker != 0xcc)
            err = "unsupported JPEG coding";
        if (err) return err;
    }
    if (!j->have_frame) return "JPEG without image";
    return !info && !scans ? "JPEG without image data" : NULL;
}

bool gfx_jpeg_info(const uint8_t *data, size_t size, int *w, int *h)
{
    struct jpeg *j = malloc(sizeof(*j));
    bool ok = false;
    if (!j) return false;
    memset(j, 0, sizeof(*j));
    j->data = data;
    j->size = size;
    if (!parse(j, true) && j->w > 0 && j->h > 0) {
        bool swap = j->orientation >= 5;
        *w = swap ? j->h : j->w;
        *h = swap ? j->w : j->h;
        ok = true;
    }
    free(j);
    return ok;
}

gfx_surface *gfx_jpeg_decode(const uint8_t *data, size_t size)
{
    struct jpeg *j = malloc(sizeof(*j));
    gfx_surface *s = NULL;
    if (!j) return gfx_fail("out of memory");
    memset(j, 0, sizeof(*j));
    j->data = data;
    j->size = size;
    const char *err = parse(j, false);
    if (err) gfx_fail(err);
    else if ((s = output(j)) != NULL) s = orient(s, j->orientation);
    for (int i = 0; i < 4; i++) {
        free(j->comp[i].coef);
        free(j->comp[i].plane);
    }
    free(j);
    return s;
}
