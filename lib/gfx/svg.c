/* A subset of SVG for icons and illustrations: shapes, paths, groups,
 * transforms, opacity, solid and gradient paints, strokes, clip paths, use.
 * Not supported: text, CSS style sheets, filters, masks, patterns, dashes.
 *
 * The document is parsed once into a tree with resolved styles, so drawing is
 * only path filling.  The input is untrusted: nesting, element counts and
 * references are bounded. */
#include "internal.h"

#define MAX_DEPTH 48
#define MAX_NODES 200000
#define MAX_ATTRS 48
#define ID_LEN 48

enum { PAINT_NONE, PAINT_COLOR, PAINT_CURRENT, PAINT_GRADIENT };
struct paint { uint8_t kind; gfx_color color; int gradient; uint8_t fallback; };

enum { NODE_GROUP, NODE_SHAPE, NODE_USE };
struct node {
    uint8_t kind, cap, join, rule;
    bool hidden;                /* defs, symbol: only reachable through use */
    int next, child, last;      /* siblings and children, -1 = none */
    int clip, target;           /* clip path index; use: node index */
    gfx_matrix matrix;
    float opacity, fill_opacity, stroke_opacity, stroke_width, miter;
    struct paint fill, stroke;
    gfx_color color;            /* what currentColor inherits to, if set */
    bool has_color;
    gfx_path *path;
    char id[ID_LEN], href[ID_LEN];
};

/* gradient.set: bit i for coordinate v[i], then these */
enum { G_UNITS = 128, G_TRANSFORM = 256, G_SPREAD = 512 };
struct gradient {
    char id[ID_LEN], href[ID_LEN];
    bool radial, user_space;
    unsigned set;               /* which attributes were given */
    float v[5];                 /* x1 y1 x2 y2 / cx cy r fx fy */
    int spread;
    gfx_matrix matrix;
    gfx_stop *stops;
    int nstops;
};

struct clip { char id[ID_LEN]; gfx_path *path; };

struct gfx_svg {
    float width, height, vx, vy, vw, vh;
    bool stretch;
    struct node *nodes;
    int nnodes, node_cap;
    struct gradient *gradients;
    int ngradients, gradient_cap;
    struct clip *clips;
    int nclips, clip_cap;
};

/* --- small parsers ------------------------------------------------------------- */
struct str { const char *p; int n; };

static bool str_is(struct str s, const char *lit)
{
    int n = (int)strlen(lit);
    return s.n == n && !memcmp(s.p, lit, (size_t)n);
}
static struct str trim(struct str s)
{
    while (s.n && (unsigned char)s.p[0] <= ' ') s.p++, s.n--;
    while (s.n && (unsigned char)s.p[s.n - 1] <= ' ') s.n--;
    return s;
}
static void copy_id(char out[ID_LEN], struct str s)
{
    int n = GFX_MIN(s.n, ID_LEN - 1);
    memcpy(out, s.p, (size_t)n);
    out[n] = 0;
}

static bool number(const char **p, const char *end, float *out)
{
    return gfx_parse_number(p, end, out);
}

/* A length; percentages are returned as a fraction with *percent set. */
static float length(struct str s, float fallback, bool *percent)
{
    const char *p = s.p, *end = s.p + s.n;
    float v;
    if (percent) *percent = false;
    if (!number(&p, end, &v)) return fallback;
    struct str unit = trim((struct str){p, (int)(end - p)});
    if (str_is(unit, "%")) {
        if (percent) *percent = true;
        return v / 100;
    }
    if (str_is(unit, "pt")) return v * (96.0f / 72);
    if (str_is(unit, "pc")) return v * 16;
    if (str_is(unit, "mm")) return v * (96.0f / 25.4f);
    if (str_is(unit, "cm")) return v * (96.0f / 2.54f);
    if (str_is(unit, "in")) return v * 96;
    if (str_is(unit, "em") || str_is(unit, "rem")) return v * 16;
    return v;
}

