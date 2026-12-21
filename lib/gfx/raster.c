/* Scanline rasteriser with exact area coverage.
 *
 * Every edge adds, to the cells it crosses, the height it covers ("cover") and
 * the area to its left inside the cell ("area"), in 24.8 fixed point.  Summing
 * covers along a row gives the winding; one cell's coverage is that sum minus
 * its own area.  Only cells touched by an edge are stored (a sorted list per
 * row), so large shapes cost their outline, and the pixels between two edges
 * come out as one solid run.  Inner loops are integer only. */
#include "internal.h"

#define ONE 256
#define STACK_CELLS 384
#define STACK_ROWS 256
#define SPAN_BUF 256

struct cell { int x, cover, area, next; };

struct raster {
    struct cell *cells;         /* cells[0] is a sink for out-of-range writes */
    int ncells, cap;
    bool heap, failed;
    int *rows;                  /* first cell of each row, 0 = none */
    int w, h;                   /* clip size in pixels */
    float fw, fh, ox, oy;       /* clip size and origin */
    int cur, cur_x, cur_y;      /* last cell used: edges continue nearby */
    float sx, sy, px, py;       /* subpath start, current point (clip relative) */
    bool open;
};

static int cell_at(struct raster *r, int ex, int ey)
{
    if (ey == r->cur_y && ex == r->cur_x) return r->cur;
    if ((unsigned)ey >= (unsigned)r->h || (unsigned)ex >= (unsigned)r->w) return 0;
    int prev = 0, i;
    if (ey == r->cur_y && r->cur && ex > r->cur_x) prev = r->cur;
    for (i = prev ? r->cells[prev].next : r->rows[ey]; i && r->cells[i].x < ex;
         i = r->cells[i].next)
        prev = i;
    if (!i || r->cells[i].x != ex) {
        if (r->ncells == r->cap) {
            int cap = r->cap * 2;
            struct cell *bigger = cap > (1 << 26) ? NULL : malloc((size_t)cap * sizeof(*bigger));
            if (!bigger) {
                r->failed = true;
                return 0;
            }
            memcpy(bigger, r->cells, (size_t)r->ncells * sizeof(*bigger));
            if (r->heap) free(r->cells);
            r->cells = bigger;
            r->cap = cap;
            r->heap = true;
        }
        int n = r->ncells++;
        r->cells[n].x = ex;
        r->cells[n].cover = r->cells[n].area = 0;
        r->cells[n].next = i;
        if (prev) r->cells[prev].next = n;
        else r->rows[ey] = n;
        i = n;
    }
    r->cur = i;
    r->cur_x = ex;
    r->cur_y = ey;
    return i;
}

static inline void cell_add(struct raster *r, int ex, int ey, int cover, int area)
{
    int i = cell_at(r, ex, ey);         /* may move the cells */
    struct cell *c = &r->cells[i];
    c->cover += cover;
    c->area += area;
}

/* floor(a * b / d) and the remainder for d > 0, 0 <= a <= 256. */
static inline int muldiv_floor(int a, int b, int d, int *rem)
{
    unsigned n = (unsigned)a * (unsigned)(b < 0 ? -b : b);
    int q = (int)(n / (unsigned)d), m = (int)(n % (unsigned)d);
    if (b < 0) {
        q = -q;
        if (m) q--, m = d - m;
    }
    *rem = m;
    return q;
}

/* The part of an edge inside row ey: from (xa, ya) to (xb, yb) with ya, yb in
 * 0..256 relative to the row.  `sign` is -1 for edges that go upwards. */
static void row_edge(struct raster *r, int ey, int xa, int ya, int xb, int yb, int sign)
{
    if (ya == yb) return;
    if (xa > xb) {              /* walk left to right; the direction flips */
        int t = xa; xa = xb; xb = t;
        t = ya; ya = yb; yb = t;
        sign = -sign;
    }
    int ex = xa >> 8, exb = xb >> 8, fa = xa & 255, fb = xb & 255, dy = yb - ya;
    if (ex == exb) {
        cell_add(r, ex, ey, dy * sign, (fa + fb) * dy * sign);
        return;
    }
    int dx = xb - xa, mod, rem;
    /* first cell: from fa to the right border */
    int d = muldiv_floor(ONE - fa, dy, dx, &mod);
    cell_add(r, ex, ey, d * sign, (fa + ONE) * d * sign);
    int y = ya + d;
    ex++;
    if (ex < exb) {
        int lift = muldiv_floor(ONE, dy, dx, &rem);
        for (; ex < exb; ex++) {
            d = lift;
            mod += rem;
            if (mod >= dx) mod -= dx, d++;
            cell_add(r, ex, ey, d * sign, ONE * d * sign);
            y += d;
        }
    }
    d = yb - y;                 /* whatever is left keeps the total exact */
    cell_add(r, ex, ey, d * sign, fb * d * sign);
}

