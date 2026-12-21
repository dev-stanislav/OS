/* TrueType fonts: tables, glyph outlines, kerning and the glyph cache.
 *
 * Font files are untrusted.  Every read goes through rd16()/rd32(), which
 * return 0 outside the file, and every count that drives a loop is bounded by
 * the table it comes from, so a damaged font gives wrong glyphs at worst. */
#include "internal.h"

struct table { uint32_t off, len; };
struct pairpos { uint32_t off; uint16_t lookup; };
struct kern_slot { uint32_t key; int16_t value; };
struct cmap_slot { uint32_t cp, glyph; };

#define KERN_CACHE 1024
#define CMAP_CACHE 256
#define MAX_PAIRPOS 512
#define MAX_POINTS 20000

struct gfx_font {
    int refs;
    uint32_t id;
    const uint8_t *data;
    size_t size;
    void *owned;
    gfx_font *fallback;
    struct table glyf, loca, hmtx, cmap, kern, gpos;
    int cmap_format;            /* 4 or 12; cmap is the subtable itself */
    int units, num_glyphs, num_hmetrics;
    bool loca_long;
    int ascent, descent, line_gap, x_height, cap_height;
    struct pairpos *pairs;
    int npairs;
    struct kern_slot kcache[KERN_CACHE];
    struct cmap_slot ccache[CMAP_CACHE];
};

static uint32_t next_font_id = 1;

static inline uint32_t rd16(const gfx_font *f, size_t off)
{
    return off + 2 <= f->size && off + 2 > off ? (uint32_t)f->data[off] << 8 | f->data[off + 1] : 0;
}
static inline uint32_t rd32(const gfx_font *f, size_t off)
{
    return rd16(f, off) << 16 | rd16(f, off + 2);
}
/* Reads relative to a table; outside the table reads as 0. */
static inline uint32_t t16(const gfx_font *f, struct table t, size_t off)
{
    return off + 2 <= t.len ? rd16(f, (size_t)t.off + off) : 0;
}
static inline uint32_t t32(const gfx_font *f, struct table t, size_t off)
{
    return off + 4 <= t.len ? rd32(f, (size_t)t.off + off) : 0;
}
static struct table subtable(struct table t, size_t off)
{
    struct table s = {0, 0};
    if (off < t.len) s.off = t.off + (uint32_t)off, s.len = t.len - (uint32_t)off;
    return s;
}

static struct table find_table(const gfx_font *f, size_t base, const char *tag)
{
    struct table t = {0, 0};
    uint32_t n = rd16(f, base + 4);
    for (uint32_t i = 0; i < n; i++) {
        size_t rec = base + 12 + (size_t)i * 16;
        if (rec + 16 > f->size) break;
        if (memcmp(f->data + rec, tag, 4)) continue;
        uint32_t off = rd32(f, rec + 8), len = rd32(f, rec + 12);
        if (off >= f->size) break;
        t.off = off;
        t.len = (uint32_t)GFX_MIN((size_t)len, f->size - off);
        break;
    }
    return t;
}

/* --- character map ------------------------------------------------------------ */
static void choose_cmap(gfx_font *f, struct table cmap)
{
    uint32_t n = t16(f, cmap, 2);
    int best = 0;
    for (uint32_t i = 0; i < n && 4 + (size_t)i * 8 + 8 <= cmap.len; i++) {
        uint32_t platform = t16(f, cmap, 4 + i * 8), encoding = t16(f, cmap, 6 + i * 8);
        struct table sub = subtable(cmap, t32(f, cmap, 8 + i * 8));
        uint32_t format = t16(f, sub, 0);
        int score = 0;
        bool unicode = platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10));
        if (!unicode) continue;
        if (format == 12 && sub.len >= 16) score = 2;
        else if (format == 4 && sub.len >= 16) score = 1;
        if (score <= best) continue;
        /* trust the smaller of the stored length and what is in the file */
        uint32_t len = format == 12 ? t32(f, sub, 4) : t16(f, sub, 2);
        if (len >= 16 && len < sub.len) sub.len = len;
        best = score;
        f->cmap = sub;
        f->cmap_format = (int)format;
    }
}

