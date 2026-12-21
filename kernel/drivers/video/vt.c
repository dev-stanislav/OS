/* Terminal emulator core.  See vt.h. */
#include "vt.h"

#ifdef __MINIOS_KERNEL__
#include <kernel/string.h>
#else
#include <string.h>
#endif

enum state { GROUND, ESCAPE, ESCAPE_INTERMEDIATE, CSI, OSC, OSC_ESCAPE, STRING, STRING_ESCAPE };

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* --- Memory layout: line pointers, cells of both screens, flags ------------- */
size_t vt_memory_size(int cols, int rows)
{
    return 2 * (size_t)rows * sizeof(struct vt_cell *) +
           2 * (size_t)rows * (size_t)cols * sizeof(struct vt_cell) + (size_t)rows + (size_t)cols;
}
static struct vt_cell blank(const struct vt *vt)
{
    /* Erased cells keep the background colour (xterm's "bce"). */
    return (struct vt_cell){.ch = ' ', .fg = vt->cursor.fg, .bg = vt->cursor.bg};
}
static void clear_cells(struct vt *vt, int y, int x0, int x1)
{
    struct vt_cell cell = blank(vt), *line = vt->lines[y];
    x0 = clamp(x0, 0, vt->cols), x1 = clamp(x1, 0, vt->cols);
    if (x0 >= x1) return;
    /* Never leave half of a wide character behind. */
    if (x0 > 0 && (line[x0].attr & VT_WIDE_TAIL)) line[x0 - 1] = cell;
    if (x1 < vt->cols && (line[x1].attr & VT_WIDE_TAIL)) line[x1] = cell;
    for (int x = x0; x < x1; x++) line[x] = cell;
    vt->dirty[y] = 1;
}
static void clear_rows(struct vt *vt, int y0, int y1)
{
    for (int y = y0; y < y1; y++) clear_cells(vt, y, 0, vt->cols);
}
static void default_tabs(struct vt *vt)
{
    for (int x = 0; x < vt->cols; x++) vt->tabs[x] = x > 0 && x % 8 == 0;
}
static void attach_memory(struct vt *vt, void *mem, int cols, int rows)
{
    vt->cols = cols, vt->rows = rows;
    vt->main_lines = mem;
    vt->alt_lines = vt->main_lines + rows;
    struct vt_cell *cells = (struct vt_cell *)(vt->alt_lines + rows);
    for (int y = 0; y < rows; y++) {
        vt->main_lines[y] = cells + (size_t)y * (size_t)cols;
        vt->alt_lines[y] = cells + (size_t)(rows + y) * (size_t)cols;
    }
    vt->dirty = (uint8_t *)(cells + 2 * (size_t)rows * (size_t)cols);
    vt->tabs = vt->dirty + rows;
}
void vt_mark_all_dirty(struct vt *vt)
{
    for (int y = 0; y < vt->rows; y++) vt->dirty[y] = 1;
}

static const struct vt_cursor home_cursor = {
    .fg = VT_COLOR_DEFAULT, .bg = VT_COLOR_DEFAULT, .charset = {'B', 'B'},
};
void vt_reset(struct vt *vt)
{
    vt->modes = VT_MODE_AUTOWRAP | VT_MODE_CURSOR_VISIBLE;
    vt->cursor = vt->saved = vt->main_saved = home_cursor;
    vt->cursor_style = 0;
    vt->top = 0, vt->bottom = vt->rows;
    vt->state = GROUND;
    vt->utf8_left = 0;
    vt->last_char = 0;
    vt->lines = vt->alt_lines;
    clear_rows(vt, 0, vt->rows);
    vt->lines = vt->main_lines;
    clear_rows(vt, 0, vt->rows);
    vt->alternate = false;
    default_tabs(vt);
}
void vt_init(struct vt *vt, void *mem, int cols, int rows, const struct vt_callbacks *cb, void *ctx)
{
    static const struct vt_callbacks none;
    memset(vt, 0, sizeof(*vt));
    memset(mem, 0, vt_memory_size(cols, rows));
    vt->cb = cb ? cb : &none;
    vt->ctx = ctx;
    attach_memory(vt, mem, cols, rows);
    vt_reset(vt);
}

