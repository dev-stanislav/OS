/* edit - a small text editor without modes. */
#include <cmd.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static const char help[] =
    "Usage: edit [+LINE] [file]\n"
    "Edit a text file.\n\n"
    "Keys: Ctrl-S save        Ctrl-Q quit          Ctrl-O save as\n"
    "      Ctrl-F find        Ctrl-N find next     Ctrl-R replace\n"
    "      Ctrl-Z undo        Ctrl-Y redo          Ctrl-G go to a line\n"
    "      Ctrl-K cut line    Ctrl-C copy line     Ctrl-V insert it\n"
    "      Ctrl-A, Ctrl-E beginning and end of the line, Ctrl-W delete word\n"
    "      arrows, Home, End, PgUp, PgDn; with Ctrl: by words, whole text\n"
    "      F1 this help\n";

struct line {
    char *s;
    size_t n, cap;
};
struct pos {
    size_t line, byte;
};
static struct line *text;
static size_t count, capacity;
static struct pos cur;
static int goal = -1;                           /* column for Up and Down */
static size_t top;
static int rows, cols, left;
static char *file_name;
static struct stat file_stat;                   /* as it was read or saved */
static bool file_known, final_newline = true, modified, quitting, new_file;
static struct cbuf clipboard;
static char message[256], pattern[128], replacement[128];

/* --- the text and its history --------------------------------------------------- */
struct change {
    bool insert;
    struct pos at, end, cursor;                 /* end: after the inserted text */
    char *s;
    size_t n;
    unsigned step;                              /* undone together */
};
static struct change *history;
static size_t change_count, change_now, change_cap;
static unsigned step;
static size_t saved_at;                         /* position in the history of the saved text */
static bool typing;                             /* the last change was a typed character */

static void line_reserve(struct line *l, size_t n)
{
    if (n + 1 <= l->cap) return;
    l->cap = n + 1 + n / 2;
    if (l->cap < 16) l->cap = 16;
    l->s = cmd_realloc(l->s, l->cap);
}

static void insert_lines(size_t at, size_t n)
{
    if (count + n > capacity) {
        capacity = (count + n) * 2 + 64;
        text = cmd_realloc(text, capacity * sizeof(*text));
    }
    memmove(text + at + n, text + at, (count - at) * sizeof(*text));
    memset(text + at, 0, n * sizeof(*text));
    for (size_t i = 0; i < n; i++) line_reserve(&text[at + i], 0), text[at + i].s[0] = 0;
    count += n;
}

static void line_insert(struct line *l, size_t at, const char *s, size_t n)
{
    line_reserve(l, l->n + n);
    memmove(l->s + at + n, l->s + at, l->n - at + 1);
    memcpy(l->s + at, s, n);
    l->n += n;
}

/* Changes the text only; returns the place after it. */
static struct pos raw_insert(struct pos at, const char *s, size_t n)
{
    size_t breaks = 0;
    for (size_t i = 0; i < n; i++) breaks += s[i] == '\n';
    if (!breaks) {
        line_insert(&text[at.line], at.byte, s, n);
        return (struct pos){at.line, at.byte + n};
    }
    insert_lines(at.line + 1, breaks);
    struct line *first = &text[at.line], *last = &text[at.line + breaks];
    line_insert(last, 0, first->s + at.byte, first->n - at.byte);
    first->n = at.byte;
    first->s[first->n] = 0;
    struct pos p = at;
    for (const char *end = s + n;;) {
        const char *stop = memchr(s, '\n', end - s);
        size_t len = (stop ? stop : end) - s;
        line_insert(&text[p.line], p.byte, s, len);
        p.byte += len;
        if (!stop) return p;
        p = (struct pos){p.line + 1, 0};
        s = stop + 1;
    }
}

static void raw_delete(struct pos a, struct pos b)
{
    struct line *first = &text[a.line], *last = &text[b.line];
    if (a.line == b.line) {
        memmove(first->s + a.byte, first->s + b.byte, first->n - b.byte + 1);
        first->n -= b.byte - a.byte;
        return;
    }
    first->n = a.byte;
    line_insert(first, a.byte, last->s + b.byte, last->n - b.byte);
    first->s[first->n] = 0;
    for (size_t i = a.line + 1; i <= b.line; i++) free(text[i].s);
    memmove(text + a.line + 1, text + b.line + 1, (count - b.line - 1) * sizeof(*text));
    count -= b.line - a.line;
}