static uint32_t cmap_lookup(const gfx_font *f, uint32_t cp)
{
    struct table c = f->cmap;
    if (f->cmap_format == 12) {
        uint32_t n = t32(f, c, 12), lo = 0;
        if (n > (c.len - 16) / 12) n = (c.len - 16) / 12;
        for (uint32_t hi = n; lo < hi;) {
            uint32_t mid = lo + (hi - lo) / 2, g = 16 + mid * 12;
            uint32_t start = t32(f, c, g), end = t32(f, c, g + 4);
            if (cp > end) lo = mid + 1;
            else if (cp < start) hi = mid;
            else return t32(f, c, g + 8) + (cp - start);
        }
        return 0;
    }
    if (f->cmap_format != 4 || cp > 0xffff) return 0;
    uint32_t segs = t16(f, c, 6) / 2, lo = 0, hi;
    if ((size_t)16 + (size_t)segs * 8 > c.len) segs = (c.len - 16) / 8;
    for (hi = segs; lo < hi;) {                 /* first segment that ends at or after cp */
        uint32_t mid = lo + (hi - lo) / 2;
        if (t16(f, c, 14 + mid * 2) < cp) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= segs) return 0;
    size_t starts = 16 + (size_t)segs * 2, deltas = starts + segs * 2, ranges = deltas + segs * 2;
    uint32_t start = t16(f, c, starts + lo * 2), delta = t16(f, c, deltas + lo * 2);
    uint32_t range = t16(f, c, ranges + lo * 2);
    if (cp < start) return 0;
    if (!range) return (cp + delta) & 0xffff;
    uint32_t g = t16(f, c, ranges + lo * 2 + range + (size_t)(cp - start) * 2);
    return g ? (g + delta) & 0xffff : 0;
}

uint32_t gfx_font_glyph(const gfx_font *f, uint32_t cp)
{
    struct cmap_slot *slot = &((gfx_font *)f)->ccache[(cp * 0x9e3779b1u) >> 24];
    if (slot->cp == cp + 1) return slot->glyph;
    uint32_t g = cmap_lookup(f, cp);
    if (g >= (uint32_t)f->num_glyphs) g = 0;
    slot->cp = cp + 1;
    slot->glyph = g;
    return g;
}

bool gfx_font_has_glyph(const gfx_font *f, uint32_t codepoint)
{
    for (int hops = 0; f && hops < 8; f = f->fallback, hops++)
        if (gfx_font_glyph(f, codepoint)) return true;
    return false;
}

gfx_font *gfx_font_resolve(gfx_font *f, uint32_t codepoint, uint32_t *glyph)
{
    gfx_font *g = f;
    for (int hops = 0; g && hops < 8; g = g->fallback, hops++)
        if ((*glyph = gfx_font_glyph(g, codepoint)) != 0) return g;
    *glyph = 0;
    return f;
}

/* --- metrics --------------------------------------------------------------------- */
float gfx_font_scale(const gfx_font *f, float size) { return size / (float)f->units; }

float gfx_font_advance(const gfx_font *f, uint32_t glyph)
{
    if (f->num_hmetrics <= 0) return 0;
    uint32_t i = glyph < (uint32_t)f->num_hmetrics ? glyph : (uint32_t)f->num_hmetrics - 1;
    return (float)t16(f, f->hmtx, (size_t)i * 4);
}

/* Offset and length of a glyph in glyf; false when it has no outline. */
static bool glyph_range(const gfx_font *f, uint32_t glyph, struct table *out)
{
    uint32_t a, b;
    if (glyph >= (uint32_t)f->num_glyphs) return false;
    if (f->loca_long) a = t32(f, f->loca, (size_t)glyph * 4), b = t32(f, f->loca, (size_t)glyph * 4 + 4);
    else a = t16(f, f->loca, (size_t)glyph * 2) * 2, b = t16(f, f->loca, (size_t)glyph * 2 + 2) * 2;
    if (b <= a || b > f->glyf.len || b - a < 10) return false;
    out->off = f->glyf.off + a;
    out->len = b - a;
    return true;
}

bool gfx_font_glyph_box(const gfx_font *f, uint32_t glyph, float box[4])
{
    struct table g;
    if (!glyph_range(f, glyph, &g)) return false;
    for (int i = 0; i < 4; i++) box[i] = (float)(int16_t)t16(f, g, 2 + (size_t)i * 2);
    return box[2] >= box[0] && box[3] >= box[1];
}

gfx_font_metrics gfx_font_measure(const gfx_font *f, float size)
{
    gfx_font_metrics m = {0, 0, 0, 0, 0};
    if (!f) return m;
    float s = size / (float)f->units;
    m.ascent = (float)f->ascent * s;
    m.descent = (float)f->descent * s;
    m.line_gap = (float)f->line_gap * s;
    m.x_height = (float)f->x_height * s;
    m.cap_height = (float)f->cap_height * s;
    return m;
}

