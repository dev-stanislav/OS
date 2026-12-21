/* Stroking: turns a path into the outline of its stroke.
 *
 * Each subpath is flattened, then walked once along each side.  Outer corners
 * get the requested join; inner corners go through the vertex itself, which
 * overlaps harmlessly under the non-zero rule.  Nearly straight corners (the
 * joints of flattened curves) always use the mitre point, so curves cost two
 * points per segment whatever the join. */
#include "internal.h"

struct pt { float x, y; };

struct stroker {
    gfx_path *out;
    struct pt *pts;
    int n, cap;
    bool failed, closed, drew;
    float h, tol, eps2, miter_limit;
    gfx_cap cap_style;
    gfx_join join;
};

static void add_point(struct stroker *s, float x, float y)
{
    if (s->failed) return;
    if (s->n) {
        float dx = x - s->pts[s->n - 1].x, dy = y - s->pts[s->n - 1].y;
        if (dx * dx + dy * dy <= s->eps2) return;
    }
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 64;
        struct pt *bigger = cap > (1 << 22) ? NULL : realloc(s->pts, (size_t)cap * sizeof(*bigger));
        if (!bigger) {
            s->failed = true;
            return;
        }
        s->pts = bigger;
        s->cap = cap;
    }
    s->pts[s->n].x = x;
    s->pts[s->n].y = y;
    s->n++;
}

static void emit(struct stroker *s, bool *first, float x, float y)
{
    if (*first) gfx_path_move(s->out, x, y);
    else gfx_path_line(s->out, x, y);
    *first = false;
}

/* Arc around c from the direction (ax, ay) by `angle` (radius h), without the
 * first point.  The inner points lie a little outside the circle so that the
 * polygon has the area of the round shape instead of an inscribed one. */
static void arc(struct stroker *s, bool *first, struct pt c, float ax, float ay, float angle)
{
    float step = s->h > s->tol ? 2 * acosf(1 - s->tol / s->h) : GFX_PI;
    float steps = fabsf(angle) / step;          /* step may be 0 for huge radii */
    int n = steps < 255 ? (int)steps + 1 : 256;
    float da = angle / (float)n, cs = cosf(da), sn = sinf(da);
    float out = s->h * (1 + da * da / 12);
    for (int i = 0; i < n; i++) {
        float nx = ax * cs - ay * sn, ny = ax * sn + ay * cs;
        float r = i == n - 1 ? s->h : out;
        ax = nx, ay = ny;
        emit(s, first, c.x + ax * r, c.y + ay * r);
    }
}

/* Corner at p between segments with unit directions d0 and d1, on the side
 * given by `side` (+1 or -1). */
static void corner(struct stroker *s, bool *first, struct pt p, struct pt d0, struct pt d1,
                   float side)
{
    float h = s->h;
    struct pt n0 = {d0.y * side, -d0.x * side}, n1 = {d1.y * side, -d1.x * side};
    float cross = d0.x * d1.y - d0.y * d1.x, dot = d0.x * d1.x + d0.y * d1.y;
    if (dot > 0.985f) {         /* under 10 degrees: one point is enough */
        float k = h / (1 + dot);
        emit(s, first, p.x + (n0.x + n1.x) * k, p.y + (n0.y + n1.y) * k);
        return;
    }
    emit(s, first, p.x + n0.x * h, p.y + n0.y * h);
    if (cross * side <= 0 && !(s->join == GFX_JOIN_ROUND && dot < -0.9999f)) {
        emit(s, first, p.x, p.y);       /* inner side */
    } else if (s->join == GFX_JOIN_ROUND) {
        float angle = atan2f(n0.x * n1.y - n0.y * n1.x, dot);
        arc(s, first, p, n0.x, n0.y, angle);
        return;
    } else if (s->join == GFX_JOIN_MITER && dot > -0.9999f
               && 2 <= s->miter_limit * s->miter_limit * (1 + dot)) {
        float k = h / (1 + dot);
        emit(s, first, p.x + (n0.x + n1.x) * k, p.y + (n0.y + n1.y) * k);
    }
    emit(s, first, p.x + n1.x * h, p.y + n1.y * h);
}

/* End of an open subpath at p; d points out of the line, the outline arrives
 * on the side `n` and leaves on the opposite one. */
