/* Paths: construction, SVG path data, flattening. */
#include "internal.h"

#define PATH_LIMIT (1 << 22)    /* floats; far beyond any real drawing */

static bool reserve(gfx_path *p, int cmds, int floats)
{
    if (p->failed) return false;
    if (p->ncmds + cmds > p->cmd_cap || p->npts + floats > p->pts_cap) {
        int cc = GFX_MAX(p->cmd_cap * 2, p->ncmds + cmds + 16);
        int pc = GFX_MAX(p->pts_cap * 2, p->npts + floats + 64);
        uint8_t *nc = NULL;
        float *np = NULL;
        if (p->fixed || pc > PATH_LIMIT || !(nc = realloc(p->cmds, (size_t)cc))) {
            p->failed = true;
            return false;
        }
        p->cmds = nc;
        p->cmd_cap = cc;
        if (!(np = realloc(p->pts, (size_t)pc * sizeof(float)))) {
            p->failed = true;
            return false;
        }
        p->pts = np;
        p->pts_cap = pc;
    }
    return true;
}

static void push(gfx_path *p, float x, float y)
{
    if (!gfx_finite(x) || !gfx_finite(y)) p->failed = true;
    p->pts[p->npts++] = x;
    p->pts[p->npts++] = y;
    p->x = x;
    p->y = y;
}

gfx_path *gfx_path_create(void)
{
    gfx_path *p = malloc(sizeof(*p));
    if (p) memset(p, 0, sizeof(*p));
    return p;
}

void gfx_path_free_data(gfx_path *p)
{
    if (!p->fixed) {
        free(p->cmds);
        free(p->pts);
        p->cmds = NULL;
        p->pts = NULL;
        p->cmd_cap = p->pts_cap = 0;
    }
    p->ncmds = p->npts = 0;
}

void gfx_path_destroy(gfx_path *p)
{
    if (!p) return;
    gfx_path_free_data(p);
    free(p);
}

void gfx_path_reset(gfx_path *p)
{
    if (!p) return;
    p->ncmds = p->npts = 0;
    p->failed = p->open = false;
    p->x = p->y = p->sx = p->sy = 0;
}

void gfx_path_move(gfx_path *p, float x, float y)
{
    if (!p || !reserve(p, 1, 2)) return;
    p->cmds[p->ncmds++] = GFX_CMD_MOVE;
    push(p, x, y);
    p->sx = x;
    p->sy = y;
    p->open = true;
}

/* Drawing without a current point starts at the last start point (after a
 * close) or at the origin, as in SVG. */
static bool begin(gfx_path *p, int cmds, int floats)
{
    if (!p) return false;
    if (!p->open) gfx_path_move(p, p->sx, p->sy);
    return reserve(p, cmds, floats);
}

void gfx_path_line(gfx_path *p, float x, float y)
{
    if (!begin(p, 1, 2)) return;
    p->cmds[p->ncmds++] = GFX_CMD_LINE;
    push(p, x, y);
}

void gfx_path_quad(gfx_path *p, float cx, float cy, float x, float y)
{
    if (!begin(p, 1, 4)) return;
    p->cmds[p->ncmds++] = GFX_CMD_QUAD;
    push(p, cx, cy);
    push(p, x, y);
}

void gfx_path_cubic(gfx_path *p, float ax, float ay, float bx, float by, float x, float y)
{
    if (!begin(p, 1, 6)) return;
    p->cmds[p->ncmds++] = GFX_CMD_CUBIC;
    push(p, ax, ay);
    push(p, bx, by);
    push(p, x, y);
}

void gfx_path_close(gfx_path *p)
{
    if (!p || !p->open || !reserve(p, 1, 0)) return;
    p->cmds[p->ncmds++] = GFX_CMD_CLOSE;
    p->x = p->sx;
    p->y = p->sy;
    p->open = false;
}