static const struct { const char *name; uint32_t rgb; } named[] = {
    {"black", 0x000000}, {"white", 0xffffff}, {"red", 0xff0000}, {"green", 0x008000},
    {"blue", 0x0000ff}, {"yellow", 0xffff00}, {"cyan", 0x00ffff}, {"aqua", 0x00ffff},
    {"magenta", 0xff00ff}, {"fuchsia", 0xff00ff}, {"gray", 0x808080}, {"grey", 0x808080},
    {"silver", 0xc0c0c0}, {"maroon", 0x800000}, {"olive", 0x808000}, {"lime", 0x00ff00},
    {"teal", 0x008080}, {"navy", 0x000080}, {"purple", 0x800080}, {"orange", 0xffa500},
    {"pink", 0xffc0cb}, {"brown", 0xa52a2a}, {"gold", 0xffd700}, {"indigo", 0x4b0082},
    {"violet", 0xee82ee}, {"coral", 0xff7f50}, {"salmon", 0xfa8072}, {"khaki", 0xf0e68c},
    {"crimson", 0xdc143c}, {"tomato", 0xff6347}, {"orchid", 0xda70d6}, {"plum", 0xdda0dd},
    {"tan", 0xd2b48c}, {"beige", 0xf5f5dc}, {"ivory", 0xfffff0}, {"lavender", 0xe6e6fa},
    {"turquoise", 0x40e0d0}, {"skyblue", 0x87ceeb}, {"steelblue", 0x4682b4},
    {"royalblue", 0x4169e1}, {"dodgerblue", 0x1e90ff}, {"lightgray", 0xd3d3d3},
    {"lightgrey", 0xd3d3d3}, {"darkgray", 0xa9a9a9}, {"darkgrey", 0xa9a9a9},
    {"dimgray", 0x696969}, {"dimgrey", 0x696969}, {"whitesmoke", 0xf5f5f5},
    {"gainsboro", 0xdcdcdc}, {"slategray", 0x708090}, {"slategrey", 0x708090},
    {"darkred", 0x8b0000}, {"darkgreen", 0x006400}, {"darkblue", 0x00008b},
    {"lightblue", 0xadd8e6}, {"lightgreen", 0x90ee90}, {"hotpink", 0xff69b4},
    {"deeppink", 0xff1493}, {"firebrick", 0xb22222}, {"chocolate", 0xd2691e},
    {"sienna", 0xa0522d}, {"peru", 0xcd853f}, {"goldenrod", 0xdaa520},
    {"forestgreen", 0x228b22}, {"seagreen", 0x2e8b57}, {"limegreen", 0x32cd32},
    {"darkorange", 0xff8c00}, {"orangered", 0xff4500}, {"midnightblue", 0x191970},
    {"darkslategray", 0x2f4f4f}, {"darkslategrey", 0x2f4f4f}, {"rebeccapurple", 0x663399},
};

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* false for values that are not a colour (none, url(...), garbage) */
static bool parse_color(struct str s, gfx_color *out)
{
    s = trim(s);
    if (s.n && s.p[0] == '#') {
        int d[8], n = s.n - 1;
        if (n != 3 && n != 4 && n != 6 && n != 8) return false;
        for (int i = 0; i < n; i++)
            if ((d[i] = hex_digit(s.p[1 + i])) < 0) return false;
        if (n <= 4) *out = GFX_RGBA(d[0] * 17, d[1] * 17, d[2] * 17, n == 4 ? d[3] * 17 : 255);
        else *out = GFX_RGBA(d[0] * 16 + d[1], d[2] * 16 + d[3], d[4] * 16 + d[5],
                             n == 8 ? d[6] * 16 + d[7] : 255);
        return true;
    }
    if (s.n > 4 && !memcmp(s.p, "rgb", 3)) {
        const char *p = s.p + 3, *end = s.p + s.n;
        float v[4] = {0, 0, 0, 1};
        if (p < end && *p == 'a') p++;
        if (p >= end || *p != '(') return false;
        p++;
        for (int i = 0; i < 4; i++) {
            if (!number(&p, end, &v[i])) {
                if (i < 3) return false;
                break;
            }
            if (p < end && *p == '%') v[i] = i < 3 ? v[i] * 2.55f : v[i] / 100, p++;
            while (p < end && (*p == ' ' || *p == ',' || *p == '/')) p++;
        }
        *out = GFX_RGBA(gfx_iround(GFX_CLAMP(v[0], 0.0f, 255.0f)), gfx_iround(GFX_CLAMP(v[1], 0.0f, 255.0f)),
                        gfx_iround(GFX_CLAMP(v[2], 0.0f, 255.0f)),
                        gfx_iround(GFX_CLAMP(v[3], 0.0f, 1.0f) * 255));
        return true;
    }
    if (str_is(s, "transparent")) {
        *out = 0;
        return true;
    }
    for (int i = 0; i < GFX_COUNT(named); i++)
        if (str_is(s, named[i].name)) {
            *out = 0xff000000u | named[i].rgb;
            return true;
        }
    return false;
}

static gfx_matrix parse_transform(struct str s)
{
    gfx_matrix m = {1, 0, 0, 1, 0, 0};
    const char *p = s.p, *end = s.p + s.n;
    for (int guard = 0; guard < 32; guard++) {
        while (p < end && ((unsigned char)*p <= ' ' || *p == ',')) p++;
        const char *name = p;
        while (p < end && ((*p | 0x20) >= 'a' && (*p | 0x20) <= 'z')) p++;
        struct str fn = {name, (int)(p - name)};
        while (p < end && (unsigned char)*p <= ' ') p++;
        if (!fn.n || p >= end || *p != '(') break;
        p++;
        float v[6] = {0, 0, 0, 0, 0, 0};
        int n = 0;
        while (n < 6 && number(&p, end, &v[n])) n++;
        while (p < end && *p != ')') p++;
        if (p < end) p++;
        gfx_matrix t = {1, 0, 0, 1, 0, 0};
        if (str_is(fn, "matrix") && n == 6) t = (gfx_matrix){v[0], v[1], v[2], v[3], v[4], v[5]};
        else if (str_is(fn, "translate") && n >= 1) t.e = v[0], t.f = v[1];
        else if (str_is(fn, "scale") && n >= 1) t.a = v[0], t.d = n > 1 ? v[1] : v[0];
        else if (str_is(fn, "rotate") && n >= 1) {
            float a = v[0] * (GFX_PI / 180), cs = cosf(a), sn = sinf(a);
            t = (gfx_matrix){cs, sn, -sn, cs, 0, 0};
            if (n >= 3) t.e = v[1] - cs * v[1] + sn * v[2], t.f = v[2] - sn * v[1] - cs * v[2];
        } else if (str_is(fn, "skewX") && n >= 1) t.c = tanf(v[0] * (GFX_PI / 180));
        else if (str_is(fn, "skewY") && n >= 1) t.b = tanf(v[0] * (GFX_PI / 180));
        else continue;
        m = gfx_matrix_multiply(&t, &m);        /* the rightmost applies first */
    }
    if (!gfx_finite(m.a + m.b + m.c + m.d + m.e + m.f)) m = (gfx_matrix){1, 0, 0, 1, 0, 0};
    return m;
}

/* --- XML ------------------------------------------------------------------------ */
struct attr { struct str name, value; };
struct tag {
    struct str name;
    struct attr attrs[MAX_ATTRS];
    int nattrs;
    struct str style;
    bool closing, self_closing;
};

