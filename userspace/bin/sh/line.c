/* The interactive line editor: UTF-8 text on one or more screen rows.
 *
 * Typing at the end of the line only writes the new characters; anything
 * else repaints from the prompt.  The terminal wraps long lines itself, and
 * the editor computes where that puts the cursor. */
#include "sh.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

struct editor {
    const char *prompt;
    struct cbuf text;
    size_t cursor;              /* byte offset */
    int cols;
    int row;                    /* screen row of the cursor; 0 = first */
    int history;                /* entry shown, or history_count() */
    char *draft;                /* the new line while browsing history */
    bool pasting;
    bool stale;                 /* text inserted but not painted yet */
};
static struct cbuf killed;      /* last Ctrl-K/U/W text, for Ctrl-Y */

static void out(const char *s, size_t n)
{
    cmd_write_all(1, s, n);
}

static void out_str(const char *s)
{
    out(s, strlen(s));
}

struct place {
    int row, col;               /* col == cols: waiting to wrap */
};

/* Moves `p` over text as the terminal would; skips escape sequences. */
static void walk(struct place *p, const char *s, const char *end, int cols)
{
    while (s < end) {
        if (*s == '\033' && s + 1 < end && s[1] == '[') {
            for (s += 2; s < end && !(*s >= 0x40 && *s < 0x7f); s++) {}
            if (s < end) s++;
            continue;
        }
        if (*s == '\n') {
            p->row++;
            p->col = 0;
            s++;
            continue;
        }
        int w = cmd_char_width(cmd_utf8_next(&s, end));
        if (p->col + w > cols) p->row++, p->col = 0;
        p->col += w;
    }
}

static struct place place_of(struct editor *e, size_t offset)
{
    struct place p = {0, 0};
    walk(&p, e->prompt, e->prompt + strlen(e->prompt), e->cols);
    walk(&p, e->text.s, e->text.s + offset, e->cols);
    return p;
}

/* Text as shown: control characters would confuse the terminal. */
static void out_text(const char *s, const char *end)
{
    struct cbuf b = {0};
    cbuf_reset(&b);
    while (s < end) {
        const char *start = s;
        uint32_t c = cmd_utf8_next(&s, end);
        if (c == '\n') cbuf_str(&b, "\n");
        else if (cmd_char_width(c) || c >= 0x300) cbuf_add(&b, start, s - start);
    }
    out(b.s, b.n);
    cbuf_free(&b);
}

static void move_cursor(struct editor *e, struct place from)
{
    char seq[48];
    struct place to = place_of(e, e->cursor);
    e->row = to.row;
    if (from.row == to.row && from.col == to.col) return;
    /* A cursor waiting to wrap has to be on the next row, column 0, if there
     * is text behind it; at the very end nothing is written. */
    if (to.col >= e->cols && e->cursor < e->text.n) to.row++, to.col = 0, e->row = to.row;
    if (to.row < from.row) snprintf(seq, sizeof(seq), "\033[%dA", from.row - to.row), out_str(seq);
    else if (to.row > from.row) snprintf(seq, sizeof(seq), "\033[%dB", to.row - from.row), out_str(seq);
    out_str("\r");
    if (to.col > 0) snprintf(seq, sizeof(seq), "\033[%dC", to.col), out_str(seq);
}

static void repaint(struct editor *e)
{
    char seq[32];
    e->stale = false;
    if (e->row > 0) snprintf(seq, sizeof(seq), "\033[%dA", e->row), out_str(seq);
    out_str("\r\033[J");
    const char *p = e->prompt, *nl;
    for (; (nl = strchr(p, '\n')); p = nl + 1) out(p, nl - p), out_str("\n");
    out_str(p);
    out_text(e->text.s, e->text.s + e->text.n);
    move_cursor(e, place_of(e, e->text.n));
}

static void refresh_size(struct editor *e)
{
    int rows;
    cmd_term_size(&rows, &e->cols);
    if (e->cols < 10) e->cols = 10;
}

/* --- editing -------------------------------------------------------------------------- */
static size_t previous(const struct editor *e, size_t at)
{
    if (at) do at--;
        while (at && ((unsigned char)e->text.s[at] & 0xc0) == 0x80);
    return at;
}

static size_t next(const struct editor *e, size_t at)
{
    if (at < e->text.n) do at++;
        while (at < e->text.n && ((unsigned char)e->text.s[at] & 0xc0) == 0x80);
    return at;
}