/* --- outlines ---------------------------------------------------------------------- */
struct outline {
    const gfx_font *f;
    gfx_path *path;
    float scale, dx, dy;
    int budget;                 /* components left: stops reference bombs */
};
struct gpoint { int16_t x, y; uint8_t on; };

static inline void out_xy(const struct outline *o, const float m[6], float x, float y, float *ox,
                          float *oy)
{
    *ox = (m[0] * x + m[2] * y + m[4]) * o->scale + o->dx;
    *oy = o->dy - (m[1] * x + m[3] * y + m[5]) * o->scale;
}

/* One closed contour of on-curve and quadratic off-curve points. */
static void contour(const struct outline *o, const float m[6], const struct gpoint *p, int n)
{
    float sx, sy, cx = 0, cy = 0, x, y;
    bool have_ctrl = false;
    int first = 0;
    if (n < 2) return;
    /* start on an on-curve point, or between two off-curve ones */
    if (p[0].on) sx = p[0].x, sy = p[0].y, first = 1;
    else if (p[n - 1].on) sx = p[n - 1].x, sy = p[n - 1].y, n--;
    else sx = (float)(p[0].x + p[n - 1].x) * 0.5f, sy = (float)(p[0].y + p[n - 1].y) * 0.5f;
    out_xy(o, m, sx, sy, &x, &y);
    gfx_path_move(o->path, x, y);
    for (int i = first; i < n; i++) {
        float px = p[i].x, py = p[i].y, ex, ey, qx, qy;
        if (p[i].on) {
            out_xy(o, m, px, py, &ex, &ey);
            if (have_ctrl) {
                out_xy(o, m, cx, cy, &qx, &qy);
                gfx_path_quad(o->path, qx, qy, ex, ey);
            } else gfx_path_line(o->path, ex, ey);
            have_ctrl = false;
        } else {
            if (have_ctrl) {    /* implied on-curve point between two controls */
                out_xy(o, m, cx, cy, &qx, &qy);
                out_xy(o, m, (cx + px) * 0.5f, (cy + py) * 0.5f, &ex, &ey);
                gfx_path_quad(o->path, qx, qy, ex, ey);
            }
            cx = px, cy = py;
            have_ctrl = true;
        }
    }
    if (have_ctrl) {
        float qx, qy;
        out_xy(o, m, cx, cy, &qx, &qy);
        out_xy(o, m, sx, sy, &x, &y);
        gfx_path_quad(o->path, qx, qy, x, y);
    }
    gfx_path_close(o->path);
}

static void simple_glyph(const struct outline *o, const float m[6], struct table g, int contours)
{
    const gfx_font *f = o->f;
    struct gpoint stack[256], *pts = stack;
    size_t ends = 10, pos = ends + (size_t)contours * 2;
    int npts = (int)t16(f, g, ends + (size_t)(contours - 1) * 2) + 1;
    if (pos + 2 > g.len || npts <= 0 || npts > MAX_POINTS) return;
    pos += 2 + t16(f, g, pos);                  /* skip the instructions */
    if (npts > GFX_COUNT(stack) && !(pts = malloc((size_t)npts * sizeof(*pts)))) return;

    /* flags, then all x, then all y; each list is run-length or delta coded */
    for (int i = 0; i < npts;) {
        if (pos >= g.len) goto done;
        uint8_t flag = f->data[g.off + pos++];
        int repeat = 1;
        if (flag & 8) {
            if (pos >= g.len) goto done;
            repeat += f->data[g.off + pos++];
        }
        for (; repeat > 0 && i < npts; repeat--) pts[i++].on = flag;
    }
    for (int axis = 0; axis < 2; axis++) {
        int v = 0, short_bit = axis ? 4 : 2, same_bit = axis ? 0x20 : 0x10;
        for (int i = 0; i < npts; i++) {
            uint8_t flag = pts[i].on;
            if (flag & short_bit) {
                if (pos >= g.len) goto done;
                int d = f->data[g.off + pos++];
                v += flag & same_bit ? d : -d;
            } else if (!(flag & same_bit)) {
                if (pos + 2 > g.len) goto done;
                v += (int16_t)t16(f, g, pos);
                pos += 2;
            }
            if (axis) pts[i].y = (int16_t)v;
            else pts[i].x = (int16_t)v;
        }
    }
    int start = 0;
    for (int i = 0; i < npts; i++) pts[i].on &= 1;
    for (int c = 0; c < contours; c++) {
        int end = (int)t16(f, g, ends + (size_t)c * 2);
        if (end < start || end >= npts) break;
        contour(o, m, pts + start, end - start + 1);
        start = end + 1;
    }
done:
    if (pts != stack) free(pts);
}