/* Reads the next tag; false at the end of the document. */
static bool next_tag(const char **pp, const char *end, struct tag *t)
{
    const char *p = *pp;
    for (;;) {
        while (p < end && *p != '<') p++;
        if (p + 1 >= end) return false;
        if (p[1] == '!' || p[1] == '?') {
            /* comment, CDATA, doctype, processing instruction */
            const char *close = ">";
            if (end - p >= 4 && !memcmp(p, "<!--", 4)) close = "-->";
            else if (end - p >= 9 && !memcmp(p, "<![CDATA[", 9)) close = "]]>";
            else if (p[1] == '?') close = "?>";
            size_t n = strlen(close);
            int depth = 0;
            for (p += 2; p < end; p++) {
                if (n == 1 && *p == '[') depth++;       /* doctype internal subset */
                if (n == 1 && *p == ']') depth--;
                if ((size_t)(end - p) >= n && !memcmp(p, close, n) && depth <= 0) break;
            }
            if (p >= end) return false;
            p += n;
            continue;
        }
        break;
    }
    p++;
    memset(t, 0, sizeof(*t));
    if (p < end && *p == '/') t->closing = true, p++;
    const char *name = p;
    while (p < end && (unsigned char)*p > ' ' && *p != '>' && *p != '/') p++;
    t->name = (struct str){name, (int)(p - name)};
    for (int i = 0; i < t->name.n; i++)         /* drop a namespace prefix */
        if (t->name.p[i] == ':') {
            t->name.p += i + 1;
            t->name.n -= i + 1;
            break;
        }
    for (;;) {
        while (p < end && (unsigned char)*p <= ' ') p++;
        if (p >= end) return false;
        if (*p == '>') { p++; break; }
        if (*p == '/') { t->self_closing = true; p++; continue; }
        const char *an = p;
        while (p < end && (unsigned char)*p > ' ' && *p != '=' && *p != '>' && *p != '/') p++;
        struct str aname = {an, (int)(p - an)};
        while (p < end && (unsigned char)*p <= ' ') p++;
        struct str value = {p, 0};
        if (p < end && *p == '=') {
            p++;
            while (p < end && (unsigned char)*p <= ' ') p++;
            if (p < end && (*p == '"' || *p == '\'')) {
                char q = *p++;
                value.p = p;
                while (p < end && *p != q) p++;
                value.n = (int)(p - value.p);
                if (p < end) p++;
            } else {
                value.p = p;
                while (p < end && (unsigned char)*p > ' ' && *p != '>') p++;
                value.n = (int)(p - value.p);
            }
        } else if (!aname.n) p++;               /* stray character: skip it */
        if (str_is(aname, "xlink:href")) aname = (struct str){"href", 4};
        if (str_is(aname, "style")) t->style = value;
        else if (aname.n && t->nattrs < MAX_ATTRS) t->attrs[t->nattrs++] = (struct attr){aname, value};
    }
    *pp = p;
    return true;
}

/* A property: the style attribute wins over the presentation attribute. */
static bool prop(const struct tag *t, const char *name, struct str *out)
{
    const char *p = t->style.p, *end = p ? p + t->style.n : NULL;
    while (p && p < end) {
        const char *colon = memchr(p, ':', (size_t)(end - p));
        if (!colon) break;
        const char *semi = memchr(colon, ';', (size_t)(end - colon));
        if (!semi) semi = end;
        if (str_is(trim((struct str){p, (int)(colon - p)}), name)) {
            *out = trim((struct str){colon + 1, (int)(semi - colon - 1)});
            return true;
        }
        p = semi + 1;
    }
    for (int i = 0; i < t->nattrs; i++)
        if (str_is(t->attrs[i].name, name)) {
            *out = trim(t->attrs[i].value);
            return true;
        }
    return false;
}

static float prop_length(const struct tag *t, const char *name, float fallback)
{
    struct str s;
    return prop(t, name, &s) ? length(s, fallback, NULL) : fallback;
}

/* "url(#name)" -> name */
static bool url_ref(struct str s, struct str *name)
{
    s = trim(s);
    if (s.n < 6 || memcmp(s.p, "url(", 4)) return false;
    const char *p = s.p + 4, *end = s.p + s.n;
    while (p < end && (*p == ' ' || *p == '"' || *p == '\'')) p++;
    if (p >= end || *p != '#') return false;
    const char *start = ++p;
    while (p < end && *p != ')' && *p != '"' && *p != '\'' && *p != ' ') p++;
    *name = (struct str){start, (int)(p - start)};
    return name->n > 0;
}

/* --- building the tree ---------------------------------------------------------- */
struct style {
    struct paint fill, stroke;
    char fill_ref[ID_LEN], stroke_ref[ID_LEN];
    float fill_opacity, stroke_opacity, stroke_width, miter;
    uint8_t cap, join, rule;
    bool visible;
};

struct builder {
    gfx_svg *svg;
    bool failed;
    /* gradient references are resolved when the whole file has been read */
    struct { int node; bool stroke; char id[ID_LEN]; } *refs;
    int nrefs, ref_cap;
    struct { int node; char id[ID_LEN]; } *clip_refs;
    int nclip_refs, clip_ref_cap;
};

static void *grow(void *array, int *cap, int count, size_t item, bool *failed)
{
    if (count < *cap) return array;
    int bigger = *cap ? *cap * 2 : 16;
    void *p = realloc(array, (size_t)bigger * item);
    if (!p) {
        *failed = true;
        return array;
    }
    *cap = bigger;
    return p;
}

static int add_node(struct builder *b, int parent, int kind)
{
    gfx_svg *svg = b->svg;
    svg->nodes = grow(svg->nodes, &svg->node_cap, svg->nnodes, sizeof(struct node), &b->failed);
    if (b->failed || svg->nnodes >= MAX_NODES) {
        b->failed = true;
        return -1;
    }
    int i = svg->nnodes++;
    struct node *n = &svg->nodes[i];
    memset(n, 0, sizeof(*n));
    n->kind = (uint8_t)kind;
    n->next = n->child = n->last = n->clip = n->target = -1;
    n->matrix = (gfx_matrix){1, 0, 0, 1, 0, 0};
    n->opacity = 1;
    if (parent >= 0) {
        struct node *p = &svg->nodes[parent];
        if (p->last >= 0) svg->nodes[p->last].next = i;
        else p->child = i;
        p->last = i;
    }
    return i;
}