void vt_resize(struct vt *vt, void *mem, int cols, int rows)
{
    struct vt old = *vt;
    memset(mem, 0, vt_memory_size(cols, rows));
    attach_memory(vt, mem, cols, rows);
    /* Keep the cursor line visible: surplus lines leave at the top. */
    int skip = old.cursor.y >= rows ? old.cursor.y - rows + 1 : 0;
    if (!old.alternate && vt->cb->scrolled_out)
        for (int y = 0; y < skip; y++) vt->cb->scrolled_out(vt->ctx, old.lines[y], old.cols);
    for (int screen = 0; screen < 2; screen++) {
        struct vt_cell **from = screen ? old.alt_lines : old.main_lines;
        vt->lines = screen ? vt->alt_lines : vt->main_lines;
        clear_rows(vt, 0, rows);
        for (int y = 0; y < rows && y + skip < old.rows; y++) {
            int n = cols < old.cols ? cols : old.cols;
            memcpy(vt->lines[y], from[y + skip], (size_t)n * sizeof(struct vt_cell));
            if (vt->lines[y][n - 1].attr & VT_WIDE) vt->lines[y][n - 1] = blank(vt);
        }
    }
    vt->lines = old.alternate ? vt->alt_lines : vt->main_lines;
    vt->top = 0, vt->bottom = rows;
    struct vt_cursor *cursors[] = {&vt->cursor, &vt->saved, &vt->main_saved};
    for (int i = 0; i < 3; i++) {
        cursors[i]->x = clamp(cursors[i]->x, 0, cols - 1);
        cursors[i]->y = clamp(cursors[i]->y - skip, 0, rows - 1);
        cursors[i]->wrap_pending = false;
    }
    default_tabs(vt);
    vt_mark_all_dirty(vt);
}

/* --- Scrolling: rotates line pointers instead of copying cells ---------------- */
static void reverse(struct vt_cell **lines, int from, int to)
{
    for (to--; from < to; from++, to--) {
        struct vt_cell *swap = lines[from];
        lines[from] = lines[to];
        lines[to] = swap;
    }
}
static void rotate_up(struct vt *vt, int top, int bottom, int n)
{
    reverse(vt->lines, top, top + n);
    reverse(vt->lines, top + n, bottom);
    reverse(vt->lines, top, bottom);
    for (int y = top; y < bottom; y++) vt->dirty[y] = 1;
}
static void scroll_up(struct vt *vt, int top, int bottom, int n)
{
    n = clamp(n, 0, bottom - top);
    if (!n) return;
    if (top == 0 && !vt->alternate && vt->cb->scrolled_out)
        for (int y = 0; y < n; y++) vt->cb->scrolled_out(vt->ctx, vt->lines[y], vt->cols);
    rotate_up(vt, top, bottom, n);
    clear_rows(vt, bottom - n, bottom);
}
static void scroll_down(struct vt *vt, int top, int bottom, int n)
{
    n = clamp(n, 0, bottom - top);
    if (!n) return;
    rotate_up(vt, top, bottom, bottom - top - n);
    clear_rows(vt, top, top + n);
}

/* --- Cursor ---------------------------------------------------------------------- */
static void move_to(struct vt *vt, int x, int y)
{
    vt->cursor.x = clamp(x, 0, vt->cols - 1);
    vt->cursor.y = clamp(y, 0, vt->rows - 1);
    vt->cursor.wrap_pending = false;
}
/* Absolute addressing honours origin mode. */
static void move_origin(struct vt *vt, int x, int y)
{
    if (vt->cursor.origin) y = clamp(y + vt->top, vt->top, vt->bottom - 1);
    move_to(vt, x, y);
}
static void move_up(struct vt *vt, int n)
{
    int limit = vt->cursor.y >= vt->top ? vt->top : 0;
    move_to(vt, vt->cursor.x, clamp(vt->cursor.y - n, limit, vt->rows - 1));
}
static void move_down(struct vt *vt, int n)
{
    int limit = vt->cursor.y < vt->bottom ? vt->bottom - 1 : vt->rows - 1;
    move_to(vt, vt->cursor.x, clamp(vt->cursor.y + n, 0, limit));
}
static void index_down(struct vt *vt)           /* IND, LF */
{
    vt->cursor.wrap_pending = false;
    if (vt->cursor.y == vt->bottom - 1) scroll_up(vt, vt->top, vt->bottom, 1);
    else if (vt->cursor.y < vt->rows - 1) vt->cursor.y++;
}
static void index_up(struct vt *vt)             /* RI */
{
    vt->cursor.wrap_pending = false;
    if (vt->cursor.y == vt->top) scroll_down(vt, vt->top, vt->bottom, 1);
    else if (vt->cursor.y > 0) vt->cursor.y--;
}
static void tab(struct vt *vt, int n)
{
    int x = vt->cursor.x;
    for (; n > 0 && x < vt->cols - 1; n--)
        do x++; while (x < vt->cols - 1 && !vt->tabs[x]);
    for (; n < 0 && x > 0; n++)
        do x--; while (x > 0 && !vt->tabs[x]);
    move_to(vt, x, vt->cursor.y);
}