static void glyph_outline(struct outline *o, uint32_t glyph, const float m[6], int depth)
{
    const gfx_font *f = o->f;
    struct table g;
    if (!glyph_range(f, glyph, &g)) return;
    int contours = (int16_t)t16(f, g, 0);
    if (contours > 0) { simple_glyph(o, m, g, contours); return; }
    if (contours == 0 || depth >= 6) return;
    for (size_t pos = 10; pos + 4 <= g.len && o->budget-- > 0;) {
        uint32_t flags = t16(f, g, pos), child = t16(f, g, pos + 2);
        float c[6] = {1, 0, 0, 1, 0, 0}, r[6];
        pos += 4;
        if (flags & 1) {
            if (flags & 2) c[4] = (float)(int16_t)t16(f, g, pos), c[5] = (float)(int16_t)t16(f, g, pos + 2);
            pos += 4;
        } else {
            if (flags & 2 && pos + 2 <= g.len)
                c[4] = (float)(int8_t)f->data[g.off + pos], c[5] = (float)(int8_t)f->data[g.off + pos + 1];
            pos += 2;
        }
#define F2DOT14(at) ((float)(int16_t)t16(f, g, at) / 16384.0f)
        if (flags & 0x08) c[0] = c[3] = F2DOT14(pos), pos += 2;
        else if (flags & 0x40) c[0] = F2DOT14(pos), c[3] = F2DOT14(pos + 2), pos += 4;
        else if (flags & 0x80) {
            c[0] = F2DOT14(pos), c[1] = F2DOT14(pos + 2);
            c[2] = F2DOT14(pos + 4), c[3] = F2DOT14(pos + 6);
            pos += 8;
        }
#undef F2DOT14
        /* r = m after c */
        r[0] = m[0] * c[0] + m[2] * c[1], r[1] = m[1] * c[0] + m[3] * c[1];
        r[2] = m[0] * c[2] + m[2] * c[3], r[3] = m[1] * c[2] + m[3] * c[3];
        r[4] = m[0] * c[4] + m[2] * c[5] + m[4], r[5] = m[1] * c[4] + m[3] * c[5] + m[5];
        glyph_outline(o, child, r, depth + 1);
        if (!(flags & 0x20)) break;
    }
}

bool gfx_font_outline(const gfx_font *f, uint32_t glyph, float scale, float dx, float dy,
                      gfx_path *out)
{
    static const float identity[6] = {1, 0, 0, 1, 0, 0};
    struct outline o = {f, out, scale, dx, dy, 64};
    int before = out->ncmds;
    glyph_outline(&o, glyph, identity, 0);
    if (out->ncmds == before && glyph == 0) {
        /* no .notdef outline in the font: the usual hollow box */
        float w = gfx_font_advance(f, 0), h = (float)f->cap_height, t = (float)f->units / 14;
        if (!(w > 4 * t)) w = (float)f->units * 0.5f;
        float x0 = dx + w * 0.12f * scale, x1 = dx + w * 0.88f * scale, y0 = dy - h * scale;
        t *= scale;
        gfx_path_rect(out, gfx_rectf_make(x0, y0, x1 - x0, dy - y0));
        gfx_path_move(out, x0 + t, y0 + t);      /* inner loop the other way round */
        gfx_path_line(out, x0 + t, dy - t);
        gfx_path_line(out, x1 - t, dy - t);
        gfx_path_line(out, x1 - t, y0 + t);
        gfx_path_close(out);
    }
    return out->ncmds > before && !out->failed;
}

/* --- kerning ------------------------------------------------------------------------- */
static int coverage_index(const gfx_font *f, struct table c, uint32_t glyph)
{
    uint32_t format = t16(f, c, 0), n = t16(f, c, 2), lo = 0, hi = n;
    if (format == 1) {
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2, g = t16(f, c, 4 + (size_t)mid * 2);
            if (g < glyph) lo = mid + 1;
            else if (g > glyph) hi = mid;
            else return 4 + (size_t)mid * 2 + 2 <= c.len ? (int)mid : -1;
        }
    } else if (format == 2) {
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            size_t r = 4 + (size_t)mid * 6;
            if (r + 6 > c.len) hi = mid;
            else if (t16(f, c, r + 2) < glyph) lo = mid + 1;
            else if (t16(f, c, r) > glyph) hi = mid;
            else return (int)(t16(f, c, r + 4) + glyph - t16(f, c, r));
        }
    }
    return -1;
}