static void parse_paint(struct str s, struct paint *p, char ref[ID_LEN])
{
    struct str name;
    gfx_color c;
    s = trim(s);
    if (url_ref(s, &name)) {
        p->kind = PAINT_GRADIENT;
        p->gradient = -1;
        copy_id(ref, name);
        /* "url(#x) fallback" */
        const char *close = memchr(s.p, ')', (size_t)s.n);
        struct str rest = close ? trim((struct str){close + 1, (int)(s.p + s.n - close - 1)}) : (struct str){s.p, 0};
        p->fallback = PAINT_NONE;
        if (str_is(rest, "currentColor")) p->fallback = PAINT_CURRENT;
        else if (rest.n && parse_color(rest, &c)) p->fallback = PAINT_COLOR, p->color = c;
    } else if (str_is(s, "none")) p->kind = PAINT_NONE;
    else if (str_is(s, "currentColor") || str_is(s, "currentcolor")) p->kind = PAINT_CURRENT;
    else if (parse_color(s, &c)) p->kind = PAINT_COLOR, p->color = c;
}

static float prop_unit(const struct tag *t, const char *name, float fallback)
{
    struct str s;
    bool percent;
    if (!prop(t, name, &s)) return fallback;
    float v = length(s, fallback, &percent);
    return GFX_CLAMP(v, 0.0f, 1.0f);
}

/* Inherited properties of an element on top of its parent's. */
static void apply_style(const struct tag *t, struct style *st)
{
    struct str s;
    if (prop(t, "fill", &s)) parse_paint(s, &st->fill, st->fill_ref);
    if (prop(t, "stroke", &s)) parse_paint(s, &st->stroke, st->stroke_ref);
    st->fill_opacity = prop_unit(t, "fill-opacity", st->fill_opacity);
    st->stroke_opacity = prop_unit(t, "stroke-opacity", st->stroke_opacity);
    st->stroke_width = prop_length(t, "stroke-width", st->stroke_width);
    st->miter = prop_length(t, "stroke-miterlimit", st->miter);
    if (prop(t, "stroke-linecap", &s))
        st->cap = str_is(s, "round") ? GFX_CAP_ROUND : str_is(s, "square") ? GFX_CAP_SQUARE : GFX_CAP_BUTT;
    if (prop(t, "stroke-linejoin", &s))
        st->join = str_is(s, "round") ? GFX_JOIN_ROUND : str_is(s, "bevel") ? GFX_JOIN_BEVEL : GFX_JOIN_MITER;
    if (prop(t, "fill-rule", &s)) st->rule = str_is(s, "evenodd") ? GFX_EVENODD : GFX_NONZERO;
    if (prop(t, "visibility", &s)) st->visible = !str_is(s, "hidden") && !str_is(s, "collapse");
    if (prop(t, "display", &s) && str_is(s, "none")) st->visible = false;
}

static void rounded_rect(gfx_path *p, float x, float y, float w, float h, float rx, float ry)
{
    const float k = 0.4477152502f;      /* 1 - kappa */
    rx = GFX_MIN(rx, w * 0.5f);
    ry = GFX_MIN(ry, h * 0.5f);
    if (!(rx > 0) || !(ry > 0)) {
        gfx_path_rect(p, gfx_rectf_make(x, y, w, h));
        return;
    }
    gfx_path_move(p, x + rx, y);
    gfx_path_line(p, x + w - rx, y);
    gfx_path_cubic(p, x + w - rx * k, y, x + w, y + ry * k, x + w, y + ry);
    gfx_path_line(p, x + w, y + h - ry);
    gfx_path_cubic(p, x + w, y + h - ry * k, x + w - rx * k, y + h, x + w - rx, y + h);
    gfx_path_line(p, x + rx, y + h);
    gfx_path_cubic(p, x + rx * k, y + h, x, y + h - ry * k, x, y + h - ry);
    gfx_path_line(p, x, y + ry);
    gfx_path_cubic(p, x, y + ry * k, x + rx * k, y, x + rx, y);
    gfx_path_close(p);
}

/* The outline of a basic shape or path element; NULL if it draws nothing. */
static gfx_path *shape_path(const struct tag *t)
{
    gfx_path *p = gfx_path_create();
    struct str s;
    if (!p) return NULL;
    if (str_is(t->name, "path")) {
        /* a syntax error ends the path; what came before it is drawn */
        if (prop(t, "d", &s)) gfx_path_svg_n(p, s.p, (size_t)s.n);
    } else if (str_is(t->name, "rect")) {
        float w = prop_length(t, "width", 0), h = prop_length(t, "height", 0);
        float rx = prop_length(t, "rx", -1), ry = prop_length(t, "ry", -1);
        if (rx < 0) rx = ry;
        if (ry < 0) ry = rx;
        if (w > 0 && h > 0)
            rounded_rect(p, prop_length(t, "x", 0), prop_length(t, "y", 0), w, h, rx, ry);
    } else if (str_is(t->name, "circle") || str_is(t->name, "ellipse")) {
        float r = prop_length(t, "r", 0), rx = prop_length(t, "rx", r), ry = prop_length(t, "ry", r);
        float cx = prop_length(t, "cx", 0), cy = prop_length(t, "cy", 0);
        if (rx > 0 && ry > 0) gfx_path_ellipse(p, gfx_rectf_make(cx - rx, cy - ry, 2 * rx, 2 * ry));
    } else if (str_is(t->name, "line")) {
        gfx_path_move(p, prop_length(t, "x1", 0), prop_length(t, "y1", 0));
        gfx_path_line(p, prop_length(t, "x2", 0), prop_length(t, "y2", 0));
    } else if (prop(t, "points", &s)) {         /* polyline, polygon */
        const char *q = s.p, *end = s.p + s.n;
        float x, y;
        bool first = true;
        while (number(&q, end, &x) && number(&q, end, &y)) {
            if (first) gfx_path_move(p, x, y);
            else gfx_path_line(p, x, y);
            first = false;
        }
        if (!first && str_is(t->name, "polygon")) gfx_path_close(p);
    }
    if (p->failed || p->ncmds < 2) {
        gfx_path_destroy(p);
        return NULL;
    }
    return p;
}