/* --- Printing ----------------------------------------------------------------------- */
struct range {
    uint32_t first, last;
};
static bool in_ranges(uint32_t c, const struct range *r, size_t n)
{
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (c > r[mid].last) lo = mid + 1;
        else if (c < r[mid].first) hi = mid;
        else return true;
    }
    return false;
}
int vt_char_width(uint32_t c)
{
    static const struct range zero[] = {
        {0x0300, 0x036f}, {0x0483, 0x0489}, {0x0591, 0x05bd}, {0x0610, 0x061a},
        {0x064b, 0x065f}, {0x1ab0, 0x1aff}, {0x1dc0, 0x1dff}, {0x200b, 0x200f},
        {0x202a, 0x202e}, {0x2060, 0x2064}, {0x20d0, 0x20ff}, {0xfe00, 0xfe0f},
        {0xfe20, 0xfe2f}, {0xfeff, 0xfeff}, {0xe0100, 0xe01ef},
    };
    static const struct range wide[] = {
        {0x1100, 0x115f}, {0x231a, 0x231b}, {0x2329, 0x232a}, {0x23e9, 0x23ec},
        {0x2e80, 0x303e}, {0x3041, 0x33ff}, {0x3400, 0x4dbf}, {0x4e00, 0x9fff},
        {0xa000, 0xa4cf}, {0xa960, 0xa97f}, {0xac00, 0xd7a3}, {0xf900, 0xfaff},
        {0xfe30, 0xfe6f}, {0xff00, 0xff60}, {0xffe0, 0xffe6}, {0x1f300, 0x1f64f},
        {0x1f680, 0x1f6ff}, {0x1f900, 0x1f9ff}, {0x20000, 0x3fffd},
    };
    if (c < 0x300) return 1;
    if (in_ranges(c, zero, sizeof(zero) / sizeof(zero[0]))) return 0;
    return in_ranges(c, wide, sizeof(wide) / sizeof(wide[0])) ? 2 : 1;
}
static void insert_blank(struct vt *vt, int n)
{
    int x = vt->cursor.x, y = vt->cursor.y;
    struct vt_cell *line = vt->lines[y];
    n = clamp(n, 0, vt->cols - x);
    if (!n) return;
    int last = vt->cols - n - 1;                /* its right half falls off */
    if (last >= x && (line[last].attr & VT_WIDE)) line[last] = blank(vt);
    memmove(line + x + n, line + x, (size_t)(vt->cols - x - n) * sizeof(*line));
    clear_cells(vt, y, x, x + n);
}
static void put_char(struct vt *vt, uint32_t c)
{
    static const uint16_t line_drawing[] = {    /* DEC special graphics ` .. ~ */
        0x25c6, 0x2592, 0x2409, 0x240c, 0x240d, 0x240a, 0x00b0, 0x00b1,
        0x2424, 0x240b, 0x2518, 0x2510, 0x250c, 0x2514, 0x253c, 0x23ba,
        0x23bb, 0x2500, 0x23bc, 0x23bd, 0x251c, 0x2524, 0x2534, 0x252c,
        0x2502, 0x2264, 0x2265, 0x03c0, 0x2260, 0x00a3, 0x00b7,
    };
    struct vt_cursor *cur = &vt->cursor;
    if (cur->charset[cur->shift] == '0' && c >= 0x60 && c <= 0x7e) c = line_drawing[c - 0x60];
    int width = vt_char_width(c);
    if (width == 0 || width > vt->cols) return;
    if (cur->wrap_pending || (width == 2 && cur->x == vt->cols - 1 && (vt->modes & VT_MODE_AUTOWRAP))) {
        cur->x = 0;
        index_down(vt);
    }
    if (width == 2 && cur->x == vt->cols - 1) cur->x--;
    if (vt->modes & VT_MODE_INSERT) insert_blank(vt, width);

    struct vt_cell *line = vt->lines[cur->y];
    int x = cur->x, end = x + width;
    if (x > 0 && (line[x].attr & VT_WIDE_TAIL)) line[x - 1] = blank(vt);
    if (end < vt->cols && (line[end].attr & VT_WIDE_TAIL)) line[end] = blank(vt);
    line[x] = (struct vt_cell){.ch = c, .fg = cur->fg, .bg = cur->bg, .attr = cur->attr};
    if (width == 2) {
        line[x + 1] = line[x];
        line[x].attr |= VT_WIDE;
        line[x + 1].ch = ' ';
        line[x + 1].attr |= VT_WIDE_TAIL;
    }
    vt->dirty[cur->y] = 1;
    vt->last_char = c;
    if (end < vt->cols) {
        cur->x = end;
    } else {
        cur->x = vt->cols - 1;
        cur->wrap_pending = vt->modes & VT_MODE_AUTOWRAP;
    }
}