static uint32_t class_of(const gfx_font *f, struct table c, uint32_t glyph)
{
    uint32_t format = t16(f, c, 0);
    if (format == 1) {
        uint32_t start = t16(f, c, 2), n = t16(f, c, 4);
        return glyph >= start && glyph - start < n ? t16(f, c, 6 + (size_t)(glyph - start) * 2) : 0;
    }
    if (format == 2) {
        uint32_t lo = 0, hi = t16(f, c, 2);
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            size_t r = 4 + (size_t)mid * 6;
            if (r + 6 > c.len) hi = mid;
            else if (t16(f, c, r + 2) < glyph) lo = mid + 1;
            else if (t16(f, c, r) > glyph) hi = mid;
            else return t16(f, c, r + 4);
        }
    }
    return 0;
}

static inline int popcount8(uint32_t v)
{
    int n = 0;
    for (v &= 0xff; v; v &= v - 1) n++;
    return n;
}

/* XAdvance of the first glyph's value record at `at`. */
static int value_advance(const gfx_font *f, struct table t, size_t at, uint32_t format)
{
    if (!(format & 4)) return 0;
    return (int16_t)t16(f, t, at + (size_t)popcount8(format & 3) * 2);
}

/* Pair adjustment subtable; false when the pair is not covered by it. */
static bool pair_adjust(const gfx_font *f, struct table t, uint32_t left, uint32_t right, int *value)
{
    uint32_t format = t16(f, t, 0), vf1 = t16(f, t, 4), vf2 = t16(f, t, 6);
    size_t size1 = (size_t)popcount8(vf1) * 2, size2 = (size_t)popcount8(vf2) * 2;
    int index = coverage_index(f, subtable(t, t16(f, t, 2)), left);
    if (index < 0) return false;
    if (format == 1) {
        if ((uint32_t)index >= t16(f, t, 8)) return false;
        struct table set = subtable(t, t16(f, t, 10 + (size_t)index * 2));
        size_t rec = 2 + size1 + size2;
        uint32_t lo = 0, hi = t16(f, set, 0);
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            size_t at = 2 + (size_t)mid * rec;
            uint32_t g = t16(f, set, at);
            if (at + rec > set.len) hi = mid;
            else if (g < right) lo = mid + 1;
            else if (g > right) hi = mid;
            else {
                *value = value_advance(f, set, at + 2, vf1);
                return true;
            }
        }
        return false;
    }
    if (format == 2) {
        uint32_t c1 = class_of(f, subtable(t, t16(f, t, 8)), left);
        uint32_t c2 = class_of(f, subtable(t, t16(f, t, 10)), right);
        uint32_t n1 = t16(f, t, 12), n2 = t16(f, t, 14);
        if (c1 >= n1 || c2 >= n2) return false;
        *value = value_advance(f, t, 16 + ((size_t)c1 * n2 + c2) * (size1 + size2), vf1);
        return true;
    }
    return false;
}

/* Collects the pair adjustment subtables of every lookup used by a 'kern'
 * feature, following extension lookups. */
static void load_gpos(gfx_font *f)
{
    struct table gpos = f->gpos;
    struct table features = subtable(gpos, t16(f, gpos, 6)), lookups = subtable(gpos, t16(f, gpos, 8));
    uint32_t nfeatures = t16(f, features, 0), nlookups = t16(f, lookups, 0);
    uint8_t *wanted;
    if (t16(f, gpos, 0) != 1 || !nlookups || !(wanted = malloc(nlookups))) return;
    memset(wanted, 0, nlookups);
    for (uint32_t i = 0; i < nfeatures; i++) {
        size_t rec = 2 + (size_t)i * 6;
        if (rec + 6 > features.len) break;
        if (memcmp(f->data + features.off + rec, "kern", 4)) continue;
        struct table feature = subtable(features, t16(f, features, rec + 4));
        uint32_t n = t16(f, feature, 2);
        for (uint32_t k = 0; k < n && 4 + (size_t)k * 2 + 2 <= feature.len; k++) {
            uint32_t index = t16(f, feature, 4 + (size_t)k * 2);
            if (index < nlookups) wanted[index] = 1;
        }
    }
    f->pairs = malloc(MAX_PAIRPOS * sizeof(*f->pairs));
    for (uint32_t i = 0; i < nlookups && f->pairs; i++) {
        if (!wanted[i]) continue;
        struct table lookup = subtable(lookups, t16(f, lookups, 2 + (size_t)i * 2));
        uint32_t type = t16(f, lookup, 0), n = t16(f, lookup, 4);
        for (uint32_t k = 0; k < n && f->npairs < MAX_PAIRPOS; k++) {
            struct table sub = subtable(lookup, t16(f, lookup, 6 + (size_t)k * 2));
            uint32_t kind = type;
            if (type == 9 && t16(f, sub, 0) == 1) {
                kind = t16(f, sub, 2);
                sub = subtable(sub, t32(f, sub, 4));
            }
            if (kind != 2 || sub.len < 10) continue;
            f->pairs[f->npairs].off = sub.off;
            f->pairs[f->npairs].lookup = (uint16_t)i;
            f->npairs++;
        }
    }
    free(wanted);
}