static bool in_word(char c)
{
    return is_name_char(c) || (unsigned char)c >= 0x80;
}

static size_t word_left(const struct editor *e, size_t at, bool blanks_only)
{
    while (at && (blanks_only ? strchr(" \t\n", e->text.s[at - 1]) != NULL : !in_word(e->text.s[at - 1]))) at--;
    while (at && (blanks_only ? !strchr(" \t\n", e->text.s[at - 1]) : in_word(e->text.s[at - 1]))) at--;
    return at;
}

static size_t word_right(const struct editor *e, size_t at)
{
    while (at < e->text.n && !in_word(e->text.s[at])) at++;
    while (at < e->text.n && in_word(e->text.s[at])) at++;
    return at;
}

static void insert(struct editor *e, const char *s, size_t n)
{
    cbuf_reserve(&e->text, n);
    memmove(e->text.s + e->cursor + n, e->text.s + e->cursor, e->text.n - e->cursor + 1);
    memcpy(e->text.s + e->cursor, s, n);
    e->text.n += n;
    e->cursor += n;
}

static void erase(struct editor *e, size_t from, size_t to, bool remember)
{
    if (from >= to) return;
    if (remember) {
        cbuf_reset(&killed);
        cbuf_add(&killed, e->text.s + from, to - from);
    }
    memmove(e->text.s + from, e->text.s + to, e->text.n - to + 1);
    e->text.n -= to - from;
    e->cursor = from;
}

static void replace_all(struct editor *e, const char *s)
{
    cbuf_reset(&e->text);
    cbuf_str(&e->text, s);
    e->cursor = e->text.n;
}

static void browse(struct editor *e, int direction)
{
    int target = e->history + direction;
    if (target < 0 || target > history_count()) return;
    if (e->history == history_count()) {
        free(e->draft);
        e->draft = cmd_strdup(e->text.s);
    }
    e->history = target;
    replace_all(e, target == history_count() ? e->draft : history_get(target));
    repaint(e);
}

/* Up and Down first move inside a command of several lines. */
static bool move_line(struct editor *e, int direction)
{
    size_t start = e->cursor, column;
    while (start && e->text.s[start - 1] != '\n') start--;
    column = e->cursor - start;
    if (direction < 0) {
        if (!start) return false;
        size_t above = start - 1;
        while (above && e->text.s[above - 1] != '\n') above--;
        e->cursor = above + column < start - 1 ? above + column : start - 1;
    } else {
        char *nl = strchr(e->text.s + e->cursor, '\n');
        if (!nl) return false;
        size_t below = nl + 1 - e->text.s, end = below + strcspn(e->text.s + below, "\n");
        e->cursor = below + column < end ? below + column : end;
    }
    while (e->cursor && ((unsigned char)e->text.s[e->cursor] & 0xc0) == 0x80) e->cursor--;
    return true;
}

/* Ctrl-R.  Returns the key that ended the search, to be handled normally. */
static int search(struct editor *e)
{
    struct cbuf query = {0}, prompt = {0};
    const char *old_prompt = e->prompt;
    char *old_text = cmd_strdup(e->text.s);
    int at = history_count(), key;
    bool found = true;
    cbuf_reset(&query);
    for (;;) {
        cbuf_reset(&prompt);
        cbuf_printf(&prompt, "(%ssearch) %s: ", found ? "" : "failed ", query.s);
        e->prompt = prompt.s;
        repaint(e);
        do key = cmd_read_key(0, -1);
        while (key == KEY_RESIZE && !sh.interrupted);
        int from = at;
        if (key == KEY_CTRL('R')) from = at - 1;
        else if ((key == 127 || key == '\b') && query.n) {
            do query.n--;
            while (query.n && ((unsigned char)query.s[query.n] & 0xc0) == 0x80);
            query.s[query.n] = 0;
            from = history_count() - 1;
        } else if (key >= ' ' && key != 127 && key < 0x110000) {
            char utf8[4];
            cbuf_add(&query, utf8, cmd_utf8_put(utf8, (uint32_t)key));
            if (from == history_count()) from--;
        } else {
            break;
        }
        found = false;
        for (int i = from; i >= 0 && query.n; i--) {
            const char *hit = strstr(history_get(i), query.s);
            if (!hit) continue;
            replace_all(e, history_get(i));
            e->cursor = hit - history_get(i);
            e->history = at = i;
            found = true;
            break;
        }
    }
    if (key == KEY_CTRL('G') || key == KEY_CTRL('C')) {
        replace_all(e, old_text);
        e->history = history_count();
        if (key == KEY_CTRL('G')) key = KEY_NONE;
    }
    if (key == 0x1b) key = KEY_NONE;
    e->prompt = old_prompt;
    repaint(e);
    free(old_text);
    cbuf_free(&query);
    cbuf_free(&prompt);
    return key;
}