static void end_cap(struct stroker *s, bool *first, struct pt p, struct pt d, struct pt n)
{
    float h = s->h;
    emit(s, first, p.x + n.x * h, p.y + n.y * h);
    if (s->cap_style == GFX_CAP_SQUARE) {
        emit(s, first, p.x + (n.x + d.x) * h, p.y + (n.y + d.y) * h);
        emit(s, first, p.x + (d.x - n.x) * h, p.y + (d.y - n.y) * h);
    } else if (s->cap_style == GFX_CAP_ROUND) {
        arc(s, first, p, n.x, n.y, GFX_PI);
        return;
    }
    emit(s, first, p.x - n.x * h, p.y - n.y * h);
}

static struct pt direction(struct pt a, struct pt b)
{
    float dx = b.x - a.x, dy = b.y - a.y, len = sqrtf(dx * dx + dy * dy);
    struct pt d = {dx / len, dy / len};
    return d;
}

static void finish_subpath(struct stroker *s)
{
    struct pt *p = s->pts;
    int n = s->n;
    bool first = true;
    if (s->closed && n > 1) {
        float dx = p[0].x - p[n - 1].x, dy = p[0].y - p[n - 1].y;
        if (dx * dx + dy * dy <= s->eps2) n--;
    }
    if (n == 1) {               /* a dot: only caps make it visible */
        struct pt d = {1, 0}, nrm = {0, -1};
        if (s->cap_style == GFX_CAP_BUTT || (!s->drew && !s->closed)) goto done;
        end_cap(s, &first, p[0], d, nrm);
        d.x = -1, nrm.y = 1;
        end_cap(s, &first, p[0], d, nrm);
        gfx_path_close(s->out);
        goto done;
    }
    if (n < 2 || s->failed) goto done;
    if (s->closed && n > 2) {
        for (int i = 0; i < n; i++)
            corner(s, &first, p[i], direction(p[(i + n - 1) % n], p[i]),
                   direction(p[i], p[(i + 1) % n]), 1);
        gfx_path_close(s->out);
        first = true;
        for (int i = n - 1; i >= 0; i--)
            corner(s, &first, p[i], direction(p[(i + 1) % n], p[i]),
                   direction(p[i], p[(i + n - 1) % n]), 1);
        gfx_path_close(s->out);
        goto done;
    }
    /* forward along one side, around the end, back along the other */
    for (int i = 1; i < n - 1; i++)
        corner(s, &first, p[i], direction(p[i - 1], p[i]), direction(p[i], p[i + 1]), 1);
    struct pt d = direction(p[n - 2], p[n - 1]), nrm = {d.y, -d.x};
    end_cap(s, &first, p[n - 1], d, nrm);
    for (int i = n - 2; i > 0; i--)
        corner(s, &first, p[i], direction(p[i + 1], p[i]), direction(p[i], p[i - 1]), 1);
    d = direction(p[1], p[0]);
    nrm.x = d.y, nrm.y = -d.x;
    end_cap(s, &first, p[0], d, nrm);
    gfx_path_close(s->out);
done:
    s->n = 0;
    s->closed = s->drew = false;
}

static void sink_move(void *ctx, float x, float y)
{
    struct stroker *s = ctx;
    finish_subpath(s);
    add_point(s, x, y);
}
static void sink_line(void *ctx, float x, float y)
{
    struct stroker *s = ctx;
    s->drew = true;
    add_point(s, x, y);
}
static void sink_close(void *ctx)
{
    struct stroker *s = ctx;
    struct pt start = {0, 0};
    bool have = s->n > 0;
    if (have) start = s->pts[0];
    s->closed = true;
    finish_subpath(s);
    if (have) add_point(s, start.x, start.y);   /* drawing may continue from here */
}

void gfx_stroke_outline(const gfx_path *p, gfx_path *out, float width, gfx_cap cap,
                        gfx_join join, float miter_limit, float scale)
{
    struct stroker s;
    const struct gfx_sink sink = {sink_move, sink_line, sink_close, &s};
    if (!p || !out || p->failed || !(width > 0) || !gfx_finite(width)) return;
    if (!(scale > 1e-6f) || !gfx_finite(scale)) scale = 1;
    memset(&s, 0, sizeof(s));
    s.out = out;
    s.h = width * 0.5f;
    s.tol = 0.03f / scale;
    s.eps2 = (0.002f / scale) * (0.002f / scale);
    s.miter_limit = miter_limit >= 1 ? miter_limit : 4;
    s.cap_style = cap;
    s.join = join;
    gfx_path_walk(p, NULL, 0.025f / scale, &sink);
    finish_subpath(&s);
    free(s.pts);
    if (s.failed) out->failed = true;
}