/* A circular arc of at most a quarter turn as one cubic. */
static void arc_piece(gfx_path *p, float cx, float cy, float rx, float ry, float cosr, float sinr,
                      float a0, float a1)
{
    float k = 4.0f / 3.0f * tanf((a1 - a0) * 0.25f);
    float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
    float pts[6] = {(c0 - k * s0) * rx, (s0 + k * c0) * ry, (c1 + k * s1) * rx,
                    (s1 - k * c1) * ry, c1 * rx, s1 * ry};
    for (int i = 0; i < 6; i += 2) {
        float x = pts[i], y = pts[i + 1];
        pts[i] = cx + x * cosr - y * sinr;
        pts[i + 1] = cy + x * sinr + y * cosr;
    }
    gfx_path_cubic(p, pts[0], pts[1], pts[2], pts[3], pts[4], pts[5]);
}

static void arc_sweep(gfx_path *p, float cx, float cy, float rx, float ry, float rot, float a0,
                      float sweep)
{
    int n = (int)ceilf(fabsf(sweep) / (GFX_PI * 0.5f) - 1e-4f);
    float cosr = cosf(rot), sinr = sinf(rot);
    n = GFX_CLAMP(n, 1, 4);
    for (int i = 0; i < n; i++)
        arc_piece(p, cx, cy, rx, ry, cosr, sinr, a0 + sweep * (float)i / (float)n,
                  a0 + sweep * (float)(i + 1) / (float)n);
}

void gfx_path_arc(gfx_path *p, float cx, float cy, float r, float a0, float a1)
{
    if (!p || !gfx_finite(a0) || !gfx_finite(a1) || !gfx_finite(r) || r < 0) return;
    float sweep = GFX_CLAMP(a1 - a0, -2 * GFX_PI, 2 * GFX_PI);
    float x = cx + r * cosf(a0), y = cy + r * sinf(a0);
    if (p->open) gfx_path_line(p, x, y);
    else gfx_path_move(p, x, y);
    if (sweep != 0 && r > 0) arc_sweep(p, cx, cy, r, r, 0, a0, sweep);
}

/* SVG elliptical arc from the current point (endpoint parametrisation). */
void gfx_path_arc_to(gfx_path *p, float rx, float ry, float rotation, bool large, bool sweep,
                     float x, float y)
{
    float x0 = p->x, y0 = p->y;
    rx = fabsf(rx);
    ry = fabsf(ry);
    if (!p->open) gfx_path_move(p, p->sx, p->sy), x0 = p->x, y0 = p->y;
    if (x0 == x && y0 == y) return;
    if (!(rx > 1e-6f) || !(ry > 1e-6f) || !gfx_finite(rx + ry + rotation)) {
        gfx_path_line(p, x, y);
        return;
    }
    float cosr = cosf(rotation), sinr = sinf(rotation);
    float dx = (x0 - x) * 0.5f, dy = (y0 - y) * 0.5f;
    float x1 = cosr * dx + sinr * dy, y1 = -sinr * dx + cosr * dy;
    float lambda = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry);
    if (lambda > 1) {
        float s = sqrtf(lambda);
        rx *= s;
        ry *= s;
    }
    float num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
    float den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
    float coef = den > 0 && num > 0 ? sqrtf(num / den) : 0;
    if (large == sweep) coef = -coef;
    float cxp = coef * rx * y1 / ry, cyp = -coef * ry * x1 / rx;
    float cx = cosr * cxp - sinr * cyp + (x0 + x) * 0.5f;
    float cy = sinr * cxp + cosr * cyp + (y0 + y) * 0.5f;
    float a0 = atan2f((y1 - cyp) / ry, (x1 - cxp) / rx);
    float a1 = atan2f((-y1 - cyp) / ry, (-x1 - cxp) / rx);
    float da = a1 - a0;
    if (sweep && da < 0) da += 2 * GFX_PI;
    if (!sweep && da > 0) da -= 2 * GFX_PI;
    if (!gfx_finite(cx + cy + a0 + da)) {
        gfx_path_line(p, x, y);
        return;
    }
    arc_sweep(p, cx, cy, rx, ry, rotation, a0, da);
    /* End exactly where the data says, so that later segments join cleanly. */
    if (p->npts >= 2 && !p->failed) {
        p->pts[p->npts - 2] = p->x = x;
        p->pts[p->npts - 1] = p->y = y;
    }
}