/* --- Replies ---------------------------------------------------------------------------- */
static void reply(struct vt *vt, const char *text)
{
    if (vt->cb->reply) vt->cb->reply(vt->ctx, text, strlen(text));
}
static char *put_decimal(char *p, int v)
{
    char digits[12];
    int n = 0;
    do digits[n++] = (char)('0' + v % 10); while (v /= 10);
    while (n) *p++ = digits[--n];
    return p;
}
static void report_cursor(struct vt *vt, bool private)
{
    char text[32], *p = text;
    int y = vt->cursor.y - (vt->cursor.origin ? vt->top : 0);
    *p++ = '\033', *p++ = '[';
    if (private) *p++ = '?';
    p = put_decimal(p, y + 1);
    *p++ = ';';
    p = put_decimal(p, vt->cursor.x + 1);
    *p++ = 'R', *p = 0;
    reply(vt, text);
}

/* --- Modes ------------------------------------------------------------------------------- */
static void save_cursor(struct vt *vt) { vt->saved = vt->cursor; }
static void restore_cursor(struct vt *vt)
{
    vt->cursor = vt->saved;
    vt->cursor.x = clamp(vt->cursor.x, 0, vt->cols - 1);
    vt->cursor.y = clamp(vt->cursor.y, 0, vt->rows - 1);
}
static void set_alternate(struct vt *vt, bool on)
{
    if (vt->alternate == on) return;
    /* Each screen has its own saved cursor (DECSC). */
    if (on) vt->main_saved = vt->saved;
    else vt->saved = vt->main_saved;
    vt->alternate = on;
    vt->lines = on ? vt->alt_lines : vt->main_lines;
    vt_mark_all_dirty(vt);
}
static void set_mode_bit(struct vt *vt, uint32_t bit, bool on)
{
    if (on) vt->modes |= bit;
    else vt->modes &= ~bit;
}
static void private_mode(struct vt *vt, uint32_t mode, bool on)
{
    switch (mode) {
    case 1: set_mode_bit(vt, VT_MODE_APP_CURSOR, on); break;
    case 5:
        set_mode_bit(vt, VT_MODE_REVERSE_SCREEN, on);
        vt_mark_all_dirty(vt);
        break;
    case 6:
        vt->cursor.origin = on;
        move_origin(vt, 0, 0);
        break;
    case 7:
        set_mode_bit(vt, VT_MODE_AUTOWRAP, on);
        if (!on) vt->cursor.wrap_pending = false;
        break;
    case 25: set_mode_bit(vt, VT_MODE_CURSOR_VISIBLE, on); break;
    case 47: set_alternate(vt, on); break;
    case 1000: set_mode_bit(vt, VT_MODE_MOUSE_CLICK, on); break;
    case 1002: set_mode_bit(vt, VT_MODE_MOUSE_DRAG, on); break;
    case 1003: set_mode_bit(vt, VT_MODE_MOUSE_MOVE, on); break;
    case 1004: set_mode_bit(vt, VT_MODE_FOCUS, on); break;
    case 1006: set_mode_bit(vt, VT_MODE_MOUSE_SGR, on); break;
    case 1047:
        if (!on && vt->alternate) clear_rows(vt, 0, vt->rows);
        set_alternate(vt, on);
        break;
    case 1048:
        if (on) save_cursor(vt);
        else restore_cursor(vt);
        break;
    case 1049:
        if (on && !vt->alternate) {
            save_cursor(vt);
            set_alternate(vt, true);
            clear_rows(vt, 0, vt->rows);
        } else if (!on && vt->alternate) {
            set_alternate(vt, false);
            restore_cursor(vt);
        }
        break;
    case 2004: set_mode_bit(vt, VT_MODE_BRACKETED_PASTE, on); break;
    }
}
static void set_modes(struct vt *vt, bool on)
{
    for (int i = 0; i < vt->nparams; i++) {
        if (vt->private_marker == '?') private_mode(vt, vt->params[i], on);
        else if (vt->private_marker) continue;
        else if (vt->params[i] == 4) set_mode_bit(vt, VT_MODE_INSERT, on);
        else if (vt->params[i] == 20) set_mode_bit(vt, VT_MODE_NEWLINE, on);
    }
}

/* --- SGR ---------------------------------------------------------------------------------- */
/* Parses 5;n or 2;r;g;b (also with ':' and an optional colour space) starting
 * at params[*i] and leaves *i on the last parameter used. */
