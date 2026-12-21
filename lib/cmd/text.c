/* UTF-8, display width, columns and shell patterns. */
#include <cmd.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

uint32_t cmd_utf8_next(const char **text, const char *end)
{
    const unsigned char *s = (const unsigned char *)*text;
    size_t left = end - *text;
    int extra;
    uint32_t c, min;
    if (s[0] < 0x80) {
        *text += 1;
        return s[0];
    }
    if (s[0] >= 0xc2 && s[0] < 0xe0) extra = 1, c = s[0] & 0x1f, min = 0x80;
    else if (s[0] >= 0xe0 && s[0] < 0xf0) extra = 2, c = s[0] & 0x0f, min = 0x800;
    else if (s[0] >= 0xf0 && s[0] < 0xf5) extra = 3, c = s[0] & 0x07, min = 0x10000;
    else goto bad;
    if (left <= (size_t)extra) goto bad;
    for (int i = 1; i <= extra; i++) {
        if ((s[i] & 0xc0) != 0x80) goto bad;
        c = c << 6 | (s[i] & 0x3f);
    }
    if (c < min || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) goto bad;
    *text += 1 + extra;
    return c;
bad:
    *text += 1;
    return 0xfffd;
}

int cmd_utf8_put(char out[4], uint32_t c)
{
    if (c < 0x80) return out[0] = (char)c, 1;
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

int cmd_char_width(uint32_t c)
{
    static const uint32_t zero[][2] = {
        {0x0300, 0x036f}, {0x0483, 0x0489}, {0x0591, 0x05bd}, {0x0610, 0x061a},
        {0x064b, 0x065f}, {0x200b, 0x200f}, {0x20d0, 0x20ff}, {0xfe00, 0xfe0f},
        {0xfe20, 0xfe2f}, {0xfeff, 0xfeff},
    };
    static const uint32_t wide[][2] = {
        {0x1100, 0x115f}, {0x2e80, 0x303e}, {0x3041, 0x33ff}, {0x3400, 0x4dbf},
        {0x4e00, 0x9fff}, {0xa000, 0xa4cf}, {0xac00, 0xd7a3}, {0xf900, 0xfaff},
        {0xfe30, 0xfe6f}, {0xff00, 0xff60}, {0xffe0, 0xffe6}, {0x1f300, 0x1f64f},
        {0x1f680, 0x1f6ff}, {0x1f900, 0x1f9ff}, {0x20000, 0x3fffd},
    };
    if (c < 0x300) return c >= 0x20 && (c < 0x7f || c >= 0xa0);
    for (size_t i = 0; i < CMD_COUNT(zero); i++)
        if (c >= zero[i][0] && c <= zero[i][1]) return 0;
    for (size_t i = 0; i < CMD_COUNT(wide); i++)
        if (c >= wide[i][0] && c <= wide[i][1]) return 2;
    return 1;
}

int cmd_text_width(const char *s, size_t n)
{
    int width = 0;
    for (const char *end = s + n; s < end;) width += cmd_char_width(cmd_utf8_next(&s, end));
    return width;
}

void cmd_print_safe(FILE *out, const char *s, size_t n)
{
    for (const char *end = s + n; s < end;) {
        const char *start = s;
        uint32_t c = cmd_utf8_next(&s, end);
        if (c < 0x20 || (c >= 0x7f && c < 0xa0) || (c == 0xfffd && s == start + 1)) putc('?', out);
        else fwrite(start, 1, s - start, out);
    }
}

void cmd_columns(FILE *out, const struct cmd_cell *cells, size_t n, int width)
{
    enum { GAP = 2 };
    if (!n) return;
    size_t cols = 1;
    int *widths = cmd_alloc(n * sizeof(int));
    /* Most columns first; an entry needs at least 1 + GAP cells. */
    size_t max = (size_t)(width > 0 ? width : 1) / (1 + GAP) + 1;
    for (size_t try = max < n ? max : n; try > 1; try--) {
        size_t rows = (n + try - 1) / try, total = 0;
        if (rows > 1 && (n + rows - 1) / rows != try) continue;     /* same as fewer */
        for (size_t c = 0; c < try; c++) {
            widths[c] = 0;
            for (size_t i = c * rows; i < n && i < (c + 1) * rows; i++)
                if (cells[i].width > widths[c]) widths[c] = cells[i].width;
            total += widths[c] + (c + 1 < try ? GAP : 0);
        }
        if (total < (size_t)width) {
            cols = try;
            break;
        }
    }
    size_t rows = (n + cols - 1) / cols;
    for (size_t r = 0; r < rows; r++) {
        for (size_t i = r; i < n; i += rows) {
            fputs(cells[i].text, out);
            if (i + rows < n)
                for (int pad = widths[i / rows] + GAP - cells[i].width; pad > 0; pad--) putc(' ', out);
        }
        putc('\n', out);
    }
    free(widths);
}

/* --- patterns ------------------------------------------------------------------ */
static uint32_t fold(uint32_t c, int flags)
{
    if (!(flags & CMD_MATCH_NOCASE)) return c;
    if (c < 0x80) return tolower((int)c);
    if (c >= 0x410 && c < 0x430) return c + 0x20;       /* Cyrillic capitals */
    if (c >= 0x400 && c < 0x410) return c + 0x50;
    if (c >= 0xc0 && c < 0xdf && c != 0xd7) return c + 0x20;
    return c;
}

static bool in_class(const char *name, size_t n, uint32_t c)
{
    static const struct {
        const char *name;
        int (*test)(int);
    } classes[] = {
        {"alpha", isalpha}, {"digit", isdigit}, {"alnum", isalnum}, {"upper", isupper},
        {"lower", islower}, {"space", isspace}, {"blank", isblank}, {"punct", ispunct},
        {"print", isprint}, {"graph", isgraph}, {"cntrl", iscntrl}, {"xdigit", isxdigit},
    };
    if (c >= 0x80) return (n == 5 && !memcmp(name, "alpha", 5)) || (n == 5 && !memcmp(name, "alnum", 5));
    for (size_t i = 0; i < CMD_COUNT(classes); i++)
        if (strlen(classes[i].name) == n && !memcmp(name, classes[i].name, n)) return classes[i].test((int)c);
    return false;
}

/* `p` is after '['.  Returns the position after ']' or NULL when the bracket
 * is not closed, in which case '[' is an ordinary character. */
static const char *match_bracket(const char *p, const char *end, uint32_t c, int flags, bool *ok)
{
    bool negate = false, found = false, first = true;
    if (p < end && (*p == '!' || *p == '^')) negate = true, p++;
    c = fold(c, flags);
    for (;; first = false) {
        if (p >= end) return NULL;
        if (*p == ']' && !first) break;
        if (*p == '[' && p + 1 < end && p[1] == ':') {
            const char *close = strstr(p + 2, ":]");
            if (close) {
                if (in_class(p + 2, close - p - 2, c)) found = true;
                p = close + 2;
                continue;
            }
        }
        if (*p == '\\' && p + 1 < end) p++;
        uint32_t lo = cmd_utf8_next(&p, end), hi = lo;
        if (p + 1 < end && *p == '-' && p[1] != ']') {
            p++;
            if (*p == '\\' && p + 1 < end) p++;
            hi = cmd_utf8_next(&p, end);
        }
        if (c >= fold(lo, flags) && c <= fold(hi, flags)) found = true;
    }
    *ok = found != negate;
    return p + 1;
}

/* Iterative with one backtracking point per star: linear memory, no
 * exponential blow-up.  With PATHNAME a star never crosses a slash. */
bool cmd_match(const char *p, const char *s, int flags)
{
    const char *pend = p + strlen(p), *send = s + strlen(s), *start = s;
    const char *star_p = NULL, *star_s = NULL;
    for (;;) {
        bool leading = (flags & CMD_MATCH_PERIOD) && *s == '.' &&
                       (s == start || ((flags & CMD_MATCH_PATHNAME) && s[-1] == '/'));
        if (p < pend && *p == '*' && !leading) {
            while (p < pend && *p == '*') p++;
            star_p = p;
            star_s = s;
            continue;
        }
        if (s >= send) {
            while (p < pend && *p == '*') p++;
            if (p >= pend) return true;
            return false;               /* more text needed: no star can help */
        }
        if (p < pend) {
            const char *sn = s, *pn = p, *after = NULL;
            uint32_t c = cmd_utf8_next(&sn, send);
            bool ok = false;
            bool slash = (flags & CMD_MATCH_PATHNAME) && c == '/';
            if (*p == '?') ok = !slash && !leading, pn++;
            else if (*p == '[' && (after = match_bracket(p + 1, pend, c, flags, &ok))) {
                pn = after;
                if (slash || leading) ok = false;
            } else if (*p != '*') {
                if (*pn == '\\' && pn + 1 < pend) pn++;
                ok = fold(cmd_utf8_next(&pn, pend), flags) == fold(c, flags);
                /* Invalid bytes all decode to U+FFFD: compare them exactly. */
                if (ok && c == 0xfffd) ok = pn[-1] == sn[-1];
            }
            if (ok) {
                p = pn;
                s = sn;
                continue;
            }
        }
        if (!star_p || ((flags & CMD_MATCH_PATHNAME) && *star_s == '/')) return false;
        cmd_utf8_next(&star_s, send);
        s = star_s;
        p = star_p;
    }
}