void gfx_path_rect(gfx_path *p, gfx_rectf r)
{
    gfx_path_move(p, r.x, r.y);
    gfx_path_line(p, r.x + r.w, r.y);
    gfx_path_line(p, r.x + r.w, r.y + r.h);
    gfx_path_line(p, r.x, r.y + r.h);
    gfx_path_close(p);
}

#define KAPPA 0.5522847498f

void gfx_path_rrect(gfx_path *p, gfx_rectf r, float radius)
{
    float x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    float rad = GFX_MIN(radius, GFX_MIN(r.w, r.h) * 0.5f);
    if (!(rad > 0)) { gfx_path_rect(p, r); return; }
    float k = rad * (1 - KAPPA);
    gfx_path_move(p, x0 + rad, y0);
    gfx_path_line(p, x1 - rad, y0);
    gfx_path_cubic(p, x1 - k, y0, x1, y0 + k, x1, y0 + rad);
    gfx_path_line(p, x1, y1 - rad);
    gfx_path_cubic(p, x1, y1 - k, x1 - k, y1, x1 - rad, y1);
    gfx_path_line(p, x0 + rad, y1);
    gfx_path_cubic(p, x0 + k, y1, x0, y1 - k, x0, y1 - rad);
    gfx_path_line(p, x0, y0 + rad);
    gfx_path_cubic(p, x0, y0 + k, x0 + k, y0, x0 + rad, y0);
    gfx_path_close(p);
}

/* Each corner is two mirrored cubics meeting on the diagonal.  The first two
 * handles lie on the edge, so curvature starts at zero and (for these
 * constants) rises monotonically to 1.3 / radius at the diagonal, which is the
 * same point a circular corner passes through.  The corner needs 1.4 radius of
 * each edge; in tighter rectangles it blends towards the circular corner. */
void gfx_path_smooth_rrect(gfx_path *p, gfx_rectf r, float radius)
{
    float half = GFX_MIN(r.w, r.h) * 0.5f;
    if (!(radius > 0) || !(half > 0)) { gfx_path_rect(p, r); return; }
    float rad = GFX_MIN(radius, half);
    float t = (GFX_MIN(1.4f, half / rad) - 1.0f) / 0.4f;        /* 0 circle .. 1 smooth */
    if (t < 0.02f) { gfx_path_rrect(p, r, rad); return; }
    /* distances from the corner along the edge (u) and across it (v) */
    float e = rad * (1 + 0.4f * t), d = rad * 0.2928932f;
    float u1 = rad * (0.7347899f + (1.058934f - 0.7347899f) * t), v1 = 0;
    float u2 = rad * (0.4804226f + (0.5857864f - 0.4804226f) * t);
    float v2 = rad * 0.1053638f * (1 - t);
    float x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    /* corner position, direction along the incoming edge, direction across */
    const float c[4][6] = {{x1, y0, 1, 0, 0, 1}, {x1, y1, 0, 1, -1, 0},
                           {x0, y1, -1, 0, 0, -1}, {x0, y0, 0, -1, 1, 0}};
    gfx_path_move(p, x0 + e, y0);
    for (int i = 0; i < 4; i++) {
        float cx = c[i][0], cy = c[i][1], ax = c[i][2], ay = c[i][3], bx = c[i][4], by = c[i][5];
#define PT(u, v) cx - ax * (u) + bx * (v), cy - ay * (u) + by * (v)
        gfx_path_line(p, PT(e, 0));
        gfx_path_cubic(p, PT(u1, v1), PT(u2, v2), PT(d, d));
        gfx_path_cubic(p, PT(v2, u2), PT(v1, u1), PT(0, e));
#undef PT
    }
    gfx_path_close(p);
}