static void append_path(gfx_path *to, const gfx_path *from, const gfx_matrix *m)
{
    const float *pt = from->pts;
    for (int i = 0; i < from->ncmds; i++) {
        float q[6];
        static const int counts[5] = {1, 1, 2, 3, 0};
        int n = counts[from->cmds[i]];
        for (int k = 0; k < n; k++) {
            q[k * 2] = m->a * pt[k * 2] + m->c * pt[k * 2 + 1] + m->e;
            q[k * 2 + 1] = m->b * pt[k * 2] + m->d * pt[k * 2 + 1] + m->f;
        }
        pt += n * 2;
        switch (from->cmds[i]) {
        case GFX_CMD_MOVE: gfx_path_move(to, q[0], q[1]); break;
        case GFX_CMD_LINE: gfx_path_line(to, q[0], q[1]); break;
        case GFX_CMD_QUAD: gfx_path_quad(to, q[0], q[1], q[2], q[3]); break;
        case GFX_CMD_CUBIC: gfx_path_cubic(to, q[0], q[1], q[2], q[3], q[4], q[5]); break;
        default: gfx_path_close(to); break;
        }
    }
}

static void parse_gradient(struct builder *b, const struct tag *t, bool radial)
{
    static const char *const lin[] = {"x1", "y1", "x2", "y2"}, *const rad[] = {"cx", "cy", "r", "fx", "fy"};
    gfx_svg *svg = b->svg;
    struct str s;
    svg->gradients = grow(svg->gradients, &svg->gradient_cap, svg->ngradients, sizeof(struct gradient),
                          &b->failed);
    if (b->failed) return;
    struct gradient *g = &svg->gradients[svg->ngradients++];
    memset(g, 0, sizeof(*g));
    g->radial = radial;
    g->matrix = (gfx_matrix){1, 0, 0, 1, 0, 0};
    if (prop(t, "id", &s)) copy_id(g->id, s);
    if (prop(t, "href", &s) && s.n > 1 && s.p[0] == '#') copy_id(g->href, (struct str){s.p + 1, s.n - 1});
    if (prop(t, "gradientUnits", &s)) g->user_space = str_is(s, "userSpaceOnUse"), g->set |= G_UNITS;
    if (prop(t, "gradientTransform", &s)) g->matrix = parse_transform(s), g->set |= G_TRANSFORM;
    if (prop(t, "spreadMethod", &s)) {
        g->spread = str_is(s, "reflect") ? GFX_SPREAD_REFLECT : str_is(s, "repeat") ? GFX_SPREAD_REPEAT
                                                                                     : GFX_SPREAD_PAD;
        g->set |= G_SPREAD;
    }
    for (int i = 0; i < (radial ? 5 : 4); i++)
        if (prop(t, radial ? rad[i] : lin[i], &s)) {
            g->v[i] = length(s, 0, NULL);
            g->set |= 1u << i;
        }
}

static void parse_stop(struct builder *b, const struct tag *t)
{
    gfx_svg *svg = b->svg;
    struct str s;
    if (!svg->ngradients) return;
    struct gradient *g = &svg->gradients[svg->ngradients - 1];
    if (g->nstops >= 256) return;
    gfx_stop *stops = realloc(g->stops, (size_t)(g->nstops + 1) * sizeof(*stops));
    if (!stops) {
        b->failed = true;
        return;
    }
    g->stops = stops;
    gfx_color c = 0xff000000u;
    float offset = 0, opacity = 1;
    if (prop(t, "offset", &s)) offset = length(s, 0, NULL);
    if (prop(t, "stop-color", &s)) parse_color(s, &c);
    opacity = prop_unit(t, "stop-opacity", 1);
    stops[g->nstops].offset = GFX_CLAMP(offset, 0.0f, 1.0f);
    stops[g->nstops].color = gfx_with_alpha(c, opacity);
    g->nstops++;
}

static int find_gradient(const gfx_svg *svg, const char *id)
{
    if (!id[0]) return -1;
    for (int i = 0; i < svg->ngradients; i++)
        if (!strcmp(svg->gradients[i].id, id)) return i;
    return -1;
}

/* Attributes and stops that a gradient does not set come from its href. */
static void resolve_gradients(gfx_svg *svg)
{
    for (int i = 0; i < svg->ngradients; i++) {
        struct gradient *g = &svg->gradients[i];
        int from = find_gradient(svg, g->href);
        for (int hops = 0; from >= 0 && from != i && hops < 8; hops++) {
            const struct gradient *o = &svg->gradients[from];
            if (!(g->set & G_UNITS) && (o->set & G_UNITS)) g->user_space = o->user_space, g->set |= G_UNITS;
            if (!(g->set & G_TRANSFORM) && (o->set & G_TRANSFORM)) g->matrix = o->matrix, g->set |= G_TRANSFORM;
            if (!(g->set & G_SPREAD) && (o->set & G_SPREAD)) g->spread = o->spread, g->set |= G_SPREAD;
            if (g->radial == o->radial)
                for (int k = 0; k < 5; k++)
                    if (!(g->set & 1u << k) && (o->set & 1u << k)) g->v[k] = o->v[k], g->set |= 1u << k;
            if (!g->nstops && o->nstops) {
                g->stops = malloc((size_t)o->nstops * sizeof(gfx_stop));
                if (g->stops) {
                    memcpy(g->stops, o->stops, (size_t)o->nstops * sizeof(gfx_stop));
                    g->nstops = o->nstops;
                }
            }
            from = find_gradient(svg, o->href);
        }
        /* defaults */
        if (g->radial) {
            for (int k = 0; k < 3; k++)
                if (!(g->set & 1u << k)) g->v[k] = 0.5f;
            if (!(g->set & 1u << 3)) g->v[3] = g->v[0];     /* focus = centre */
            if (!(g->set & 1u << 4)) g->v[4] = g->v[1];
        } else if (!(g->set & 1u << 2)) g->v[2] = 1;        /* x2 = 100% */
    }
}