static char *copy_range(struct pos a, struct pos b, size_t *n)
{
    struct cbuf out = {0};
    cbuf_reset(&out);
    for (; a.line < b.line; a = (struct pos){a.line + 1, 0}) {
        cbuf_add(&out, text[a.line].s + a.byte, text[a.line].n - a.byte);
        cbuf_putc(&out, '\n');
    }
    cbuf_add(&out, text[a.line].s + a.byte, b.byte - a.byte);
    *n = out.n;
    return out.s;
}

static void record(bool insert, struct pos at, struct pos end, char *s, size_t n)
{
    while (change_count > change_now) free(history[--change_count].s);
    if (saved_at > change_now) saved_at = (size_t)-1;   /* that state is gone */
    if (change_count == change_cap)
        history = cmd_realloc(history, (change_cap = change_cap * 2 + 256) * sizeof(*history));
    history[change_count++] = (struct change){
        .insert = insert, .at = at, .end = end, .cursor = cur, .s = s, .n = n, .step = step};
    change_now = change_count;
    modified = change_now != saved_at;
}

static void insert(const char *s, size_t n)
{
    if (!n) return;
    struct pos end = raw_insert(cur, s, n);
    char *copy = cmd_alloc(n);
    memcpy(copy, s, n);
    record(true, cur, end, copy, n);
    cur = end;
}

static void delete(struct pos a, struct pos b)
{
    size_t n;
    if (a.line == b.line && a.byte == b.byte) return;
    char *s = copy_range(a, b, &n);
    raw_delete(a, b);
    record(false, a, b, s, n);
    cur = a;
}

static void undo(void)
{
    if (!change_now) {
        snprintf(message, sizeof(message), "nothing to undo");
        return;
    }
    for (unsigned s = history[change_now - 1].step; change_now && history[change_now - 1].step == s;) {
        struct change *c = &history[--change_now];
        if (c->insert) raw_delete(c->at, c->end);
        else raw_insert(c->at, c->s, c->n);
        cur = c->cursor;
    }
    modified = change_now != saved_at;
}

static void redo(void)
{
    if (change_now == change_count) {
        snprintf(message, sizeof(message), "nothing to redo");
        return;
    }
    for (unsigned s = history[change_now].step; change_now < change_count && history[change_now].step == s;) {
        struct change *c = &history[change_now++];
        if (c->insert) cur = raw_insert(c->at, c->s, c->n);
        else raw_delete(c->at, c->end), cur = c->at;
    }
    modified = change_now != saved_at;
}

/* --- positions ---------------------------------------------------------------------- */
static size_t next_char(const struct line *l, size_t at)
{
    const char *s = l->s + at;
    cmd_utf8_next(&s, l->s + l->n);
    return s - l->s;
}

static size_t previous_char(const struct line *l, size_t at)
{
    /* Forwards from a safe distance: damaged UTF-8 is one byte each. */
    size_t from = at > 4 ? at - 4 : 0, p;
    while (from > 0 && ((unsigned char)l->s[from] & 0xc0) == 0x80 && at - from < 8) from--;
    for (p = from; p < at;) {
        size_t next = next_char(l, p);
        if (next >= at) break;
        p = next;
    }
    return p;
}

/* Width of a character as it is drawn, at a column. */
static int shown_width(uint32_t c, int column)
{
    if (c == '\t') return 4 - column % 4;
    if (c < 32 || c == 127) return 2;
    int w = cmd_char_width(c);
    return w ? w : 0;
}

static int column_of(const struct line *l, size_t byte)
{
    int column = 0;
    for (const char *s = l->s, *end = l->s + byte; s < end;) column += shown_width(cmd_utf8_next(&s, l->s + l->n), column);
    return column;
}