static bool extended_color(struct vt *vt, int *i, uint32_t *color)
{
    int at = *i + 1, left = vt->nparams - at;
    if (left < 1) return false;
    uint32_t kind = vt->params[at];
    if (kind == 5 && left >= 2) {
        *i = at + 1;
        if (vt->params[at + 1] > 255) return false;
        *color = VT_COLOR_INDEXED | vt->params[at + 1];
        return true;
    }
    if (kind != 2) return false;
    int count = 0;
    while (count < left - 1 && (vt->sub_params >> (at + 1 + count) & 1)) count++;
    int first = count >= 4 ? at + 2 : at + 1;   /* 38:2:<space>:r:g:b */
    if (vt->nparams - first < 3) {
        *i = vt->nparams - 1;
        return false;
    }
    *i = count ? at + count : first + 2;
    uint32_t r = vt->params[first], g = vt->params[first + 1], b = vt->params[first + 2];
    if (r > 255 || g > 255 || b > 255) return false;
    *color = r << 16 | g << 8 | b;
    return true;
}
static void select_graphic_rendition(struct vt *vt)
{
    struct vt_cursor *cur = &vt->cursor;
    for (int i = 0; i < vt->nparams; i++) {
        uint32_t p = vt->params[i], color;
        switch (p) {
        case 0:
            cur->attr = 0;
            cur->fg = cur->bg = VT_COLOR_DEFAULT;
            break;
        case 1: cur->attr |= VT_BOLD; break;
        case 2: cur->attr |= VT_DIM; break;
        case 3: cur->attr |= VT_ITALIC; break;
        case 4:
            cur->attr |= VT_UNDERLINE;
            if (i + 1 < vt->nparams && (vt->sub_params >> (i + 1) & 1)) {      /* 4:n style */
                if (vt->params[++i] == 0) cur->attr &= ~(uint32_t)VT_UNDERLINE;
            }
            break;
        case 21: cur->attr |= VT_UNDERLINE; break;
        case 5: case 6: cur->attr |= VT_BLINK; break;
        case 7: cur->attr |= VT_INVERSE; break;
        case 8: cur->attr |= VT_HIDDEN; break;
        case 9: cur->attr |= VT_STRIKE; break;
        case 22: cur->attr &= ~(uint32_t)(VT_BOLD | VT_DIM); break;
        case 23: cur->attr &= ~(uint32_t)VT_ITALIC; break;
        case 24: cur->attr &= ~(uint32_t)VT_UNDERLINE; break;
        case 25: cur->attr &= ~(uint32_t)VT_BLINK; break;
        case 27: cur->attr &= ~(uint32_t)VT_INVERSE; break;
        case 28: cur->attr &= ~(uint32_t)VT_HIDDEN; break;
        case 29: cur->attr &= ~(uint32_t)VT_STRIKE; break;
        case 38: if (extended_color(vt, &i, &color)) cur->fg = color; break;
        case 48: if (extended_color(vt, &i, &color)) cur->bg = color; break;
        case 58: extended_color(vt, &i, &color); break;         /* underline colour */
        case 39: cur->fg = VT_COLOR_DEFAULT; break;
        case 49: cur->bg = VT_COLOR_DEFAULT; break;
        default:
            if (p >= 30 && p <= 37) cur->fg = VT_COLOR_INDEXED | (p - 30);
            else if (p >= 40 && p <= 47) cur->bg = VT_COLOR_INDEXED | (p - 40);
            else if (p >= 90 && p <= 97) cur->fg = VT_COLOR_INDEXED | (p - 90 + 8);
            else if (p >= 100 && p <= 107) cur->bg = VT_COLOR_INDEXED | (p - 100 + 8);
        }
    }
}