/* --- completion --------------------------------------------------------------------------- */
static void list_candidates(struct editor *e, struct candidate *list, int n)
{
    struct cmd_cell *cells = cmd_alloc(n * sizeof(*cells));
    int rows, cols, shown = n > 200 ? 200 : n;
    cmd_term_size(&rows, &cols);
    size_t cursor = e->cursor;
    e->cursor = e->text.n;
    move_cursor(e, place_of(e, cursor));
    out_str("\n");
    for (int i = 0; i < shown; i++)
        cells[i] = (struct cmd_cell){list[i].label, cmd_text_width(list[i].label, strlen(list[i].label))};
    /* The terminal still translates "\n" (OPOST stays on in raw mode). */
    cmd_columns(stdout, cells, shown, cols);
    if (n > shown) printf("... and %d more\n", n - shown);
    fflush(stdout);
    free(cells);
    e->cursor = cursor;
    e->row = 0;
    repaint(e);
}

static void complete(struct editor *e, bool again)
{
    size_t start;
    struct candidate *list;
    int n = complete_line(e->text.s, e->cursor, &start, &list);
    if (!n) {
        out_str("\a");
        return;
    }
    size_t common = strlen(list[0].text);
    for (int i = 1; i < n; i++) {
        size_t k = 0;
        while (k < common && list[0].text[k] == list[i].text[k]) k++;
        common = k;
    }
    while (common && ((unsigned char)list[0].text[common] & 0xc0) == 0x80) common--;
    size_t old = e->cursor - start;
    if (common > old || (n == 1 && (common != old || memcmp(list[0].text, e->text.s + start, old)))) {
        erase(e, start, e->cursor, false);
        insert(e, list[0].text, common);
        repaint(e);
    } else if (n > 1) {
        if (again) list_candidates(e, list, n);
        else out_str("\a");
    }
    for (int i = 0; i < n; i++) {
        free(list[i].text);
        free(list[i].label);
    }
    free(list);
}