static size_t byte_at(const struct line *l, int column)
{
    const char *s = l->s, *end = l->s + l->n;
    for (int c = 0; s < end;) {
        const char *start = s;
        c += shown_width(cmd_utf8_next(&s, end), c);
        if (c > column) return start - l->s;
    }
    return l->n;
}

static void vertical(long by)
{
    if (goal < 0) goal = column_of(&text[cur.line], cur.byte);
    if (by < 0) cur.line = cur.line > (size_t)-by ? cur.line + by : 0;
    else cur.line = cur.line + by < count ? cur.line + by : count - 1;
    cur.byte = byte_at(&text[cur.line], goal);
}

static bool word_byte(char c)
{
    return isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 0x80;
}

static struct pos word_left(struct pos p)
{
    if (!p.byte) return p.line ? (struct pos){p.line - 1, text[p.line - 1].n} : p;
    const char *s = text[p.line].s;
    while (p.byte && !word_byte(s[p.byte - 1])) p.byte--;
    while (p.byte && word_byte(s[p.byte - 1])) p.byte--;
    return p;
}

static struct pos word_right(struct pos p)
{
    const struct line *l = &text[p.line];
    if (p.byte == l->n) return p.line + 1 < count ? (struct pos){p.line + 1, 0} : p;
    while (p.byte < l->n && !word_byte(l->s[p.byte])) p.byte++;
    while (p.byte < l->n && word_byte(l->s[p.byte])) p.byte++;
    return p;
}

/* --- screen -------------------------------------------------------------------------- */
static int gutter(void)
{
    int digits = 1;
    for (size_t n = count; n >= 10; n /= 10) digits++;
    return cols > 40 ? (digits < 3 ? 3 : digits) + 1 : 0;
}

static void draw_line(struct cbuf *out, const struct line *l, int width)
{
    int column = 0;
    for (const char *s = l->s, *end = l->s + l->n; s < end;) {
        const char *start = s;
        uint32_t c = cmd_utf8_next(&s, end);
        int w = shown_width(c, column);
        if (column + w > left + width) break;
        if (column >= left) {
            if (c == '\t') cbuf_add(out, "    ", w);
            else if (c < 32 || c == 127) cbuf_printf(out, "\033[31m^%c\033[39m", c == 127 ? '?' : (int)c + 64);
            else if (c >= 0x80 && c < 0xa0) cbuf_str(out, "?");
            else if (c == 0xfffd) cbuf_str(out, "\xef\xbf\xbd");
            else cbuf_add(out, start, s - start);
        } else if (column + w > left) {
            cbuf_add(out, "    ", column + w - left);       /* half of a wide one */
        }
        column += w;
    }
}

static void draw(const char *prompt)
{
    struct cbuf out = {0};
    cmd_term_size(&rows, &cols);
    if (rows < 3) rows = 3;
    if (cols < 10) cols = 10;
    int margin = gutter(), width = cols - margin, lines = rows - 2;
    int column = column_of(&text[cur.line], cur.byte);
    if (cur.line < top) top = cur.line;
    if (cur.line >= top + lines) top = cur.line - lines + 1;
    if (column < left) left = column > width / 4 ? column - width / 4 : 0;
    if (column >= left + width - 1) left = column - width + width / 4 + 1;
    if (column < width - 1) left = 0;
    cbuf_str(&out, "\033[?25l\033[H");
    for (int i = 0; i < lines; i++) {
        size_t n = top + i;
        if (n < count) {
            if (margin) cbuf_printf(&out, "\033[2m%*zu\033[0m ", margin - 1, n + 1);
            draw_line(&out, &text[n], width);
        }
        cbuf_str(&out, "\033[K\r\n");
    }
    char status[400], where[80];
    snprintf(status, sizeof(status), " %s%s", file_name ? file_name : "new text", modified ? " *" : "");
    snprintf(where, sizeof(where), "line %zu of %zu, column %d ", cur.line + 1, count, column + 1);
    int space = cols - cmd_text_width(status, strlen(status)) - (int)strlen(where);
    cbuf_printf(&out, "\033[7m%s%*s%s\033[0m\r\n", space > 0 ? status : "", space > 0 ? space : 0, "",
                space > -cols / 2 ? where : "");
    if (prompt) cbuf_str(&out, prompt);
    else if (message[0]) cbuf_printf(&out, "%.*s", cols - 1, message);
    else cbuf_str(&out, cols > 70 ? "^S save  ^Q quit  ^F find  ^R replace  ^Z undo  ^K cut  ^V insert  F1 help"
                                  : "^S save ^Q quit F1 help");
    cbuf_str(&out, "\033[K");
    if (!prompt) cbuf_printf(&out, "\033[%zu;%dH", cur.line - top + 1, margin + column - left + 1);
    cbuf_str(&out, "\033[?25h");
    cmd_write_all(1, out.s, out.n);
    cbuf_free(&out);
    if (!prompt) message[0] = 0;
}