/* --- Control sequences ----------------------------------------------------------------------- */
static void erase_display(struct vt *vt, uint32_t mode)
{
    int x = vt->cursor.x, y = vt->cursor.y;
    if (mode == 0) {
        clear_cells(vt, y, x, vt->cols);
        clear_rows(vt, y + 1, vt->rows);
    } else if (mode == 1) {
        clear_rows(vt, 0, y);
        clear_cells(vt, y, 0, x + 1);
    } else if (mode == 2) {
        clear_rows(vt, 0, vt->rows);
    }
}
static void delete_chars(struct vt *vt, int n)
{
    int x = vt->cursor.x, y = vt->cursor.y;
    struct vt_cell *line = vt->lines[y];
    n = clamp(n, 0, vt->cols - x);
    if (!n) return;
    clear_cells(vt, y, x, x + n);
    memmove(line + x, line + x + n, (size_t)(vt->cols - x - n) * sizeof(*line));
    clear_cells(vt, y, vt->cols - n, vt->cols);
}
static void soft_reset(struct vt *vt)
{
    int x = vt->cursor.x, y = vt->cursor.y;
    vt->modes = (vt->modes & ~(uint32_t)(VT_MODE_INSERT | VT_MODE_APP_CURSOR | VT_MODE_APP_KEYPAD)) |
                VT_MODE_CURSOR_VISIBLE | VT_MODE_AUTOWRAP;
    vt->cursor = vt->saved = home_cursor;
    vt->cursor.x = x, vt->cursor.y = y;
    vt->top = 0, vt->bottom = vt->rows;
}
static void csi_dispatch(struct vt *vt, char final)
{
    /* A missing or zero count means one. */
    int first = vt->nparams ? (int)vt->params[0] : 0;
    int second = vt->nparams > 1 ? (int)vt->params[1] : 0;
    int n = first ? first : 1;
    struct vt_cursor *cur = &vt->cursor;
    bool in_region = cur->y >= vt->top && cur->y < vt->bottom;

    if (vt->intermediate) {
        if (vt->intermediate == '!' && final == 'p') soft_reset(vt);
        else if (vt->intermediate == ' ' && final == 'q' && first <= 6) vt->cursor_style = (uint8_t)first;
        return;
    }
    if (vt->private_marker) {
        bool question = vt->private_marker == '?';
        if (final == 'h' || final == 'l') set_modes(vt, final == 'h');
        else if (vt->private_marker == '>' && final == 'c') reply(vt, "\033[>0;10;0c");
        else if (question && final == 'n' && first == 6) report_cursor(vt, true);
        /* Selective erase (?J, ?K) works like the plain one: nothing can be
         * protected.  Everything else is unknown. */
        if (!question || (final != 'J' && final != 'K')) return;
    }
    switch (final) {
    case '@': insert_blank(vt, n); cur->wrap_pending = false; break;
    case 'A': move_up(vt, n); break;
    case 'B': case 'e': move_down(vt, n); break;
    case 'C': case 'a': move_to(vt, cur->x + n, cur->y); break;
    case 'D': move_to(vt, cur->x - n, cur->y); break;
    case 'E': move_down(vt, n); move_to(vt, 0, cur->y); break;
    case 'F': move_up(vt, n); move_to(vt, 0, cur->y); break;
    case 'G': case '`': move_to(vt, n - 1, cur->y); break;
    case 'H': case 'f': move_origin(vt, (second ? second : 1) - 1, n - 1); break;
    case 'I': tab(vt, n); break;
    case 'J': erase_display(vt, (uint32_t)first); cur->wrap_pending = false; break;
    case 'K':
        if (first <= 2) clear_cells(vt, cur->y, first == 0 ? cur->x : 0, first == 1 ? cur->x + 1 : vt->cols);
        cur->wrap_pending = false;
        break;
    case 'L':
        if (in_region) scroll_down(vt, cur->y, vt->bottom, n), move_to(vt, 0, cur->y);
        break;
    case 'M':
        if (!in_region) break;
        /* Deleted lines are not history: hide them from the scrollback. */
        n = clamp(n, 1, vt->bottom - cur->y);
        rotate_up(vt, cur->y, vt->bottom, n);
        clear_rows(vt, vt->bottom - n, vt->bottom);
        move_to(vt, 0, cur->y);
        break;
    case 'P': delete_chars(vt, n); cur->wrap_pending = false; break;
    case 'S': scroll_up(vt, vt->top, vt->bottom, n); break;
    case 'T': if (vt->nparams <= 1) scroll_down(vt, vt->top, vt->bottom, n); break;
    case 'X': clear_cells(vt, cur->y, cur->x, cur->x + n); cur->wrap_pending = false; break;
    case 'Z': tab(vt, -n); break;
    case 'b':
        for (n = clamp(n, 0, vt->cols * vt->rows); n > 0 && vt->last_char; n--) put_char(vt, vt->last_char);
        break;
    case 'c': if (first == 0) reply(vt, "\033[?62;22c"); break;
    case 'd': move_origin(vt, cur->x, n - 1); break;
    case 'g':
        if (first == 0) vt->tabs[cur->x] = 0;
        else if (first == 3) memset(vt->tabs, 0, (size_t)vt->cols);
        break;
    case 'h': case 'l': set_modes(vt, final == 'h'); break;
    case 'm': select_graphic_rendition(vt); break;
    case 'n':
        if (first == 5) reply(vt, "\033[0n");
        else if (first == 6) report_cursor(vt, false);
        break;
    case 'r': {
        int top = n - 1, bottom = second ? clamp(second, 0, vt->rows) : vt->rows;
        if (top < bottom - 1) {
            vt->top = top, vt->bottom = bottom;
            move_origin(vt, 0, 0);
        }
        break;
    }
    case 's': save_cursor(vt); break;
    case 'u': restore_cursor(vt); break;
    }
}
static void escape_dispatch(struct vt *vt, char final)
{
    if (vt->intermediate == '(' || vt->intermediate == ')') {
        vt->cursor.charset[vt->intermediate == ')'] = final == '0' ? '0' : 'B';
        return;
    }
    if (vt->intermediate == '#' && final == '8') {      /* DECALN test pattern */
        vt->top = 0, vt->bottom = vt->rows;
        clear_rows(vt, 0, vt->rows);
        for (int y = 0; y < vt->rows; y++)
            for (int x = 0; x < vt->cols; x++) vt->lines[y][x].ch = 'E';
        move_to(vt, 0, 0);
        return;
    }
    if (vt->intermediate) return;
    switch (final) {
    case '7': save_cursor(vt); break;
    case '8': restore_cursor(vt); break;
    case '=': set_mode_bit(vt, VT_MODE_APP_KEYPAD, true); break;
    case '>': set_mode_bit(vt, VT_MODE_APP_KEYPAD, false); break;
    case 'D': index_down(vt); break;
    case 'E': vt->cursor.x = 0; index_down(vt); break;
    case 'H': vt->tabs[vt->cursor.x] = 1; break;
    case 'M': index_up(vt); break;
    case 'c': vt_reset(vt); break;
    }
}
static void osc_dispatch(struct vt *vt)
{
    vt->osc[vt->osc_len] = 0;
    char *text = vt->osc;
    if ((text[0] != '0' && text[0] != '2') || text[1] != ';') return;
    size_t n = strlen(text + 2);
    if (n >= sizeof(vt->title)) n = sizeof(vt->title) - 1;
    /* Do not keep half of a UTF-8 sequence. */
    while (n && text[2 + n] && ((uint8_t)text[2 + n] & 0xc0) == 0x80) n--;
    memcpy(vt->title, text + 2, n);
    vt->title[n] = 0;
    if (vt->cb->title) vt->cb->title(vt->ctx, vt->title);
}