void gfx_path_ellipse(gfx_path *p, gfx_rectf b)
{
    float rx = b.w * 0.5f, ry = b.h * 0.5f, cx = b.x + rx, cy = b.y + ry;
    float kx = rx * KAPPA, ky = ry * KAPPA;
    gfx_path_move(p, cx + rx, cy);
    gfx_path_cubic(p, cx + rx, cy + ky, cx + kx, cy + ry, cx, cy + ry);
    gfx_path_cubic(p, cx - kx, cy + ry, cx - rx, cy + ky, cx - rx, cy);
    gfx_path_cubic(p, cx - rx, cy - ky, cx - kx, cy - ry, cx, cy - ry);
    gfx_path_cubic(p, cx + kx, cy - ry, cx + rx, cy - ky, cx + rx, cy);
    gfx_path_close(p);
}

/* Bounding box of all control points (curves lie inside their hull). */
gfx_rectf gfx_path_bounds(const gfx_path *p)
{
    gfx_rectf r = {0, 0, 0, 0};
    if (!p || p->failed || p->npts < 2) return r;
    float x0 = p->pts[0], y0 = p->pts[1], x1 = x0, y1 = y0;
    for (int i = 2; i < p->npts; i += 2) {
        x0 = GFX_MIN(x0, p->pts[i]);
        x1 = GFX_MAX(x1, p->pts[i]);
        y0 = GFX_MIN(y0, p->pts[i + 1]);
        y1 = GFX_MAX(y1, p->pts[i + 1]);
    }
    return gfx_rectf_make(x0, y0, x1 - x0, y1 - y0);
}

/* --- SVG path data -------------------------------------------------------------- */
/* The text is bounded by `end` and need not be terminated: SVG files hand
 * attribute values over in place. */
static void skip_sep(const char **s, const char *end)
{
    while (*s < end && (**s == ' ' || **s == '\t' || **s == '\n' || **s == '\r' || **s == ','))
        (*s)++;
}

static inline bool digit(const char *c, const char *end) { return c < end && *c >= '0' && *c <= '9'; }

bool gfx_parse_number(const char **s, const char *end, float *out)
{
    const char *c = *s;
    double v = 0, frac = 0.1;
    bool neg = false, digits = false;
    skip_sep(&c, end);
    if (c < end && (*c == '+' || *c == '-')) neg = *c++ == '-';
    for (; digit(c, end); c++, digits = true) v = v * 10 + (*c - '0');
    if (c < end && *c == '.')
        for (c++; digit(c, end); c++, digits = true, frac *= 0.1) v += (*c - '0') * frac;
    if (!digits) return false;
    if (c < end && (*c == 'e' || *c == 'E')
        && (digit(c + 1, end) || (c + 1 < end && (c[1] == '+' || c[1] == '-') && digit(c + 2, end)))) {
        bool eneg = false;
        int e = 0;
        c++;
        if (*c == '+' || *c == '-') eneg = *c++ == '-';
        for (; digit(c, end); c++) e = GFX_MIN(e * 10 + (*c - '0'), 400);
        for (; e > 0; e--) v = eneg ? v * 0.1 : v * 10;
    }
    *out = (float)(neg ? -v : v);
    *s = c;
    return gfx_finite(*out);
}

static bool parse_flag(const char **s, const char *end, bool *out)
{
    skip_sep(s, end);
    if (*s >= end || (**s != '0' && **s != '1')) return false;
    *out = *(*s)++ == '1';
    return true;
}