static int kern_table(const gfx_font *f, uint32_t left, uint32_t right)
{
    struct table k = f->kern;
    uint32_t n = t16(f, k, 2), key = left << 16 | right;
    size_t pos = 4;
    int total = 0;
    if (t16(f, k, 0) != 0) return 0;            /* only the Microsoft layout */
    for (uint32_t i = 0; i < n && i < 32 && pos + 14 <= k.len; i++) {
        uint32_t length = t16(f, k, pos + 2), coverage = t16(f, k, pos + 4);
        uint32_t pairs = t16(f, k, pos + 6), lo = 0, hi;
        /* horizontal, not minimum, not cross-stream, format 0 */
        if ((coverage & 0xff07) == 0x0001) {
            if (pos + 14 + (size_t)pairs * 6 > k.len) pairs = (uint32_t)((k.len - pos - 14) / 6);
            for (hi = pairs; lo < hi;) {
                uint32_t mid = (lo + hi) / 2;
                uint32_t v = t32(f, k, pos + 14 + (size_t)mid * 6);
                if (v < key) lo = mid + 1;
                else if (v > key) hi = mid;
                else {
                    total += (int16_t)t16(f, k, pos + 14 + (size_t)mid * 6 + 4);
                    break;
                }
            }
        }
        /* some fonts store a length that wrapped; a single table is common */
        if (length < 14 || n == 1) break;
        pos += length;
    }
    return total;
}

float gfx_font_kerning(gfx_font *f, uint32_t left, uint32_t right)
{
    if ((!f->npairs && !f->kern.len) || left > 0xffff || right > 0xffff) return 0;
    uint32_t key = (left << 16 | right) + 1;
    struct kern_slot *slot = &f->kcache[((left * 31 + right) * 0x9e3779b1u) >> 22];
    if (slot->key == key) return slot->value;
    int total = 0;
    if (f->npairs) {
        int done = -1;          /* the first subtable of a lookup that applies wins */
        for (int i = 0; i < f->npairs; i++) {
            struct table t = {f->pairs[i].off, 0};
            int v = 0;
            if (f->pairs[i].lookup == done) continue;
            t.len = f->gpos.off + f->gpos.len - t.off;
            if (pair_adjust(f, t, left, right, &v)) total += v, done = f->pairs[i].lookup;
        }
    } else total = kern_table(f, left, right);
    slot->key = key;
    slot->value = (int16_t)GFX_CLAMP(total, -32767, 32767);
    return slot->value;
}