static void edge(struct raster *r, int x0, int y0, int x1, int y1)
{
    int sign = 1;
    if (y0 == y1) return;
    if (y0 > y1) {
        int t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
        sign = -1;
    }
    int ey = y0 >> 8, ey1 = y1 >> 8, fy0 = y0 & 255, fy1 = y1 & 255;
    int dx = x1 - x0, dy = y1 - y0;
    if (ey == ey1) {
        row_edge(r, ey, x0, fy0, x1, fy1, sign);
        return;
    }
    if (dx == 0) {              /* vertical: one cell per row */
        int ex = x0 >> 8, two_fx = (x0 & 255) * 2;
        cell_add(r, ex, ey, (ONE - fy0) * sign, two_fx * (ONE - fy0) * sign);
        for (ey++; ey < ey1; ey++) cell_add(r, ex, ey, ONE * sign, two_fx * ONE * sign);
        if (fy1) cell_add(r, ex, ey, fy1 * sign, two_fx * fy1 * sign);
        return;
    }
    int mod, rem;
    int x = x0 + muldiv_floor(ONE - fy0, dx, dy, &mod);
    row_edge(r, ey, x0, fy0, x, ONE, sign);
    ey++;
    if (ey < ey1) {
        int lift = muldiv_floor(ONE, dx, dy, &rem);
        for (; ey < ey1; ey++) {
            int nx = x + lift;
            mod += rem;
            if (mod >= dy) mod -= dy, nx++;
            row_edge(r, ey, x, 0, nx, ONE, sign);
            x = nx;
        }
    }
    if (fy1) row_edge(r, ey, x, 0, x1, fy1, sign);
}

/* Converts to fixed point; anything not inside the box (NaN from degenerate
 * divisions included) is dropped. */
static void emit(struct raster *r, float x0, float y0, float x1, float y1)
{
    if (!(x0 >= 0 && x0 <= r->fw && x1 >= 0 && x1 <= r->fw && y0 >= 0 && y0 <= r->fh
          && y1 >= 0 && y1 <= r->fh))
        return;
    edge(r, (int)(x0 * 256.0f + 0.5f), (int)(y0 * 256.0f + 0.5f), (int)(x1 * 256.0f + 0.5f),
         (int)(y1 * 256.0f + 0.5f));
}

/* Clips an edge to the clip box before it is converted to fixed point, so
 * coordinates stay small whatever the transform.  What lies left of the box
 * is projected onto its left border (it still changes the winding of the
 * pixels to its right); the rest outside is dropped. */
static void clip_edge(struct raster *r, float x0, float y0, float x1, float y1)
{
    float w = r->fw, h = r->fh;
    if (y0 == y1 || (y0 <= 0 && y1 <= 0) || (y0 >= h && y1 >= h)) return;
    float dx = x1 - x0, dy = y1 - y0;
    if (y0 < 0) x0 -= y0 * dx / dy, y0 = 0;
    else if (y0 > h) x0 += (h - y0) * dx / dy, y0 = h;
    if (y1 < 0) x1 = x0 + (0 - y0) * dx / dy, y1 = 0;
    else if (y1 > h) x1 = x0 + (h - y0) * dx / dy, y1 = h;
    if (x0 >= w && x1 >= w) return;
    if (x0 <= 0 && x1 <= 0) {
        emit(r, 0, y0, 0, y1);
        return;
    }
    if (x0 < 0 || x1 < 0) {
        float ym = y0 - x0 * (y1 - y0) / (x1 - x0);
        ym = GFX_CLAMP(ym, GFX_MIN(y0, y1), GFX_MAX(y0, y1));
        if (x0 < 0) {
            emit(r, 0, y0, 0, ym);
            x0 = 0, y0 = ym;
        } else {
            emit(r, 0, ym, 0, y1);
            x1 = 0, y1 = ym;
        }
    }
    if (x0 > w || x1 > w) {
        float ym = y0 + (w - x0) * (y1 - y0) / (x1 - x0);
        ym = GFX_CLAMP(ym, GFX_MIN(y0, y1), GFX_MAX(y0, y1));
        if (x0 > w) x0 = w, y0 = ym;
        else x1 = w, y1 = ym;
    }
    emit(r, x0, y0, x1, y1);
}