/* A line at the bottom, starting with `out`; false after Escape. */
static bool ask(const char *question, char *out, size_t size)
{
    size_t n = strlen(out);
    for (;;) {
        char prompt[700];
        snprintf(prompt, sizeof(prompt), "\033[1m%s\033[0m %s", question, out);
        draw(prompt);
        int key = cmd_read_key(0, -1);
        if (key == '\r' || key == '\n') return true;
        if (key == 27 || key == KEY_CTRL('c') || key == KEY_CTRL('q') || key == KEY_EOF) return false;
        if (key == KEY_CTRL('u')) out[n = 0] = 0;
        if (key == 127 || key == 8) {
            while (n && ((unsigned char)out[--n] & 0xc0) == 0x80) {}
            out[n] = 0;
        } else if (key >= 32 && key < 0x110000 && n + 5 < size) {
            n += cmd_utf8_put(out + n, (uint32_t)key);
            out[n] = 0;
        }
    }
}

/* One of the letters in `choices`, or 0 after Escape. */
static char choose(const char *question, const char *choices)
{
    for (;;) {
        char prompt[500];
        snprintf(prompt, sizeof(prompt), "\033[1m%s\033[0m", question);
        draw(prompt);
        int key = cmd_read_key(0, -1);
        if (key == 27 || key == KEY_CTRL('c') || key == KEY_EOF) return 0;
        if (key > 0 && key < 128 && strchr(choices, tolower(key))) return (char)tolower(key);
    }
}

/* --- files ------------------------------------------------------------------------------ */
static bool load(const char *path)
{
    struct cbuf all = {0};
    char buf[16384];
    size_t n;
    cbuf_reset(&all);
    if (path) {
        FILE *f = fopen(path, "r");
        if (!f && errno != ENOENT) return cmd_err("%s", path), false;
        if (f && cmd_is_dir(path)) return cmd_errx("%s is a directory", path), false;
        new_file = !f;
        while (f && (n = fread(buf, 1, sizeof(buf), f)) > 0) cbuf_add(&all, buf, n);
        if (f && ferror(f)) return cmd_err("%s", path), false;
        if (f) file_known = !fstat(fileno(f), &file_stat), fclose(f);
    }
    if (all.n) final_newline = all.s[all.n - 1] == '\n';
    if (all.n && final_newline) all.n--;
    insert_lines(0, 1);
    raw_insert((struct pos){0, 0}, all.s, all.n);
    cbuf_free(&all);
    return true;
}

static bool write_text(int fd)
{
    struct cbuf out = {0};
    bool ok = true;
    cbuf_reset(&out);
    for (size_t i = 0; i < count && ok; i++) {
        cbuf_add(&out, text[i].s, text[i].n);
        if (i + 1 < count || (final_newline && (count > 1 || text[0].n))) cbuf_putc(&out, '\n');
        if (out.n > 60000) ok = cmd_write_all(fd, out.s, out.n), cbuf_reset(&out);
    }
    ok = ok && cmd_write_all(fd, out.s, out.n) && !fsync(fd);
    cbuf_free(&out);
    return ok;
}

/* Writes a new file next to the old one and swaps them, so that a full disk
 * or a power failure cannot destroy the text.  Where that is not possible
 * (no right to create files there) the old file is written over. */