/* --- Parser --------------------------------------------------------------------------------------- */
static void control(struct vt *vt, uint8_t c)
{
    switch (c) {
    case '\a': if (vt->cb->bell) vt->cb->bell(vt->ctx); break;
    case '\b': move_to(vt, vt->cursor.x - 1, vt->cursor.y); break;
    case '\t': tab(vt, 1); break;
    case '\n': case '\v': case '\f':
        if (vt->modes & VT_MODE_NEWLINE) vt->cursor.x = 0;
        index_down(vt);
        break;
    case '\r': move_to(vt, 0, vt->cursor.y); break;
    case 0x0e: vt->cursor.shift = 1; break;
    case 0x0f: vt->cursor.shift = 0; break;
    }
}
static void begin_sequence(struct vt *vt, enum state state)
{
    vt->state = state;
    vt->intermediate = vt->private_marker = 0;
    vt->nparams = 0;
    vt->sub_params = 0;
    vt->params[0] = 0;
    vt->osc_len = 0;
}
static void escape_byte(struct vt *vt, uint8_t c)
{
    if (c >= 0x20 && c <= 0x2f) {
        vt->intermediate = c;
        vt->state = ESCAPE_INTERMEDIATE;
    } else if (vt->state == ESCAPE && c == '[') {
        begin_sequence(vt, CSI);
    } else if (vt->state == ESCAPE && c == ']') {
        begin_sequence(vt, OSC);
    } else if (vt->state == ESCAPE && (c == 'P' || c == 'X' || c == '^' || c == '_')) {
        begin_sequence(vt, STRING);             /* DCS, SOS, PM, APC: ignored */
    } else {
        vt->state = GROUND;
        if (c < 0x7f) escape_dispatch(vt, (char)c);
    }
}
static void csi_byte(struct vt *vt, uint8_t c)
{
    if (c >= '0' && c <= '9') {
        if (!vt->nparams) vt->nparams = 1;
        uint32_t *p = &vt->params[vt->nparams - 1];
        *p = *p * 10 + (c - '0');
        if (*p > 65535) *p = 65535;
    } else if (c == ';' || c == ':') {
        if (!vt->nparams) vt->nparams = 1;
        if (vt->nparams < VT_MAX_PARAMS) {
            if (c == ':') vt->sub_params |= 1u << vt->nparams;
            vt->params[vt->nparams++] = 0;
        }
    } else if (c >= '<' && c <= '?') {
        vt->private_marker = c;
    } else if (c >= 0x20 && c <= 0x2f) {
        vt->intermediate = c;
    } else {
        vt->state = GROUND;
        if (c < 0x40 || c > 0x7e) return;
        if (!vt->nparams && (c == 'm' || c == 'J' || c == 'K' || c == 'c')) vt->nparams = 1;
        csi_dispatch(vt, (char)c);
    }
}
/* Returns true when a complete character is in vt->utf8. */
static bool decode_utf8(struct vt *vt, uint8_t c, bool *again)
{
    if (vt->utf8_left) {
        if ((c & 0xc0) != 0x80) {               /* truncated: c starts anew */
            vt->utf8_left = 0;
            vt->utf8 = 0xfffd;
            *again = true;
            return true;
        }
        vt->utf8 = vt->utf8 << 6 | (c & 0x3f);
        if (--vt->utf8_left) return false;
        if (vt->utf8 < vt->utf8_min || vt->utf8 > 0x10ffff || (vt->utf8 >= 0xd800 && vt->utf8 < 0xe000))
            vt->utf8 = 0xfffd;
        return true;
    }
    if (c < 0x80) vt->utf8 = c;
    else if (c >= 0xc2 && c < 0xe0) vt->utf8 = c & 0x1f, vt->utf8_left = 1, vt->utf8_min = 0x80;
    else if (c >= 0xe0 && c < 0xf0) vt->utf8 = c & 0x0f, vt->utf8_left = 2, vt->utf8_min = 0x800;
    else if (c >= 0xf0 && c < 0xf5) vt->utf8 = c & 0x07, vt->utf8_left = 3, vt->utf8_min = 0x10000;
    else vt->utf8 = 0xfffd;
    return !vt->utf8_left;
}
static void ground_byte(struct vt *vt, uint8_t c)
{
    bool again;
    do {
        again = false;
        if (!decode_utf8(vt, c, &again)) return;
        uint32_t ch = vt->utf8;
        if (ch < 0x20) {
            if (ch == 033) begin_sequence(vt, ESCAPE);
            else control(vt, (uint8_t)ch);
        } else if (ch != 0x7f && !(ch >= 0x80 && ch < 0xa0)) {
            put_char(vt, ch);
        }
    } while (again);
}
static void string_byte(struct vt *vt, uint8_t c)
{
    bool osc = vt->state == OSC || vt->state == OSC_ESCAPE;
    if (vt->state == OSC_ESCAPE || vt->state == STRING_ESCAPE) {
        if (osc && c == '\\') osc_dispatch(vt);
        vt->state = GROUND;
        if (c != '\\') {                        /* a new escape sequence */
            begin_sequence(vt, ESCAPE);
            escape_byte(vt, c);
        }
    } else if (c == 033) {
        vt->state = osc ? OSC_ESCAPE : STRING_ESCAPE;
    } else if (osc && c == '\a') {
        osc_dispatch(vt);
        vt->state = GROUND;
    } else if (osc && c >= 0x20 && vt->osc_len < sizeof(vt->osc) - 1) {
        vt->osc[vt->osc_len++] = (char)c;
    }
}
void vt_write(struct vt *vt, const char *data, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        uint8_t c = (uint8_t)data[i];
        if (vt->state == GROUND) {
            ground_byte(vt, c);
        } else if (c == 0x18 || c == 0x1a) {    /* CAN, SUB abort anything */
            vt->state = GROUND;
        } else if (vt->state >= OSC) {
            string_byte(vt, c);
        } else if (c == 033) {
            begin_sequence(vt, ESCAPE);
        } else if (c < 0x20) {
            control(vt, c);                     /* executed inside sequences */
        } else if (vt->state == CSI) {
            csi_byte(vt, c);
        } else {
            escape_byte(vt, c);
        }
    }
}