bool gfx_path_svg_n(gfx_path *p, const char *d, size_t len)
{
    const char *end = d + len;
    char cmd = 0, last = 0;
    float cx = 0, cy = 0;       /* previous control point for S and T */
    if (!p || !d) return false;
    for (;;) {
        float v[6], x = p->x, y = p->y;
        bool rel, large, sweep;
        skip_sep(&d, end);
        if (d >= end) break;
        if ((*d >= 'A' && *d <= 'Z') || (*d >= 'a' && *d <= 'z')) cmd = *d++;
        else if (!cmd || cmd == 'Z' || cmd == 'z') return false;
        if (!p->open && cmd != 'M' && cmd != 'm') x = p->sx, y = p->sy;
        rel = cmd >= 'a';
#define NUM(i) if (!gfx_parse_number(&d, end, &v[i])) return false
        switch (cmd | 0x20) {
        case 'm':
            NUM(0); NUM(1);
            if (rel) v[0] += x, v[1] += y;
            gfx_path_move(p, v[0], v[1]);
            cmd = rel ? 'l' : 'L';      /* further pairs are lines */
            break;
        case 'l':
            NUM(0); NUM(1);
            if (rel) v[0] += x, v[1] += y;
            gfx_path_line(p, v[0], v[1]);
            break;
        case 'h':
            NUM(0);
            gfx_path_line(p, rel ? x + v[0] : v[0], y);
            break;
        case 'v':
            NUM(0);
            gfx_path_line(p, x, rel ? y + v[0] : v[0]);
            break;
        case 'c':
            for (int i = 0; i < 6; i++) { NUM(i); if (rel) v[i] += i & 1 ? y : x; }
            gfx_path_cubic(p, v[0], v[1], v[2], v[3], v[4], v[5]);
            cx = v[2], cy = v[3];
            break;
        case 's':
            for (int i = 0; i < 4; i++) { NUM(i); if (rel) v[i] += i & 1 ? y : x; }
            if (last != 'c' && last != 's') cx = x, cy = y;
            gfx_path_cubic(p, 2 * x - cx, 2 * y - cy, v[0], v[1], v[2], v[3]);
            cx = v[0], cy = v[1];
            break;
        case 'q':
            for (int i = 0; i < 4; i++) { NUM(i); if (rel) v[i] += i & 1 ? y : x; }
            gfx_path_quad(p, v[0], v[1], v[2], v[3]);
            cx = v[0], cy = v[1];
            break;
        case 't':
            NUM(0); NUM(1);
            if (rel) v[0] += x, v[1] += y;
            if (last != 'q' && last != 't') cx = x, cy = y;
            cx = 2 * x - cx, cy = 2 * y - cy;
            gfx_path_quad(p, cx, cy, v[0], v[1]);
            break;
        case 'a':
            NUM(0); NUM(1); NUM(2);
            if (!parse_flag(&d, end, &large) || !parse_flag(&d, end, &sweep)) return false;
            NUM(3); NUM(4);
            if (rel) v[3] += x, v[4] += y;
            gfx_path_arc_to(p, v[0], v[1], v[2] * (GFX_PI / 180.0f), large, sweep, v[3], v[4]);
            break;
        case 'z':
            gfx_path_close(p);
            break;
        default:
            return false;
        }
#undef NUM
        last = (char)(cmd | 0x20);
        if (p->failed) return false;
    }
    return !p->failed;
}

bool gfx_path_svg(gfx_path *p, const char *d)
{
    return d ? gfx_path_svg_n(p, d, strlen(d)) : false;
}

/* --- flattening ----------------------------------------------------------------- */
static inline void apply(const gfx_matrix *m, const float *in, float *out, int n)
{
    for (int i = 0; i < n; i++) {
        float x = in[2 * i], y = in[2 * i + 1];
        if (m) {
            out[2 * i] = m->a * x + m->c * y + m->e;
            out[2 * i + 1] = m->b * x + m->d * y + m->f;
        } else out[2 * i] = x, out[2 * i + 1] = y;
    }
}