static bool save(void)
{
    char *path = realpath(file_name, NULL);
    struct stat now;
    bool exists = path && !stat(path, &now), ok = false;
    if (!path) path = cmd_strdup(file_name);
    if (exists && !S_ISREG(now.st_mode)) {
        snprintf(message, sizeof(message), "%s is not a regular file", file_name);
        return free(path), false;
    }
    if (exists && (!file_known || now.st_mtim.tv_sec != file_stat.st_mtim.tv_sec ||
                   now.st_mtim.tv_nsec != file_stat.st_mtim.tv_nsec || now.st_ino != file_stat.st_ino) &&
        choose(file_known ? "The file was changed by another program. Overwrite it? (y/n)"
                          : "The file exists. Overwrite it? (y/n)", "yn") != 'y')
        return free(path), false;
    struct cbuf temporary = {0};
    int error = 0;
    cbuf_printf(&temporary, "%s.edit%d", path, (int)getpid());
    int fd = exists && access(path, W_OK) ? -1 : open(temporary.s, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (fd >= 0) {
        bool same = !exists || (!fchown(fd, now.st_uid, now.st_gid) && !fchmod(fd, now.st_mode & 07777));
        ok = same && write_text(fd);
        if (!ok) error = errno;
        close(fd);
        ok = ok && !rename(temporary.s, path);
        if (!ok) unlink(temporary.s);
        if (!ok && same) goto out;              /* the disk is full */
    }
    if (!ok) {
        fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
        ok = fd >= 0 && write_text(fd);
        error = errno;
        if (fd >= 0) close(fd);
    }
out:
    if (ok) {
        file_known = !stat(path, &file_stat);
        saved_at = change_now;
        modified = new_file = typing = false;
        snprintf(message, sizeof(message), "saved %zu lines", count - (count == 1 && !text[0].n));
    } else {
        snprintf(message, sizeof(message), "not saved: %s", strerror(error));
    }
    cbuf_free(&temporary);
    free(path);
    return ok;
}

static bool save_as(bool ask_name)
{
    char name[1024];
    snprintf(name, sizeof(name), "%s", file_name ? file_name : "");
    if (ask_name || !file_name) {
        if (!ask("File name:", name, sizeof(name)) || !name[0]) return false;
        if (!file_name || strcmp(name, file_name)) file_known = false;
        free(file_name);
        file_name = cmd_strdup(name);
    }
    return save();
}

/* --- commands ------------------------------------------------------------------------------- */
/* Small letters in the pattern find both cases. */
static bool find_from(struct pos from, struct pos *at)
{
    size_t n = strlen(pattern);
    bool fold = true;
    for (const char *s = pattern; *s; s++) if (isupper((unsigned char)*s)) fold = false;
    if (!n) return false;
    for (size_t i = 0; i <= count; i++) {
        size_t line = (from.line + i) % count;
        const struct line *l = &text[line];
        for (size_t b = i ? 0 : from.byte; b + n <= l->n; b++)
            if (!(fold ? strncasecmp(l->s + b, pattern, n) : memcmp(l->s + b, pattern, n)))
                return *at = (struct pos){line, b}, true;
    }
    return false;
}

static void find(bool ask_pattern)
{
    struct pos from = {cur.line, cur.byte < text[cur.line].n ? next_char(&text[cur.line], cur.byte) : cur.byte};
    if ((ask_pattern || !pattern[0]) && (!ask("Find:", pattern, sizeof(pattern)) || !pattern[0])) return;
    if (!find_from(from, &cur)) snprintf(message, sizeof(message), "not found: %s", pattern);
}

static void replace(void)
{
    struct pos start = cur, at;
    bool all = false, around = false;
    size_t n = 0;
    if (!ask("Replace:", pattern, sizeof(pattern)) || !pattern[0] || !ask("With:", replacement, sizeof(replacement))) return;
    step++;
    while (find_from(cur, &at)) {
        /* Once through the text, up to where it began. */
        if (at.line < cur.line || (at.line == cur.line && at.byte < cur.byte)) around = true;
        if (around && (at.line > start.line || (at.line == start.line && at.byte >= start.byte))) break;
        cur = at;
        char answer = all ? 'y' : choose("Replace this one? (y yes, n no, a all, Esc stop)", "yna");
        if (!answer) break;
        if (answer == 'a') all = true;
        if (answer == 'n') {
            cur.byte += strlen(pattern);
            continue;
        }
        size_t old = strlen(pattern), new = strlen(replacement);
        delete(at, (struct pos){at.line, at.byte + old});
        insert(replacement, new);
        if (around && at.line == start.line) start.byte += new - old;
        n++;
        if (n > 1000000) break;
    }
    snprintf(message, sizeof(message), "%zu replaced", n);
}

static void go_to_line(void)
{
    char typed[24] = "";
    long long n;
    if (!ask("Line:", typed, sizeof(typed)) || !cmd_number(typed, 1, 1LL << 40, &n)) return;
    cur = (struct pos){(size_t)n > count ? count - 1 : (size_t)n - 1, 0};
}

static void new_line(bool indent)
{
    const struct line *l = &text[cur.line];
    struct cbuf b = {0};
    cbuf_putc(&b, '\n');
    for (size_t i = 0; indent && i < cur.byte && (l->s[i] == ' ' || l->s[i] == '\t'); i++) cbuf_putc(&b, l->s[i]);
    insert(b.s, b.n);
    cbuf_free(&b);
}

static void copy_line(bool cut)
{
    static struct pos last = {(size_t)-1, 0};
    static size_t last_change;
    struct line *l = &text[cur.line];
    /* Several lines cut one after another belong together. */
    if (!cut || last.line != cur.line || last_change != change_now) cbuf_reset(&clipboard);
    cbuf_add(&clipboard, l->s, l->n);
    cbuf_putc(&clipboard, '\n');
    if (!cut) {
        snprintf(message, sizeof(message), "line copied");
        return;
    }
    if (cur.line + 1 < count) delete((struct pos){cur.line, 0}, (struct pos){cur.line + 1, 0});
    else delete((struct pos){cur.line, 0}, (struct pos){cur.line, l->n});
    last = cur;
    last_change = change_now;
}

static void show_help(void)
{
    cmd_write_all(1, "\033[H\033[2J", 7);
    for (const char *s = help; *s; s++) cmd_write_all(1, *s == '\n' ? "\r\n" : s, *s == '\n' ? 2 : 1);
    static const char prompt[] = "\r\n\033[7mpress a key\033[0m";
    cmd_write_all(1, prompt, sizeof(prompt) - 1);
    cmd_read_key(0, -1);
}

static void begin_screen(void)
{
    if (!cmd_raw_begin(0)) cmd_die(1, "terminal");
    cmd_write_all(1, "\033[?1049h\033[?2004h", 16);
}

static void end_screen(void)
{
    cmd_write_all(1, "\033[?2004l\033[?1049l\033[?25h", 22);
    cmd_raw_end();
}

/* The connection to the terminal is lost: keep the work. */
static void rescue(int sig)
{
    if (modified) {
        char path[1100];
        snprintf(path, sizeof(path), "%s.rescue", file_name ? file_name : "edit");
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd >= 0) write_text(fd);
    }
    end_screen();
    signal(sig, SIG_DFL);
    raise(sig);
}