static void sink_line(void *ctx, float x, float y)
{
    struct raster *r = ctx;
    x -= r->ox;
    y -= r->oy;
    if (!(x > -1e9f && x < 1e9f && y > -1e9f && y < 1e9f)) {
        r->failed = true;
        return;
    }
    clip_edge(r, r->px, r->py, x, y);
    r->px = x;
    r->py = y;
}
static void sink_close(void *ctx)
{
    struct raster *r = ctx;
    if (r->open && (r->px != r->sx || r->py != r->sy)) clip_edge(r, r->px, r->py, r->sx, r->sy);
    r->px = r->sx;
    r->py = r->sy;
}
static void sink_move(void *ctx, float x, float y)
{
    struct raster *r = ctx;
    sink_close(r);              /* fills close every subpath */
    x -= r->ox;
    y -= r->oy;
    if (!(x > -1e9f && x < 1e9f && y > -1e9f && y < 1e9f)) {
        r->failed = true;
        return;
    }
    r->sx = r->px = x;
    r->sy = r->py = y;
    r->open = true;
}

/* area is in 1/(2*256*256) of a pixel; the result is rounded to 0..255 */
static inline int coverage(int area, gfx_fill_rule rule)
{
    const int full = 2 * ONE * ONE;
    if (area < 0) area = -area;
    if (rule == GFX_EVENODD) {
        area &= 2 * full - 1;
        if (area > full) area = 2 * full - area;
    } else if (area > full) area = full;
    return (area * 255 + full / 2) >> 17;
}

static inline int flush(uint8_t *buf, int n, gfx_span_fn span, void *ctx, int y, int x)
{
    while (n && !buf[n - 1]) n--;
    if (n) span(ctx, y, x, n, buf, 255);
    return 0;
}

/* Turns the cells of each row into spans.  Short runs between cells are
 * collected with the cells into one coverage buffer, so a glyph row is one
 * call; long runs become constant spans. */
static void sweep(struct raster *r, gfx_rect clip, gfx_fill_rule rule, gfx_span_fn span, void *ctx)
{
    uint8_t buf[SPAN_BUF];
    for (int row = 0; row < r->h; row++) {
        int cover = 0, x = 0, n = 0, start = 0, y = clip.y + row;
        for (int i = r->rows[row]; ; i = r->cells[i].next) {
            int end = i ? r->cells[i].x : r->w;
            if (end > x) {
                int a = coverage(cover * 512, rule), len = end - x;
                bool fits = len <= 8 && n + len < SPAN_BUF;
                if (fits && (n ? start + n == x : a != 0)) {
                    if (!n) start = x;
                    memset(buf + n, a, (size_t)len);
                    n += len;
                } else {
                    n = flush(buf, n, span, ctx, y, clip.x + start);
                    if (a) span(ctx, y, clip.x + x, len, NULL, a);
                }
            }
            if (!i) break;
            cover += r->cells[i].cover;
            int a = coverage(cover * 512 - r->cells[i].area, rule);
            x = r->cells[i].x;
            if (n && (start + n != x || n == SPAN_BUF))
                n = flush(buf, n, span, ctx, y, clip.x + start);
            if (a) {
                if (!n) start = x;
                buf[n++] = (uint8_t)a;
            }
            x++;
        }
        flush(buf, n, span, ctx, y, clip.x + start);
    }
}

bool gfx_rasterize(const gfx_path *p, const gfx_matrix *m, gfx_rect clip, gfx_fill_rule rule,
                   gfx_span_fn span, void *ctx)
{
    struct cell stack_cells[STACK_CELLS];
    int stack_rows[STACK_ROWS];
    struct raster r;
    const struct gfx_sink sink = {sink_move, sink_line, sink_close, &r};

    if (!p || p->failed || p->ncmds < 2 || gfx_rect_empty(clip)) return true;
    /* 24.8 coordinates times 256 must fit 32 bits */
    if (clip.w > 32767) clip.w = 32767;
    if (clip.h > 32767) clip.h = 32767;
    memset(&r, 0, sizeof(r));
    r.cells = stack_cells;
    r.cap = STACK_CELLS;
    r.ncells = 1;
    r.cells[0].x = r.cells[0].cover = r.cells[0].area = r.cells[0].next = 0;
    r.rows = clip.h <= STACK_ROWS ? stack_rows : malloc((size_t)clip.h * sizeof(int));
    if (!r.rows) return false;
    memset(r.rows, 0, (size_t)clip.h * sizeof(int));
    r.w = clip.w;
    r.h = clip.h;
    r.fw = (float)clip.w;
    r.fh = (float)clip.h;
    r.ox = (float)clip.x;
    r.oy = (float)clip.y;
    r.cur_x = r.cur_y = -1;

    /* chords stay within 1/40 pixel of the curve: no visible flattening and
     * round shapes keep their area to about a tenth of a percent */
    gfx_path_walk(p, m, 0.025f, &sink);
    sink_close(&r);
    if (!r.failed) sweep(&r, clip, rule, span, ctx);
    if (r.heap) free(r.cells);
    if (r.rows != stack_rows) free(r.rows);
    return !r.failed;
}