gfx_svg *gfx_svg_parse(const char *data, size_t size)
{
    struct builder b;
    struct style styles[MAX_DEPTH];
    int parents[MAX_DEPTH], depth = 0, skip = 0, in_clip = -1, clip_depth = 0;
    const char *p = data, *end = data ? data + size : NULL;
    struct tag t;
    bool seen_root = false;
    gfx_svg *svg = data && size < 0x7ffffff0u ? malloc(sizeof(*svg)) : NULL;
    if (!svg) return NULL;
    memset(svg, 0, sizeof(*svg));
    memset(&b, 0, sizeof(b));
    b.svg = svg;
    memset(&styles[0], 0, sizeof(styles[0]));
    styles[0].fill.kind = PAINT_COLOR;
    styles[0].fill.color = 0xff000000u;
    styles[0].fill_opacity = styles[0].stroke_opacity = styles[0].stroke_width = 1;
    styles[0].miter = 4;
    styles[0].visible = true;
    parents[0] = add_node(&b, -1, NODE_GROUP);

    while (!b.failed && next_tag(&p, end, &t)) {
        if (t.closing) {
            if (skip) skip--;
            else if (depth > 0) {
                depth--;
                if (in_clip >= 0 && depth < clip_depth) in_clip = -1;
            }
            continue;
        }
        if (skip) {
            if (!t.self_closing) skip++;
            continue;
        }
        bool container = str_is(t.name, "g") || str_is(t.name, "svg") || str_is(t.name, "a")
            || str_is(t.name, "switch") || str_is(t.name, "defs") || str_is(t.name, "symbol");
        bool shape = str_is(t.name, "path") || str_is(t.name, "rect") || str_is(t.name, "circle")
            || str_is(t.name, "ellipse") || str_is(t.name, "line") || str_is(t.name, "polyline")
            || str_is(t.name, "polygon");
        struct str s;
        if (str_is(t.name, "linearGradient") || str_is(t.name, "radialGradient")) {
            parse_gradient(&b, &t, t.name.p[0] == 'r');
            /* stops follow as children; nothing else is expected inside */
            if (!t.self_closing) {
                struct tag c;
                int level = 1;
                while (level > 0 && !b.failed && next_tag(&p, end, &c)) {
                    if (c.closing) level--;
                    else {
                        if (level == 1 && str_is(c.name, "stop")) parse_stop(&b, &c);
                        if (!c.self_closing) level++;
                    }
                }
            }
            continue;
        }
        if (str_is(t.name, "clipPath")) {
            svg->clips = grow(svg->clips, &svg->clip_cap, svg->nclips, sizeof(struct clip), &b.failed);
            if (b.failed) break;
            struct clip *c = &svg->clips[svg->nclips];
            memset(c, 0, sizeof(*c));
            if (prop(&t, "id", &s)) copy_id(c->id, s);
            if (!(c->path = gfx_path_create())) {
                b.failed = true;
                break;
            }
            svg->nclips++;
            if (t.self_closing || depth + 1 >= MAX_DEPTH) continue;
            in_clip = svg->nclips - 1;
            clip_depth = depth + 1;
            styles[depth + 1] = styles[depth];
            parents[depth + 1] = parents[depth];
            depth++;
            continue;
        }
        if (!container && !shape && !str_is(t.name, "use")) {
            if (!t.self_closing) skip = 1;      /* unknown element: ignore its subtree */
            continue;
        }
        if (depth + 1 >= MAX_DEPTH) {
            if (!t.self_closing) skip = 1;
            continue;
        }
        struct style st = styles[depth];
        apply_style(&t, &st);
        gfx_matrix matrix = {1, 0, 0, 1, 0, 0};
        if (prop(&t, "transform", &s)) matrix = parse_transform(s);

        if (in_clip >= 0) {
            /* inside a clip path only the geometry matters */
            if (shape) {
                gfx_path *path = shape_path(&t);
                if (path) append_path(svg->clips[in_clip].path, path, &matrix);
                gfx_path_destroy(path);
            } else if (!t.self_closing) skip = 1;
            continue;
        }
        if (str_is(t.name, "svg") && !seen_root) {
            bool pw, ph;
            float w = -1, h = -1, vb[4];
            seen_root = true;
            if (prop(&t, "width", &s)) w = length(s, -1, &pw), w = pw ? -1 : w;
            if (prop(&t, "height", &s)) h = length(s, -1, &ph), h = ph ? -1 : h;
            if (prop(&t, "viewBox", &s)) {
                const char *q = s.p;
                if (number(&q, s.p + s.n, &vb[0]) && number(&q, s.p + s.n, &vb[1])
                    && number(&q, s.p + s.n, &vb[2]) && number(&q, s.p + s.n, &vb[3]) && vb[2] > 0 && vb[3] > 0)
                    svg->vx = vb[0], svg->vy = vb[1], svg->vw = vb[2], svg->vh = vb[3];
            }
            if (prop(&t, "preserveAspectRatio", &s) && s.n >= 4 && !memcmp(s.p, "none", 4)) svg->stretch = true;
            if (!(svg->vw > 0)) svg->vw = w > 0 ? w : 300, svg->vh = h > 0 ? h : 150;
            svg->width = w > 0 ? w : svg->vw;
            svg->height = h > 0 ? h : svg->vh;
        }
        int kind = shape ? NODE_SHAPE : container ? NODE_GROUP : NODE_USE;
        int index = add_node(&b, parents[depth], kind);
        if (index < 0) break;
        struct node *n = &svg->nodes[index];
        n->matrix = matrix;
        n->opacity = prop_unit(&t, "opacity", 1);
        n->hidden = !st.visible || str_is(t.name, "defs") || str_is(t.name, "symbol");
        if (prop(&t, "id", &s)) copy_id(n->id, s);
        if (prop(&t, "color", &s) && parse_color(s, &n->color)) n->has_color = true;
        if (prop(&t, "clip-path", &s)) {
            struct str name;
            if (url_ref(s, &name)) {
                b.clip_refs = grow(b.clip_refs, &b.clip_ref_cap, b.nclip_refs, sizeof(*b.clip_refs), &b.failed);
                if (b.failed) break;
                b.clip_refs[b.nclip_refs].node = index;
                copy_id(b.clip_refs[b.nclip_refs++].id, name);
            }
        }
        if (kind == NODE_USE) {
            if (prop(&t, "href", &s) && s.n > 1 && s.p[0] == '#')
                copy_id(n->href, (struct str){s.p + 1, s.n - 1});
            gfx_matrix shift = {1, 0, 0, 1, prop_length(&t, "x", 0), prop_length(&t, "y", 0)};
            n->matrix = gfx_matrix_multiply(&shift, &n->matrix);
            if (!t.self_closing) skip = 1;
            continue;
        }
        if (kind == NODE_SHAPE) {
            n->path = shape_path(&t);
            n->fill = st.fill, n->stroke = st.stroke;
            n->fill_opacity = st.fill_opacity, n->stroke_opacity = st.stroke_opacity;
            n->stroke_width = st.stroke_width, n->miter = st.miter;
            n->cap = st.cap, n->join = st.join, n->rule = st.rule;
            for (int k = 0; k < 2; k++) {
                const struct paint *paint = k ? &st.stroke : &st.fill;
                if (paint->kind != PAINT_GRADIENT) continue;
                b.refs = grow(b.refs, &b.ref_cap, b.nrefs, sizeof(*b.refs), &b.failed);
                if (b.failed) break;
                b.refs[b.nrefs].node = index;
                b.refs[b.nrefs].stroke = k;
                memcpy(b.refs[b.nrefs++].id, k ? st.stroke_ref : st.fill_ref, ID_LEN);
            }
            if (!t.self_closing) skip = 1;      /* animation children etc. */
            continue;
        }
        if (!t.self_closing) {
            depth++;
            styles[depth] = st;
            parents[depth] = index;
        }
    }
    if (b.failed || !seen_root) {
        free(b.refs);
        free(b.clip_refs);
        gfx_svg_destroy(svg);
        return NULL;
    }
    resolve_gradients(svg);
    for (int i = 0; i < b.nrefs; i++) {
        struct node *n = &svg->nodes[b.refs[i].node];
        struct paint *paint = b.refs[i].stroke ? &n->stroke : &n->fill;
        paint->gradient = find_gradient(svg, b.refs[i].id);
        if (paint->gradient < 0 || !svg->gradients[paint->gradient].nstops) paint->kind = paint->fallback;
    }
    for (int i = 0; i < b.nclip_refs; i++)
        for (int k = 0; k < svg->nclips; k++)
            if (!strcmp(svg->clips[k].id, b.clip_refs[i].id)) svg->nodes[b.clip_refs[i].node].clip = k;
    for (int i = 0; i < svg->nnodes; i++) {
        struct node *n = &svg->nodes[i];
        if (n->kind != NODE_USE || !n->href[0]) continue;
        for (int k = 0; k < svg->nnodes; k++)
            if (svg->nodes[k].id[0] && !strcmp(svg->nodes[k].id, n->href)) {
                n->target = k;
                break;
            }
    }
    free(b.refs);
    free(b.clip_refs);
    return svg;
}