/* --- loading ---------------------------------------------------------------------------- */
gfx_font *gfx_font_from_memory(const void *data, size_t size)
{
    gfx_font *f;
    size_t base = 0;
    if (!data || size < 12 || !(f = malloc(sizeof(*f)))) return NULL;
    memset(f, 0, sizeof(*f));
    f->data = data;
    f->size = size;
    if (!memcmp(data, "ttcf", 4)) base = rd32(f, 12);   /* first font of a collection */
    uint32_t magic = rd32(f, base);
    struct table head = find_table(f, base, "head"), hhea = find_table(f, base, "hhea");
    struct table maxp = find_table(f, base, "maxp"), os2 = find_table(f, base, "OS/2");
    f->glyf = find_table(f, base, "glyf");
    f->loca = find_table(f, base, "loca");
    f->hmtx = find_table(f, base, "hmtx");
    f->kern = find_table(f, base, "kern");
    f->gpos = find_table(f, base, "GPOS");
    choose_cmap(f, find_table(f, base, "cmap"));
    f->units = (int)t16(f, head, 18);
    f->loca_long = t16(f, head, 50) != 0;
    f->num_glyphs = (int)t16(f, maxp, 4);
    f->num_hmetrics = (int)GFX_MIN(t16(f, hhea, 34), f->hmtx.len / 4);
    /* glyph outlines are required: CFF fonts are not supported */
    if ((magic != 0x00010000 && magic != 0x74727565) || head.len < 54 || !f->glyf.len
        || !f->loca.len || !f->cmap_format || f->units < 16 || f->units > 16384
        || f->num_glyphs <= 0) {
        free(f);
        return NULL;
    }
    size_t entry = f->loca_long ? 4 : 2;
    if ((size_t)(f->num_glyphs + 1) * entry > f->loca.len) f->num_glyphs = (int)(f->loca.len / entry) - 1;
    if (f->num_glyphs <= 0) {
        free(f);
        return NULL;
    }

    f->ascent = (int16_t)t16(f, hhea, 4);
    f->descent = -(int16_t)t16(f, hhea, 6);
    f->line_gap = (int16_t)t16(f, hhea, 8);
    bool typo = os2.len >= 78 && (t16(f, os2, 62) & 0x80);       /* USE_TYPO_METRICS */
    if (os2.len >= 78 && (typo || (!f->ascent && !f->descent))) {
        f->ascent = (int16_t)t16(f, os2, 68);
        f->descent = -(int16_t)t16(f, os2, 70);
        f->line_gap = (int16_t)t16(f, os2, 72);
    }
    if (f->ascent <= 0 || f->descent < 0 || f->ascent > 4 * f->units || f->descent > 4 * f->units) {
        f->ascent = f->units * 4 / 5;
        f->descent = f->units / 5;
    }
    if (f->line_gap < 0 || f->line_gap > 4 * f->units) f->line_gap = 0;
    if (os2.len >= 90 && t16(f, os2, 0) >= 2) {
        f->x_height = (int16_t)t16(f, os2, 86);
        f->cap_height = (int16_t)t16(f, os2, 88);
    }
    float box[4];
    if (f->x_height <= 0 || f->x_height > f->units)
        f->x_height = gfx_font_glyph_box(f, gfx_font_glyph(f, 'x'), box) && box[3] > 0
            ? (int)box[3] : f->ascent / 2;
    if (f->cap_height <= 0 || f->cap_height > 2 * f->units)
        f->cap_height = gfx_font_glyph_box(f, gfx_font_glyph(f, 'H'), box) && box[3] > 0
            ? (int)box[3] : f->ascent * 7 / 10;
    if (f->gpos.len >= 10) load_gpos(f);
    f->refs = 1;
    f->id = next_font_id++;
    return f;
}

gfx_font *gfx_font_load(const char *path)
{
    size_t size;
    void *data = gfx_read_file(path, &size, 64u << 20);
    if (!data) return NULL;
    gfx_font *f = gfx_font_from_memory(data, size);
    if (f) f->owned = data;
    else free(data);
    return f;
}

static void cache_drop_font(uint32_t id);

void gfx_font_release(gfx_font *f)
{
    while (f && --f->refs == 0) {
        gfx_font *next = f->fallback;
        cache_drop_font(f->id);
        free(f->pairs);
        free(f->owned);
        free(f);
        f = next;               /* the chain held one reference */
    }
}

void gfx_font_set_fallback(gfx_font *f, gfx_font *fallback)
{
    if (!f || f->fallback == fallback) return;
    /* a cycle would never end; lookups also stop after eight fonts */
    for (gfx_font *g = fallback; g; g = g->fallback)
        if (g == f) return;
    if (fallback) fallback->refs++;
    gfx_font_release(f->fallback);
    f->fallback = fallback;
}

/* --- glyph cache -------------------------------------------------------------------------- */
/* Coverage bitmaps by (font, glyph, size, quarter pixel offset, contrast
 * level), least recently used first out, limited by total bytes.  Process-wide
 * and not locked: text is drawn from one thread. */
struct entry {
    struct entry *chain, *prev, *next;
    uint32_t font, glyph, size_q;
    uint8_t sub, level;
    int16_t left, top, w, h;
    uint8_t data[];
};
#define BUCKETS 1024
static struct entry *buckets[BUCKETS];
static struct entry lru = {NULL, &lru, &lru, 0, 0, 0, 0, 0, 0, 0, 0, 0};
static size_t cache_bytes, cache_limit = 2u << 20;

static inline size_t entry_bytes(const struct entry *e)
{
    return sizeof(*e) + (size_t)e->w * (size_t)e->h;
}
static inline unsigned bucket_of(uint32_t font, uint32_t glyph, uint32_t size_q, int sub, int level)
{
    uint32_t h = font * 0x9e3779b1u ^ glyph * 0x85ebca6bu ^ size_q * 0xc2b2ae35u
                 ^ (uint32_t)(sub << 4 | level) * 0x27d4eb2fu;
    return (h ^ h >> 15) % BUCKETS;
}