/* --- Colours ----------------------------------------------------------------------------------------- */
uint32_t vt_palette(unsigned index)
{
    static const uint32_t base[16] = {
        0x1c1f26, 0xe0565b, 0x7fb86a, 0xdfae57, 0x5a9ee6, 0xb57edc, 0x4fb3bf, 0xc9ced6,
        0x6b7280, 0xf27b7f, 0x9fd58a, 0xf2c979, 0x7fb8f5, 0xcfa0ee, 0x77d0da, 0xf5f7fa,
    };
    if (index < 16) return base[index];
    if (index < 232) {
        unsigned r = (index - 16) / 36, g = (index - 16) / 6 % 6, b = (index - 16) % 6;
        return (r ? r * 40 + 55 : 0) << 16 | (g ? g * 40 + 55 : 0) << 8 | (b ? b * 40 + 55 : 0);
    }
    unsigned grey = 8 + (index > 255 ? 23 : index - 232) * 10;
    return grey << 16 | grey << 8 | grey;
}
static uint32_t resolve(uint32_t color, bool bright, uint32_t fallback)
{
    if (color & VT_COLOR_DEFAULT) return fallback;
    if (!(color & VT_COLOR_INDEXED)) return color & 0xffffff;
    unsigned index = color & 0xff;
    return vt_palette(bright && index < 8 ? index + 8 : index);
}
void vt_cell_colors(const struct vt *vt, const struct vt_cell *cell, uint32_t default_fg,
                    uint32_t default_bg, uint32_t *fg, uint32_t *bg)
{
    uint32_t f = resolve(cell->fg, cell->attr & VT_BOLD, default_fg);
    uint32_t b = resolve(cell->bg, false, default_bg);
    if (cell->attr & VT_DIM)                    /* halfway to the background */
        f = ((f & 0xfefefe) >> 1) + ((b & 0xfefefe) >> 1);
    if (!(cell->attr & VT_INVERSE) != !(vt->modes & VT_MODE_REVERSE_SCREEN)) {
        uint32_t swap = f;
        f = b, b = swap;
    }
    if (cell->attr & VT_HIDDEN) f = b;
    *fg = f, *bg = b;
}