gfx_svg *gfx_svg_load(const char *path)
{
    size_t size;
    char *data = gfx_read_file(path, &size, 16u << 20);
    if (!data) return NULL;
    gfx_svg *svg = gfx_svg_parse(data, size);
    free(data);
    return svg;
}

void gfx_svg_destroy(gfx_svg *svg)
{
    if (!svg) return;
    for (int i = 0; i < svg->nnodes; i++) gfx_path_destroy(svg->nodes[i].path);
    for (int i = 0; i < svg->ngradients; i++) free(svg->gradients[i].stops);
    for (int i = 0; i < svg->nclips; i++) gfx_path_destroy(svg->clips[i].path);
    free(svg->nodes);
    free(svg->gradients);
    free(svg->clips);
    free(svg);
}

void gfx_svg_size(const gfx_svg *svg, float *width, float *height)
{
    if (width) *width = svg ? svg->width : 0;
    if (height) *height = svg ? svg->height : 0;
}

/* --- drawing ------------------------------------------------------------------------ */
struct draw {
    const gfx_svg *svg;
    gfx_color color;            /* currentColor */
    int work;                   /* nodes still allowed: use can multiply them */
};

static void draw_node(struct draw *d, gfx_canvas *c, int index, int depth, bool via_use);

/* Sets up the source for a paint; false if nothing is to be drawn. */
static bool paint_source(const struct draw *d, gfx_canvas *c, const struct node *n,
                         const struct paint *p, float opacity, struct gfx_gradient *g,
                         struct gfx_source *src)
{
    const gfx_matrix *m = &gfx_top(c)->matrix;
    float o = gfx_top(c)->opacity * opacity;
    int alpha = o >= 1 ? 255 : o > 0 ? gfx_iround(o * 255) : 0;
    memset(src, 0, sizeof(*src));
    src->alpha = 255;
    if (p->kind == PAINT_NONE || !alpha) return false;
    if (p->kind != PAINT_GRADIENT) {
        gfx_color col = p->kind == PAINT_CURRENT ? d->color : p->color;
        src->color = gfx_px_scale(gfx_premultiply(col), alpha);
        return src->color >> 24 != 0;
    }
    const struct gradient *gr = &d->svg->gradients[p->gradient];
    gfx_matrix local = gr->matrix, total;
    if (!gr->user_space) {
        /* the unit square is the bounding box of the shape */
        gfx_rectf box = gfx_path_bounds(n->path);
        gfx_matrix bm = {box.w, 0, 0, box.h, box.x, box.y};
        if (!(box.w > 0) || !(box.h > 0)) return false;
        local = gfx_matrix_multiply(&gr->matrix, &bm);
    }
    total = gfx_matrix_multiply(&local, m);
    bool ok;
    if (gr->radial)
        ok = gfx_gradient_radial(g, &total, (gfx_point){gr->v[0], gr->v[1]}, gr->v[2],
                                 (gfx_point){gr->v[3], gr->v[4]});
    else ok = gfx_gradient_linear(g, &total, (gfx_point){gr->v[0], gr->v[1]}, (gfx_point){gr->v[2], gr->v[3]});
    if (!ok || gr->nstops == 1) {
        /* degenerate vector or a single stop: a solid colour */
        src->color = gfx_px_scale(gfx_premultiply(gr->stops[gr->nstops - 1].color), alpha);
        return src->color >> 24 != 0;
    }
    gfx_gradient_stops(g, gr->stops, gr->nstops);
    g->spread = gr->spread;
    src->shade = gfx_gradient_shade;
    src->ctx = g;
    src->alpha = alpha;
    src->opaque = g->opaque;
    return true;
}