static void entry_remove(struct entry *e)
{
    struct entry **link = &buckets[bucket_of(e->font, e->glyph, e->size_q, e->sub, e->level)];
    while (*link && *link != e) link = &(*link)->chain;
    if (*link) *link = e->chain;
    e->prev->next = e->next;
    e->next->prev = e->prev;
    cache_bytes -= entry_bytes(e);
    free(e);
}

static void cache_drop_font(uint32_t id)
{
    for (struct entry *e = lru.next, *next; e != &lru; e = next) {
        next = e->next;
        if (e->font == id) entry_remove(e);
    }
}

void gfx_glyph_cache_limit(size_t bytes)
{
    cache_limit = bytes;
    while (cache_bytes > cache_limit && lru.prev != &lru) entry_remove(lru.prev);
}

/* Light text on dark looks thin when blended without gamma correction, so
 * its coverage is raised: level 0 is linear (dark text), 3 the strongest. */
static uint8_t contrast[4][256];
static bool contrast_ready;
static void contrast_init(void)
{
    static const float exponent[4] = {1.0f, 0.88f, 0.78f, 0.70f};
    for (int l = 0; l < 4; l++)
        for (int i = 0; i < 256; i++)
            contrast[l][i] = (uint8_t)gfx_iround(powf((float)i / 255.0f, exponent[l]) * 255.0f);
    contrast_ready = true;
}

struct bitmap_target { struct entry *e; };
static void bitmap_span(void *ctx, int y, int x, int n, const uint8_t *cov, int alpha)
{
    struct entry *e = ((struct bitmap_target *)ctx)->e;
    uint8_t *d = e->data + (size_t)(y - e->top) * (size_t)e->w + (x - e->left);
    if (cov) memcpy(d, cov, (size_t)n);
    else memset(d, alpha, (size_t)n);
}

bool gfx_font_bitmap(gfx_font *f, uint32_t glyph, float size, int sub, int level,
                     struct gfx_glyph_bitmap *out)
{
    if (!(size > 0.5f) || size > 2000) return false;
    uint32_t size_q = (uint32_t)gfx_iround(size * 64);
    unsigned b = bucket_of(f->id, glyph, size_q, sub, level);
    struct entry *e;
    for (e = buckets[b]; e; e = e->chain)
        if (e->font == f->id && e->glyph == glyph && e->size_q == size_q && e->sub == sub
            && e->level == level)
            break;
    if (e) {                    /* move to the front */
        e->prev->next = e->next;
        e->next->prev = e->prev;
    } else {
        struct gfx_path path;
        gfx_rect box = {0, 0, 0, 0};
        memset(&path, 0, sizeof(path));
        if (gfx_font_outline(f, glyph, gfx_font_scale(f, size), (float)sub * 0.25f, 0, &path)) {
            gfx_rectf r = gfx_path_bounds(&path);
            box.x = gfx_ifloor(r.x);
            box.y = gfx_ifloor(r.y);
            box.w = gfx_iceil(r.x + r.w) - box.x;
            box.h = gfx_iceil(r.y + r.h) - box.y;
            if (box.w <= 0 || box.h <= 0 || box.w > 4096 || box.h > 4096) box.w = box.h = 0;
        }
        size_t bytes = sizeof(*e) + (size_t)box.w * (size_t)box.h;
        while (cache_bytes + bytes > cache_limit && lru.prev != &lru) entry_remove(lru.prev);
        if (!(e = malloc(bytes))) {
            gfx_path_free_data(&path);
            return false;
        }
        e->font = f->id;
        e->glyph = glyph;
        e->size_q = size_q;
        e->sub = (uint8_t)sub;
        e->level = (uint8_t)level;
        e->left = (int16_t)box.x;
        e->top = (int16_t)box.y;
        e->w = (int16_t)box.w;
        e->h = (int16_t)box.h;
        memset(e->data, 0, (size_t)box.w * (size_t)box.h);
        struct bitmap_target target = {e};
        if (box.w) gfx_rasterize(&path, NULL, box, GFX_NONZERO, bitmap_span, &target);
        gfx_path_free_data(&path);
        if (level > 0 && level < 4) {
            if (!contrast_ready) contrast_init();
            for (size_t i = 0; i < (size_t)box.w * (size_t)box.h; i++)
                e->data[i] = contrast[level][e->data[i]];
        }
        e->chain = buckets[b];
        buckets[b] = e;
        cache_bytes += bytes;
    }
    e->next = lru.next;
    e->prev = &lru;
    lru.next->prev = e;
    lru.next = e;
    out->left = e->left;
    out->top = e->top;
    out->w = e->w;
    out->h = e->h;
    out->data = e->data;
    return true;
}