static void quit(void)
{
    if (modified) {
        char answer = choose("Save the changes? (y/n, Esc goes back)", "yn");
        if (!answer || (answer == 'y' && !save_as(false))) return;
    }
    quitting = true;
}

static void handle(int key)
{
    static bool pasting;
    struct line *l = &text[cur.line];
    bool vertical_key = false, typed = false;
    struct pos p = cur;
    char utf8[4];
    if (key >= 32 && key < 0x110000 && key != 127) {
        /* Letters typed in a row are one step for undo, word by word. */
        if (!typing || key == ' ') step++;
        insert(utf8, cmd_utf8_put(utf8, (uint32_t)key));
        typing = true;
        goal = -1;
        return;
    }
    if (!pasting) step++;
    switch (key) {
    case KEY_PASTE_BEGIN: pasting = true; break;
    case KEY_PASTE_END: pasting = false; break;
    case '\r': case '\n': new_line(!pasting); break;
    case '\t':
        insert("\t", 1);
        typed = true;
        break;
    case 127: case 8:
        if (cur.byte) p.byte = previous_char(l, cur.byte);
        else if (cur.line) p = (struct pos){cur.line - 1, text[cur.line - 1].n};
        delete(p, cur);
        break;
    case KEY_DEL: case KEY_CTRL('d'):
        if (cur.byte < l->n) p.byte = next_char(l, cur.byte);
        else if (cur.line + 1 < count) p = (struct pos){cur.line + 1, 0};
        delete(cur, p);
        break;
    case KEY_CTRL('w'): delete(word_left(cur), cur); break;
    case KEY_LEFT:
        if (cur.byte) cur.byte = previous_char(l, cur.byte);
        else if (cur.line) cur.line--, cur.byte = text[cur.line].n;
        break;
    case KEY_RIGHT:
        if (cur.byte < l->n) cur.byte = next_char(l, cur.byte);
        else if (cur.line + 1 < count) cur.line++, cur.byte = 0;
        break;
    case KEY_WORD_LEFT: cur = word_left(cur); break;
    case KEY_WORD_RIGHT: cur = word_right(cur); break;
    case KEY_UP: vertical(-1); vertical_key = true; break;
    case KEY_DOWN: vertical(1); vertical_key = true; break;
    case KEY_PGUP: vertical(-(rows - 3)); vertical_key = true; break;
    case KEY_PGDN: vertical(rows - 3); vertical_key = true; break;
    case KEY_HOME: case KEY_CTRL('a'): cur.byte = 0; break;
    case KEY_END: case KEY_CTRL('e'): cur.byte = l->n; break;
    case KEY_CTRL_HOME: cur = (struct pos){0, 0}; break;
    case KEY_CTRL_END: cur = (struct pos){count - 1, text[count - 1].n}; break;
    case KEY_CTRL('s'): save_as(false); break;
    case KEY_CTRL('o'): save_as(true); break;
    case KEY_CTRL('q'): case KEY_CTRL('x'): quit(); break;
    case KEY_CTRL('f'): find(true); break;
    case KEY_CTRL('n'): find(false); break;
    case KEY_CTRL('r'): replace(); break;
    case KEY_CTRL('g'): go_to_line(); break;
    case KEY_CTRL('z'): undo(); break;
    case KEY_CTRL('y'): redo(); break;
    case KEY_CTRL('k'): copy_line(true); break;
    case KEY_CTRL('c'): copy_line(false); break;
    case KEY_CTRL('v'): case KEY_CTRL('u'): insert(clipboard.s, clipboard.n); break;
    case KEY_CTRL('l'): cmd_write_all(1, "\033[2J", 4); break;
    case KEY_F1: show_help(); break;
    case KEY_EOF: rescue(SIGHUP); break;
    }
    typing = typed;
    if (!vertical_key) goal = -1;
}

int main(int argc, char **argv)
{
    long long line = 0;
    cmd_init(argc, argv, help);
    if (argc > 1 && argv[1][0] == '+') {
        if (!cmd_number(argv[1] + 1, 1, 1LL << 40, &line)) cmd_usage("'%s' is not a line number", argv[1] + 1);
        argv++, argc--;
    }
    cmd_getopt(argc, argv, "", "");
    if (argc - cmd_optind > 1) cmd_usage("one file at a time");
    if (cmd_optind < argc) file_name = cmd_strdup(argv[cmd_optind]);
    if (!load(file_name)) return 1;
    if (!isatty(0) || !isatty(1)) cmd_diex(1, "this program needs a terminal");
    if (line) cur.line = (size_t)line > count ? count - 1 : (size_t)line - 1;
    cbuf_reset(&clipboard);
    signal(SIGTERM, rescue);
    signal(SIGHUP, rescue);
    begin_screen();
    if (new_file) snprintf(message, sizeof(message), "new file");
    while (!quitting) {
        if (!cmd_key_pending(0)) draw(NULL);
        int key = cmd_read_key(0, -1);
        if (key != KEY_RESIZE) handle(key);
    }
    end_screen();
    return 0;
}