static void draw_shape(struct draw *d, gfx_canvas *c, const struct node *n)
{
    const gfx_matrix *m = &gfx_top(c)->matrix;
    struct gfx_gradient g;
    struct gfx_source src;
    if (!n->path) return;
    if (paint_source(d, c, n, &n->fill, n->fill_opacity, &g, &src))
        gfx_fill_path_source(c, n->path, m, &src, (gfx_fill_rule)n->rule);
    if (n->stroke_width > 0 && paint_source(d, c, n, &n->stroke, n->stroke_opacity, &g, &src)) {
        struct gfx_path outline;
        memset(&outline, 0, sizeof(outline));
        gfx_stroke_outline(n->path, &outline, n->stroke_width, (gfx_cap)n->cap, (gfx_join)n->join,
                           n->miter, gfx_sqrt(fabsf(m->a * m->d - m->b * m->c)));
        gfx_fill_path_source(c, &outline, m, &src, GFX_NONZERO);
        gfx_path_free_data(&outline);
    }
}

/* Does drawing this node with one opacity for everything need a layer?  Only
 * when more than one thing is painted: overlaps would otherwise show through. */
static bool needs_layer(const struct draw *d, const struct node *n)
{
    if (n->kind == NODE_SHAPE)
        return n->fill.kind != PAINT_NONE && n->stroke.kind != PAINT_NONE && n->stroke_width > 0;
    if (n->kind == NODE_USE) return n->target >= 0;
    return n->child >= 0 && (d->svg->nodes[n->child].next >= 0 || needs_layer(d, &d->svg->nodes[n->child]));
}

static void draw_content(struct draw *d, gfx_canvas *c, const struct node *n, int depth)
{
    if (n->kind == NODE_SHAPE) draw_shape(d, c, n);
    else if (n->kind == NODE_USE) {
        if (n->target >= 0) draw_node(d, c, n->target, depth + 1, true);
    } else
        for (int i = n->child; i >= 0; i = d->svg->nodes[i].next) draw_node(d, c, i, depth + 1, false);
}

static void draw_node(struct draw *d, gfx_canvas *c, int index, int depth, bool via_use)
{
    const struct node *n = &d->svg->nodes[index];
    if (depth > MAX_DEPTH || d->work-- <= 0 || (n->hidden && !via_use) || !(n->opacity > 0)) return;
    gfx_color saved = d->color;
    if (n->has_color) d->color = n->color;
    gfx_save(c);
    struct gfx_state *st = gfx_top(c);
    st->matrix = gfx_matrix_multiply(&n->matrix, &st->matrix);
    if (n->clip >= 0) gfx_clip_path(c, d->svg->clips[n->clip].path);
    gfx_rect clip = gfx_clip_bounds(c);
    if (gfx_rect_empty(clip)) goto out;
    if (n->opacity < 1 && needs_layer(d, n)) {
        /* group opacity: draw opaque into a layer, then blend the layer once */
        gfx_surface *layer = clip.w * (int64_t)clip.h <= (16 << 20) ? gfx_surface_create(clip.w, clip.h) : NULL;
        if (layer) {
            gfx_canvas lc;
            gfx_canvas_init(&lc, layer);
            lc.state[0].matrix = st->matrix;
            lc.state[0].matrix.e -= (float)clip.x;
            lc.state[0].matrix.f -= (float)clip.y;
            draw_content(d, &lc, n, depth);
            gfx_canvas_finish(&lc);
            st->matrix = (gfx_matrix){1, 0, 0, 1, 0, 0};
            gfx_set_opacity(c, n->opacity);
            gfx_draw_image(c, layer, NULL, gfx_rectf_make((float)clip.x, (float)clip.y, (float)clip.w,
                                                         (float)clip.h), GFX_NEAREST);
            gfx_surface_destroy(layer);
            goto out;
        }
    }
    gfx_set_opacity(c, n->opacity);
    draw_content(d, c, n, depth);
out:
    gfx_restore(c);
    d->color = saved;
}

void gfx_svg_draw(gfx_canvas *c, const gfx_svg *svg, gfx_rectf to, gfx_color color)
{
    if (!c || !svg || !svg->nnodes || !(to.w > 0) || !(to.h > 0) || !(svg->vw > 0) || !(svg->vh > 0)) return;
    struct draw d = {svg, color, 4 * svg->nnodes + 1000};
    float sx = to.w / svg->vw, sy = to.h / svg->vh;
    if (!svg->stretch) sx = sy = GFX_MIN(sx, sy);      /* xMidYMid meet */
    gfx_save(c);
    gfx_translate(c, to.x + (to.w - svg->vw * sx) * 0.5f, to.y + (to.h - svg->vh * sy) * 0.5f);
    gfx_scale_by(c, sx, sy);
    gfx_translate(c, -svg->vx, -svg->vy);
    draw_node(&d, c, 0, 0, false);
    gfx_restore(c);
}