/* Curves become chords between points at equal parameter steps.  A chord
 * lies inside the curve by up to |B''| / (8 n^2); moving the inner points out
 * by two thirds of that makes the polygon enclose the same area as the curve
 * (so round shapes and the bowls of letters do not come out thin) and leaves
 * at most that distance to the true curve, which is what `tolerance` bounds. */
static int steps_for(float dd, float factor, float tolerance)
{
    float n = sqrtf(dd * factor / (tolerance * 1.5f));
    if (!(n < 500)) return 500;
    return n < 1 ? 1 : (int)n + 1;
}

void gfx_path_walk(const gfx_path *p, const gfx_matrix *m, float tolerance,
                   const struct gfx_sink *sink)
{
    const float *pt = p->pts;
    float cur[2] = {0, 0}, start[2] = {0, 0}, q[6];
    bool open = false;
    if (p->failed) return;
    for (int i = 0; i < p->ncmds; i++) {
        int cmd = p->cmds[i];
        if (cmd != GFX_CMD_MOVE && cmd != GFX_CMD_CLOSE && !open) {
            /* drawing continues from the start point after a close */
            sink->move(sink->ctx, start[0], start[1]);
            cur[0] = start[0], cur[1] = start[1];
            open = true;
        }
        switch (cmd) {
        case GFX_CMD_MOVE:
            apply(m, pt, cur, 1);
            pt += 2;
            start[0] = cur[0], start[1] = cur[1];
            sink->move(sink->ctx, cur[0], cur[1]);
            open = true;
            break;
        case GFX_CMD_LINE:
            apply(m, pt, cur, 1);
            pt += 2;
            sink->line(sink->ctx, cur[0], cur[1]);
            break;
        case GFX_CMD_QUAD: {
            apply(m, pt, q, 2);
            pt += 4;
            float ddx = cur[0] - 2 * q[0] + q[2], ddy = cur[1] - 2 * q[1] + q[3];
            int n = steps_for(sqrtf(ddx * ddx + ddy * ddy), 0.25f, tolerance);
            float ex = -ddx / (6 * (float)(n * n)), ey = -ddy / (6 * (float)(n * n));
            for (int k = 1; k < n; k++) {
                float t = (float)k / (float)n, u = 1 - t;
                sink->line(sink->ctx, u * u * cur[0] + 2 * u * t * q[0] + t * t * q[2] + ex,
                           u * u * cur[1] + 2 * u * t * q[1] + t * t * q[3] + ey);
            }
            cur[0] = q[2], cur[1] = q[3];
            sink->line(sink->ctx, cur[0], cur[1]);
            break;
        }
        case GFX_CMD_CUBIC: {
            apply(m, pt, q, 3);
            pt += 6;
            float ax = cur[0] - 2 * q[0] + q[2], ay = cur[1] - 2 * q[1] + q[3];
            float bx = q[0] - 2 * q[2] + q[4], by = q[1] - 2 * q[3] + q[5];
            float dd = sqrtf(GFX_MAX(ax * ax + ay * ay, bx * bx + by * by));
            int n = steps_for(dd, 0.75f, tolerance);
            float scale = -0.5f / (float)(n * n);       /* B'' / 12 n^2 with B'' = 6 (...) */
            for (int k = 1; k < n; k++) {
                float t = (float)k / (float)n, u = 1 - t;
                float w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t, w3 = t * t * t;
                sink->line(sink->ctx,
                           w0 * cur[0] + w1 * q[0] + w2 * q[2] + w3 * q[4] + (u * ax + t * bx) * scale,
                           w0 * cur[1] + w1 * q[1] + w2 * q[3] + w3 * q[5] + (u * ay + t * by) * scale);
            }
            cur[0] = q[4], cur[1] = q[5];
            sink->line(sink->ctx, cur[0], cur[1]);
            break;
        }
        default:
            if (open) sink->close(sink->ctx);
            open = false;
            break;
        }
    }
}
