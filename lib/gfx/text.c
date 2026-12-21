/* Text: UTF-8, simple shaping (kerning, tabs, marks, fallback fonts), drawing
 * through the glyph cache, caret positions, wrapping and ellipsis. */
#include "internal.h"

/* --- UTF-8 ---------------------------------------------------------------------- */
uint32_t gfx_utf8_next(const char *text, int len, int *offset)
{
    const uint8_t *s = (const uint8_t *)text;
    int i = *offset;
    if (!text || i < 0 || (len >= 0 && i >= len) || !s[i]) return 0;
    uint32_t c = s[i], min;
    int more;
    *offset = i + 1;
    if (c < 0x80) return c;
    if (c >= 0xf0 && c < 0xf8) more = 3, min = 0x10000, c &= 7;
    else if (c >= 0xe0 && c < 0xf0) more = 2, min = 0x800, c &= 15;
    else if (c >= 0xc0 && c < 0xe0) more = 1, min = 0x80, c &= 31;
    else return 0xfffd;
    for (int k = 1; k <= more; k++) {
        /* a NUL or the end stops the sequence: both are not continuation bytes */
        if ((len >= 0 && i + k >= len) || (s[i + k] & 0xc0) != 0x80) return 0xfffd;
        c = c << 6 | (s[i + k] & 0x3f);
    }
    if (c < min || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) return 0xfffd;
    *offset = i + 1 + more;
    return c;
}

int gfx_utf8_prev(const char *text, int offset)
{
    if (!text || offset <= 0) return 0;
    int i = offset - 1;
    for (int k = 0; k < 3 && i > 0 && ((uint8_t)text[i] & 0xc0) == 0x80; k++) i--;
    return i;
}