/* --- main loop ------------------------------------------------------------------------------- */
bool line_read(const char *prompt, struct cbuf *line)
{
    struct editor e = {.prompt = prompt, .history = history_count()};
    bool done = false, ok = true, tab = false;
    cbuf_reset(&e.text);
    if (!cmd_raw_begin(0)) return false;
    refresh_size(&e);
    /* Bracketed paste: pasted line breaks must not run half a command.  The
     * prompt is the last thing written, scripts that drive us rely on it. */
    out_str("\033[?2004h");
    repaint(&e);
    int key = KEY_NONE;
    while (!done) {
        if (key == KEY_NONE) key = cmd_read_key(0, -1);
        int k = key;
        bool was_tab = tab;
        key = KEY_NONE;
        tab = false;
        if (k == KEY_RESIZE) {
            if (sh.interrupted) {               /* kill -INT from outside */
                ok = false;
                break;
            }
            if (sh.pending) {
                cmd_raw_end();
                traps_run();
                cmd_raw_begin(0);
                if (sh.unwind) {
                    ok = false;
                    break;
                }
                repaint(&e);
            }
            if (line_resized) {
                line_resized = 0;
                refresh_size(&e);
                repaint(&e);
            }
            continue;
        }
        if (k == KEY_PASTE_BEGIN || k == KEY_PASTE_END) {
            e.pasting = k == KEY_PASTE_BEGIN;
            if (!e.pasting) repaint(&e);
            continue;
        }
        if (e.pasting && k >= 0) {
            char utf8[4];
            if (k == '\r') k = '\n';
            if (k == '\n' || k == '\t' || (k >= ' ' && k != 127 && k < 0x110000))
                insert(&e, utf8, cmd_utf8_put(utf8, (uint32_t)(k == '\t' ? ' ' : k)));
            continue;
        }
        if (e.stale && !(k >= ' ' && k != 127 && k < 0x110000)) repaint(&e);
        switch (k) {
        case KEY_EOF:
            ok = e.text.n > 0;
            done = true;
            break;
        case '\r': case '\n':
            done = true;
            break;
        case KEY_CTRL('C'):
            e.cursor = e.text.n;
            repaint(&e);
            out_str("^C");
            sh.interrupted = 1;
            ok = false;
            done = true;
            break;
        case KEY_CTRL('D'):
            if (!e.text.n) {
                ok = false;
                done = true;
                break;
            }
            /* fall through */
        case KEY_DEL:
            erase(&e, e.cursor, next(&e, e.cursor), false);
            repaint(&e);
            break;
        case 127: case '\b': {
            size_t to = e.cursor;
            erase(&e, previous(&e, to), to, false);
            repaint(&e);
            break;
        }
        case KEY_LEFT: case KEY_CTRL('B'):
        case KEY_RIGHT: case KEY_CTRL('F'):
        case KEY_HOME: case KEY_CTRL('A'):
        case KEY_END: case KEY_CTRL('E'):
        case KEY_WORD_LEFT: case KEY_ALT + 'b':
        case KEY_WORD_RIGHT: case KEY_ALT + 'f': {
            struct place from = place_of(&e, e.cursor);
            if (from.col >= e.cols && e.cursor < e.text.n) from.row++, from.col = 0;
            if (k == KEY_LEFT || k == KEY_CTRL('B')) e.cursor = previous(&e, e.cursor);
            else if (k == KEY_RIGHT || k == KEY_CTRL('F')) e.cursor = next(&e, e.cursor);
            else if (k == KEY_HOME || k == KEY_CTRL('A')) e.cursor = 0;
            else if (k == KEY_END || k == KEY_CTRL('E')) e.cursor = e.text.n;
            else if (k == KEY_WORD_LEFT || k == KEY_ALT + 'b') e.cursor = word_left(&e, e.cursor, false);
            else e.cursor = word_right(&e, e.cursor);
            move_cursor(&e, from);
            break;
        }
        case KEY_UP: case KEY_DOWN:
            if (move_line(&e, k == KEY_UP ? -1 : 1)) {
                repaint(&e);
                break;
            }
            browse(&e, k == KEY_UP ? -1 : 1);
            break;
        case KEY_CTRL('P'): browse(&e, -1); break;
        case KEY_CTRL('N'): browse(&e, 1); break;
        case KEY_CTRL('K'):
            erase(&e, e.cursor, e.text.n, true);
            repaint(&e);
            break;
        case KEY_CTRL('U'):
            erase(&e, 0, e.cursor, true);
            repaint(&e);
            break;
        case KEY_CTRL('W'): case KEY_ALT + 127: {
            size_t to = e.cursor;
            erase(&e, word_left(&e, to, k == KEY_CTRL('W')), to, true);
            repaint(&e);
            break;
        }
        case KEY_ALT + 'd':
            erase(&e, e.cursor, word_right(&e, e.cursor), true);
            repaint(&e);
            break;
        case KEY_CTRL('Y'):
            if (killed.n) insert(&e, killed.s, killed.n);
            repaint(&e);
            break;
        case KEY_CTRL('L'):
            out_str("\033[H\033[2J");
            e.row = 0;
            repaint(&e);
            break;
        case KEY_CTRL('R'):
            key = search(&e);
            break;
        case '\t':
            tab = true;
            complete(&e, was_tab);
            break;
        default:
            if (k >= ' ' && k < 0x110000) {
                char utf8[4];
                int n = cmd_utf8_put(utf8, (uint32_t)k);
                insert(&e, utf8, n);
                if (e.cursor == e.text.n) {
                    out_text(utf8, utf8 + n);
                    e.row = place_of(&e, e.cursor).row;
                } else if (cmd_key_pending(0)) {
                    e.stale = true;             /* one repaint for a burst */
                } else {
                    repaint(&e);
                }
            }
        }
    }
    struct place from = place_of(&e, e.cursor);
    e.cursor = e.text.n;
    if (ok) move_cursor(&e, from);
    cmd_raw_end();
    out_str("\033[?2004l\n");
    if (ok) cbuf_add(line, e.text.s, e.text.n);
    cbuf_free(&e.text);
    free(e.draft);
    return ok;
}