int gfx_utf8_encode(uint32_t c, char out[4])
{
    if (c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) c = 0xfffd;
    if (c < 0x80) {
        out[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        out[0] = (char)(0xc0 | c >> 6);
        out[1] = (char)(0x80 | (c & 0x3f));
        return 2;
    }
    if (c < 0x10000) {
        out[0] = (char)(0xe0 | c >> 12);
        out[1] = (char)(0x80 | (c >> 6 & 0x3f));
        out[2] = (char)(0x80 | (c & 0x3f));
        return 3;
    }
    out[0] = (char)(0xf0 | c >> 18);
    out[1] = (char)(0x80 | (c >> 12 & 0x3f));
    out[2] = (char)(0x80 | (c >> 6 & 0x3f));
    out[3] = (char)(0x80 | (c & 0x3f));
    return 4;
}

/* --- shaping --------------------------------------------------------------------- */
static bool is_invisible(uint32_t c)
{
    return c < 0x20 || (c >= 0x7f && c < 0xa0) || c == 0xad || (c >= 0x200b && c <= 0x200f)
        || (c >= 0x202a && c <= 0x202e) || (c >= 0x2060 && c <= 0x2064) || c == 0xfeff
        || (c >= 0xfe00 && c <= 0xfe0f) || (c >= 0xe0100 && c <= 0xe01ef);
}
static bool is_mark(uint32_t c)
{
    return (c >= 0x300 && c <= 0x36f) || (c >= 0x483 && c <= 0x489) || (c >= 0x1ab0 && c <= 0x1aff)
        || (c >= 0x1dc0 && c <= 0x1dff) || (c >= 0x20d0 && c <= 0x20ff) || (c >= 0xfe20 && c <= 0xfe2f);
}
static bool is_space(uint32_t c) { return c == ' ' || c == '\t' || c == 0x3000 || c == 0x200b; }

struct shaper {
    gfx_font *font;
    float size;
    const char *text;
    int len, off;
    float x;                    /* pen position */
    gfx_font *base_font;        /* previous visible glyph, for kerning and marks */
    uint32_t base_glyph;
    float base_x, base_advance;
};
struct shaped {
    int start, end;             /* bytes */
    uint32_t cp, glyph;
    gfx_font *font;
    float x, dy, advance;       /* x, dy: where to draw; dy is upwards */
    bool visible, mark;
};

/* Font sizes beyond this are refused; it keeps all positions finite. */
static inline bool size_ok(float size) { return size > 0 && size <= 10000; }

static int text_length(const char *text, int len)
{
    if (!text) return 0;
    if (len < 0) {
        size_t n = strlen(text);
        return n > 0x7ffffff0 ? 0x7ffffff0 : (int)n;
    }
    return len;
}

static void shaper_init(struct shaper *s, gfx_font *f, float size, const char *text, int len)
{
    memset(s, 0, sizeof(*s));
    s->font = f;
    s->size = size;
    s->text = text;
    s->len = len;
}

static bool shape_next(struct shaper *s, struct shaped *g)
{
    g->start = s->off;
    g->cp = gfx_utf8_next(s->text, s->len, &s->off);
    g->end = s->off;
    g->x = s->x;
    g->dy = g->advance = 0;
    g->visible = g->mark = false;
    g->font = s->font;
    g->glyph = 0;
    if (!g->cp) return false;
    if (g->cp == '\t') {
        /* tab stops every eight spaces, measured from the start of the text */
        float tab = 8 * gfx_font_advance(s->font, gfx_font_glyph(s->font, ' '))
                    * gfx_font_scale(s->font, s->size);
        if (!(tab > 0)) tab = 4 * s->size;
        g->advance = ((float)gfx_ifloor(s->x / tab + 0.01f) + 1) * tab - s->x;
        s->x += g->advance;
        s->base_font = NULL;
        return true;
    }
    if (is_invisible(g->cp)) return true;       /* joiners, controls: ignored */
    g->font = gfx_font_resolve(s->font, g->cp, &g->glyph);
    float scale = gfx_font_scale(g->font, s->size), box[4];
    g->visible = true;
    if (is_mark(g->cp) && s->base_font) {
        /* No GPOS mark attachment: centre the mark on its base and keep it
         * clear of tall or deep base glyphs. */
        g->mark = true;
        if (gfx_font_glyph_box(g->font, g->glyph, box)) {
            float bscale = gfx_font_scale(s->base_font, s->size), bbox[4];
            float gap = 0.04f / gfx_font_scale(g->font, 1.0f);    /* font units */
            g->x = s->base_x + s->base_advance * 0.5f - (box[0] + box[2]) * 0.5f * scale;
            if (gfx_font_glyph_box(s->base_font, s->base_glyph, bbox)) {
                float top = bbox[3] * bscale / scale, bottom = bbox[1] * bscale / scale;
                if (box[1] > 0 && top + gap > box[1]) g->dy = (top + gap - box[1]) * scale;
                else if (box[3] < 0 && bottom - gap < box[3]) g->dy = (bottom - gap - box[3]) * scale;
            }
        }
        return true;
    }
    if (s->base_font == g->font && s->base_glyph)
        s->x += gfx_font_kerning(g->font, s->base_glyph, g->glyph) * scale;
    g->x = s->x;
    g->advance = gfx_font_advance(g->font, g->glyph) * scale;
    s->base_font = g->font;
    s->base_glyph = g->glyph;
    s->base_x = s->x;
    s->base_advance = g->advance;
    s->x += g->advance;
    return true;
}

float gfx_text_width(gfx_font *f, float size, const char *text, int len)
{
    struct shaper s;
    struct shaped g;
    if (!f || !text || !size_ok(size)) return 0;
    shaper_init(&s, f, size, text, text_length(text, len));
    while (shape_next(&s, &g)) {}
    return s.x;
}

/* --- drawing ----------------------------------------------------------------------- */
struct text_target {
    gfx_canvas *c;
    struct gfx_blit blit;
    gfx_rect clip;
    bool cached;                /* translation and uniform scale only */
    float scale;                /* device pixels per unit */
    int level;
};

static bool target_init(struct text_target *t, gfx_canvas *c, float size, gfx_color color)
{
    const struct gfx_state *st = gfx_top(c);
    const gfx_matrix *m = &st->matrix;
    if (!gfx_blit_init(&t->blit, c, color)) return false;
    t->c = c;
    t->clip = st->clip;
    t->scale = m->a;
    t->cached = m->b == 0 && m->c == 0 && m->a == m->d && m->a > 0 && size * m->a <= 160;
    int lum = (int)((54 * (color >> 16 & 255) + 183 * (color >> 8 & 255) + 19 * (color & 255)) >> 8);
    t->level = lum < 96 ? 0 : lum < 144 ? 1 : lum < 200 ? 2 : 3;
    return true;
}

static void draw_glyph(struct text_target *t, gfx_font *f, uint32_t glyph, float size, float x, float y)
{
    const gfx_matrix *m = &gfx_top(t->c)->matrix;
    if (t->cached) {
        struct gfx_glyph_bitmap bm;
        float dx = m->a * x + m->e, dy = m->d * y + m->f;
        if (!(dx > -1e6f && dx < 1e6f && dy > -1e6f && dy < 1e6f)) return;
        /* quarter pixel positions across, whole pixels down: stems stay sharp
         * and all lines of a paragraph look the same */
        int xq = gfx_ifloor(dx * 4 + 0.5f), ix = xq >> 2, iy = gfx_iround(dy);
        if (!gfx_font_bitmap(f, glyph, size * t->scale, xq & 3, t->level, &bm) || !bm.w) return;
        int x0 = ix + bm.left, y0 = iy + bm.top;
        for (int row = GFX_MAX(0, t->clip.y - y0); row < bm.h && y0 + row < t->clip.y + t->clip.h; row++)
            gfx_blit_clipped(&t->blit, t->clip, y0 + row, x0, bm.w, bm.data + (size_t)row * (size_t)bm.w, 255);
        return;
    }
    /* rotated, sheared or very large: fill the outline directly */
    struct gfx_path path;
    memset(&path, 0, sizeof(path));
    if (gfx_font_outline(f, glyph, gfx_font_scale(f, size), x, y, &path))
        gfx_fill_path_source(t->c, &path, m, &t->blit.src, GFX_NONZERO);
    gfx_path_free_data(&path);
}

static float draw_run(struct text_target *t, gfx_font *f, float size, float x, float y,
                      const char *text, int len)
{
    struct shaper s;
    struct shaped g;
    shaper_init(&s, f, size, text, len);
    while (shape_next(&s, &g))
        if (g.visible) draw_glyph(t, g.font, g.glyph, size, x + g.x, y - g.dy);
    return s.x;
}

float gfx_draw_text(gfx_canvas *c, gfx_font *f, float size, float x, float y,
                    const char *text, int len, gfx_color color)
{
    struct text_target t;
    if (!c || !f || !text || !size_ok(size) || !gfx_finite(x + y)) return 0;
    len = text_length(text, len);
    if (!target_init(&t, c, size, color)) return gfx_text_width(f, size, text, len);
    return draw_run(&t, f, size, x, y, text, len);
}

/* --- carets ------------------------------------------------------------------------- */
/* The caret before a character is where that character is drawn (after
 * kerning); marks and ignored characters belong to what precedes them. */
float gfx_text_x_at(gfx_font *f, float size, const char *text, int len, int index)
{
    struct shaper s;
    struct shaped g;
    if (!f || !text || !size_ok(size)) return 0;
    shaper_init(&s, f, size, text, text_length(text, len));
    while (shape_next(&s, &g))
        if (g.start >= index && !g.mark && (!is_invisible(g.cp) || g.cp == '\t')) return g.x;
    return s.x;
}

int gfx_text_index_at(gfx_font *f, float size, const char *text, int len, float x)
{
    struct shaper s;
    struct shaped g;
    int best = 0, start = 0;
    float left = 0;
    if (!f || !text || !size_ok(size)) return 0;
    len = text_length(text, len);
    shaper_init(&s, f, size, text, len);
    /* a caret may sit before every cluster and at the end */
    for (bool more = shape_next(&s, &g); more;) {
        start = g.start;
        left = g.x;
        do more = shape_next(&s, &g);
        while (more && (g.mark || (is_invisible(g.cp) && g.cp != '\t')));
        float right = more ? g.x : s.x;
        if (x < (left + right) * 0.5f) return start;
        best = more ? g.start : len;
    }
    return best;
}

/* --- wrapping ------------------------------------------------------------------------ */
typedef bool (*line_fn)(void *ctx, const gfx_text_line *line);

static bool breaks_after(uint32_t c) { return c == '-' || c == 0x2010 || c == 0x2013 || c == 0x2014; }

static int wrap(gfx_font *f, float size, const char *text, int len, float width, line_fn fn,
                void *ctx)
{
    int count = 0, pos = 0;
    bool trailing = false;      /* the text ended with a newline: one more empty line */
    while (pos < len || trailing) {
        struct shaper s;
        struct shaped g;
        gfx_text_line line = {pos, len - pos, 0};
        int brk_end = -1, brk_next = -1, next = len;
        float brk_width = 0;
        trailing = false;
        shaper_init(&s, f, size, text + pos, len - pos);
        while (shape_next(&s, &g)) {
            if (g.cp == '\n') {
                line.length = g.start;
                line.width = g.x;
                next = pos + g.end;
                trailing = next >= len;
                goto emit;
            }
            if (is_space(g.cp)) {
                /* a run of spaces hangs over the edge and is dropped at a break */
                if (brk_next != g.start || brk_end < 0) brk_end = g.start, brk_width = g.x;
                brk_next = g.end;
                continue;
            }
            if (g.visible && !g.mark && s.x > width + 0.01f && g.start > 0) {
                if (brk_end > 0 || (brk_end == 0 && brk_next > 0)) {
                    line.length = brk_end;
                    line.width = brk_width;
                    next = pos + brk_next;
                } else {
                    line.length = g.start;      /* a word longer than the line */
                    line.width = g.x;
                    next = pos + g.start;
                }
                goto emit;
            }
            if (breaks_after(g.cp)) brk_end = brk_next = g.end, brk_width = s.x;
        }
        line.length = len - pos;
        line.width = s.x;
        /* trailing spaces of the last line do not count either */
        if (brk_next == len - pos && brk_end >= 0 && brk_end < brk_next)
            line.length = brk_end, line.width = brk_width;
    emit:
        count++;
        if (fn && !fn(ctx, &line)) fn = NULL;
        pos = next;
    }
    return count;
}

struct store { gfx_text_line *lines; int max, n; };
static bool store_line(void *ctx, const gfx_text_line *line)
{
    struct store *s = ctx;
    if (s->n < s->max) s->lines[s->n++] = *line;
    return true;
}

int gfx_text_wrap(gfx_font *f, float size, const char *text, int len, float width,
                  gfx_text_line *lines, int max)
{
    struct store s = {lines, lines ? max : 0, 0};
    if (!f || !text || !size_ok(size)) return 0;
    if (!(width > 0)) width = 0;
    return wrap(f, size, text, text_length(text, len), width, store_line, &s);
}

/* --- ellipsis -------------------------------------------------------------------------- */
struct shortened {
    int head;                   /* bytes kept at the start */
    int tail;                   /* offset where the kept end starts, or len */
    bool cut;
    const char *dots;
    float head_width, dots_width, width;
};

static void shorten(gfx_font *f, float size, const char *text, int len, float width, bool middle,
                    struct shortened *out)
{
    struct shaper s;
    struct shaped g;
    float total = gfx_text_width(f, size, text, len);
    memset(out, 0, sizeof(*out));
    out->head = out->tail = len;
    out->head_width = out->width = total;
    if (total <= width + 0.01f) return;
    out->cut = true;
    out->dots = gfx_font_has_glyph(f, 0x2026) ? "\xe2\x80\xa6" : "...";
    out->dots_width = gfx_text_width(f, size, out->dots, -1);
    float room = width - out->dots_width, head_room = middle ? room * 0.5f : room;
    out->head = 0;
    out->head_width = 0;
    out->tail = len;
    if (room < 0) {             /* not even the dots fit */
        out->dots = "";
        out->dots_width = out->width = 0;
        return;
    }
    shaper_init(&s, f, size, text, len);
    float tail_width = 0;
    for (bool more = shape_next(&s, &g); more;) {
        int start = g.start;
        float left = g.x;
        do more = shape_next(&s, &g);
        while (more && (g.mark || (is_invisible(g.cp) && g.cp != '\t')));
        float right = more ? g.x : s.x;
        int end = more ? g.start : len;
        if (right <= head_room + 0.01f && start == out->head) {
            out->head = end;
            out->head_width = right;
        } else if (middle && out->tail == len && total - left <= room - out->head_width + 0.01f) {
            out->tail = start;
            tail_width = total - left;
        }
    }
    /* no blank before the dots */
    while (out->head > 0 && text[out->head - 1] == ' ') out->head--;
    out->head_width = gfx_text_width(f, size, text, out->head);
    out->width = out->head_width + out->dots_width + tail_width;
}

static float draw_shortened(struct text_target *t, gfx_font *f, float size, float x, float y,
                            const char *text, int len, const struct shortened *sh)
{
    float w = draw_run(t, f, size, x, y, text, sh->head);
    if (!sh->cut) return w;
    w += draw_run(t, f, size, x + w, y, sh->dots, (int)strlen(sh->dots));
    if (sh->tail < len) w += draw_run(t, f, size, x + w, y, text + sh->tail, len - sh->tail);
    return w;
}

float gfx_draw_text_ellipsis(gfx_canvas *c, gfx_font *f, float size, float x, float y, float width,
                             const char *text, int len, gfx_color color, bool middle)
{
    struct text_target t;
    struct shortened sh;
    if (!c || !f || !text || !size_ok(size) || !gfx_finite(x + y + width)) return 0;
    len = text_length(text, len);
    shorten(f, size, text, len, width, middle, &sh);
    if (!target_init(&t, c, size, color)) return sh.width;
    return draw_shortened(&t, f, size, x, y, text, len, &sh);
}

/* --- text boxes -------------------------------------------------------------------------- */
struct box_state {
    struct text_target *t;
    gfx_font *f;
    float size, line_height, first_baseline;
    gfx_rectf box;
    gfx_align align;
    const char *text;
    int len, limit, drawn;
    bool have;
    gfx_text_line pending;
};

static float aligned_x(const struct box_state *b, float width)
{
    if (b->align == GFX_ALIGN_CENTER) return b->box.x + (b->box.w - width) * 0.5f;
    if (b->align == GFX_ALIGN_RIGHT) return b->box.x + b->box.w - width;
    return b->box.x;
}

static void box_draw(struct box_state *b, bool last_with_more)
{
    const gfx_text_line *l = &b->pending;
    float y = b->first_baseline + (float)b->drawn * b->line_height;
    b->drawn++;
    if (!b->t) return;
    if (!last_with_more) {
        draw_run(b->t, b->f, b->size, aligned_x(b, l->width), y, b->text + l->start, l->length);
        return;
    }
    /* the rest of the paragraph, shortened to the box */
    int end = l->start;
    struct shortened sh;
    while (end < b->len && b->text[end] != '\n') end++;
    /* force the dots even if this paragraph happens to fit: more lines follow */
    shorten(b->f, b->size, b->text + l->start, end - l->start, b->box.w, false, &sh);
    if (!sh.cut) {
        static const char pad[] = "\xe2\x80\xa6";
        sh.cut = true;
        sh.dots = gfx_font_has_glyph(b->f, 0x2026) ? pad : "...";
        sh.dots_width = gfx_text_width(b->f, b->size, sh.dots, -1);
        sh.width = sh.head_width + sh.dots_width;
        sh.tail = end - l->start;
    }
    draw_shortened(b->t, b->f, b->size, aligned_x(b, sh.width), y, b->text + l->start,
                   end - l->start, &sh);
}

static bool box_line(void *ctx, const gfx_text_line *line)
{
    struct box_state *b = ctx;
    if (!line->length && line->start >= b->len) return true;    /* after a final newline */
    if (b->have) {
        if (b->drawn + 1 >= b->limit) {
            box_draw(b, true);
            b->have = false;
            return false;
        }
        box_draw(b, false);
    }
    b->pending = *line;
    b->have = true;
    return true;
}

float gfx_draw_text_box(gfx_canvas *c, gfx_font *f, float size, gfx_rectf box, const char *text,
                        int len, gfx_color color, gfx_align align, float line_height, int max_lines)
{
    struct text_target t;
    struct box_state b;
    if (!f || !text || !size_ok(size) || !gfx_finite(box.x + box.y + box.w + box.h)) return 0;
    gfx_font_metrics m = gfx_font_measure(f, size);
    float natural = m.ascent + m.descent + m.line_gap;
    /* pixels; small values are multiples of the font size (1.4 = 140 %) */
    if (!(line_height > 0) || !gfx_finite(line_height)) line_height = (float)gfx_iceil(natural - 0.01f);
    else if (line_height < 4) line_height *= size;
    memset(&b, 0, sizeof(b));
    b.t = c && target_init(&t, c, size, color) ? &t : NULL;
    b.f = f;
    b.size = size;
    b.line_height = line_height;
    b.first_baseline = box.y + (line_height - (m.ascent + m.descent)) * 0.5f + m.ascent;
    b.box = box;
    b.align = align;
    b.text = text;
    b.len = text_length(text, len);
    b.limit = 0x7fffffff;
    float fit = box.h / line_height + 0.01f;
    if (box.h > 0 && fit < 1e6f) b.limit = GFX_MAX(1, gfx_ifloor(fit));
    if (max_lines > 0 && max_lines < b.limit) b.limit = max_lines;
    wrap(f, size, text, b.len, box.w > 0 ? box.w : 0, box_line, &b);
    if (b.have) box_draw(&b, false);
    return (float)b.drawn * line_height;
}
