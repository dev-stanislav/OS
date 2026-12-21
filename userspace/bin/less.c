/* less - read text page by page. */
#include <cmd.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: less [-NSRFi] [+LINE | +/EXPRESSION | +G] [file...]\n"
    "Show text page by page.\n\n"
    "  -N  line numbers   -S  cut long lines, Left and Right move sideways\n"
    "  -R  keep colours   -F  end at once if the text fits on the screen\n"
    "  -i  searches ignore case (as they do if the text is in small letters)\n\n"
    "Keys: Space, f, PgDn  next page      b, PgUp  previous page\n"
    "      Down, j, Enter  next line      Up, k    previous line\n"
    "      d, u  half a page              g, G     beginning, end; 42g line 42\n"
    "      /TEXT  search forward          ?TEXT    backward; n, N again\n"
    "      :n, :p next, previous file     =        position\n"
    "      h help                         q quit\n";

static char **files;
static int file_count, file_index;
static bool numbers, chop, raw_color, fits_quit, ignore_case;

/* The text is read as far as it is needed, so that "command | less" shows the
 * first page at once and endless input is no problem. */
static struct cbuf text;
static size_t *starts, lines, line_cap;         /* offset of each line */
static int input = -1;
static bool complete, changed_input;

static int rows, cols, keyboard;
static size_t top, top_byte;                    /* first line, and place in it */
static int shift;                               /* with chop */
static regex_t search;
static bool searching, backward;
static char message[256];

static void add_line(size_t offset)
{
    if (lines == line_cap) starts = cmd_realloc(starts, (line_cap = line_cap ? line_cap * 2 : 1024) * sizeof(*starts));
    starts[lines++] = offset;
}

static void read_some(void)
{
    char buf[16384];
    ssize_t n;
    if (complete) return;
    while ((n = read(input, buf, sizeof(buf))) < 0 && errno == EINTR) {}
    if (n <= 0) {
        if (n < 0) snprintf(message, sizeof(message), "%s", strerror(errno));
        complete = true;
        if (input > 0) close(input);
        input = -1;
        return;
    }
    size_t old = text.n;
    if (!old) add_line(0);
    cbuf_add(&text, buf, n);
    for (size_t i = old; i < text.n; i++) if (text.s[i] == '\n') add_line(i + 1);
}

/* The number of lines; the empty rest after the last newline is none. */
static size_t line_count(void)
{
    return lines && starts[lines - 1] == text.n ? lines - 1 : lines;
}

/* Makes sure that this line is complete, if it exists. */
static bool have_line(size_t line)
{
    while (!complete && lines <= line + 1) {
        read_some();
        if (cmd_key_pending(keyboard)) break;   /* a key interrupts endless input */
    }
    return line < line_count();
}

static size_t line_end(size_t line)
{
    size_t end = line + 1 < lines ? starts[line + 1] - 1 : text.n;
    return end > starts[line] && text.s[end - 1] == '\r' ? end - 1 : end;
}

/* Length of a colour sequence (ESC [ digits m), or 0. */
static size_t color_sequence(const char *s, const char *end)
{
    const char *p = s;
    if (!raw_color || end - p < 3 || *p++ != 27 || *p++ != '[') return 0;
    while (p < end && (isdigit((unsigned char)*p) || *p == ';')) p++;
    return p < end && *p == 'm' ? (size_t)(p + 1 - s) : 0;
}

/* One character as it is shown.  Returns its width. */
static int glyph(const char **s, const char *end, int column, char out[24])
{
    const char *start = *s;
    size_t n = color_sequence(start, end);
    if (n) {
        if (n > 20) n = 0;
        memcpy(out, start, n);
        out[n] = 0;
        *s += color_sequence(start, end);
        return 0;
    }
    uint32_t c = cmd_utf8_next(s, end);
    if (c == '\t') {
        int width = 8 - column % 8;
        memset(out, ' ', width);
        out[width] = 0;
        return width;
    }
    if (c < 32 || c == 127) {
        sprintf(out, "^%c", c == 127 ? '?' : (int)c + 64);
        return 2;
    }
    if (c == 0xfffd && *s - start == 1) {       /* not UTF-8 */
        sprintf(out, "<%02X>", (unsigned char)*start);
        return 4;
    }
    int width = cmd_char_width(c);
    if (c >= 0x80 && c < 0xa0) return strcpy(out, "?"), 1;
    n = *s - start;
    memcpy(out, start, n);
    out[n] = 0;
    return width;
}

static int text_width(void)
{
    int width = cols - (numbers ? 8 : 0);
    return width < 8 ? 8 : width;
}

/* Where the screen row that starts at `at` ends. */
static size_t row_end(size_t line, size_t at)
{
    const char *base = text.s + starts[line], *s = base + at, *end = text.s + line_end(line);
    char out[24];
    if (chop) return end - base;
    int column = 0, width = text_width();
    while (s < end) {
        const char *start = s;
        int w = glyph(&s, end, column, out);
        if (column + w > width) return start == base + at ? (size_t)(s - base) : (size_t)(start - base);
        column += w;
    }
    return end - base;
}

static bool row_down(size_t *line, size_t *at)
{
    size_t next = row_end(*line, *at);
    if (starts[*line] + next < line_end(*line)) return *at = next, true;
    if (!have_line(*line + 1)) return false;
    ++*line;
    *at = 0;
    return true;
}

static bool row_up(size_t *line, size_t *at)
{
    size_t before = *at;
    if (!before) {
        if (!*line) return false;
        --*line;
        before = line_end(*line) - starts[*line];
        if (!before) return *at = 0, true;
    }
    size_t row = 0;
    for (size_t next; (next = row_end(*line, row)) < before; row = next) {}
    *at = row;
    return true;
}

/* Next match on the line at or after `from`. */
static bool match(size_t line, size_t from, size_t *so, size_t *eo)
{
    char *s = text.s + starts[line];
    size_t n = line_end(line) - starts[line];
    regmatch_t m;
    if (from > n) return false;
    char saved = s[n];
    s[n] = 0;
    bool found = !regexec(&search, s + from, 1, &m, from ? REG_NOTBOL : 0);
    s[n] = saved;
    if (!found) return false;
    *so = from + m.rm_so;
    *eo = from + m.rm_eo;
    return true;
}

static void draw_row(struct cbuf *out, size_t line, size_t at)
{
    const char *base = text.s + starts[line], *end = base + row_end(line, at), *s = base + at;
    char shown[24];
    if (numbers) {
        if (at) cbuf_str(out, "        ");
        else cbuf_printf(out, "\033[2m%7zu\033[0m ", line + 1);
    }
    int column = 0, width = text_width();
    size_t so = 0, eo = 0;
    bool any = searching && match(line, 0, &so, &eo), marked = false;
    while (s < end) {
        size_t here = s - base;
        while (any && (eo <= here || so == eo)) any = match(line, eo > so ? eo : eo + 1, &so, &eo);
        bool hit = any && here >= so && here < eo;
        if (hit != marked) cbuf_str(out, hit ? "\033[7m" : "\033[27m"), marked = hit;
        int w = glyph(&s, end, column, shown);
        if (chop && column + w > shift + width) break;
        if (!chop || column >= shift || !w) cbuf_str(out, shown);
        column += w;
    }
    if (marked || raw_color) cbuf_str(out, "\033[0m");
}

static void draw(const char *prompt)
{
    struct cbuf out = {0};
    size_t line = top, at = top_byte;
    bool more = have_line(top);
    cmd_term_size(&rows, &cols);
    cbuf_str(&out, "\033[?25l\033[H");
    for (int row = 0; row < rows - 1; row++) {
        if (more) draw_row(&out, line, at);
        else cbuf_str(&out, "\033[2m~\033[0m");
        cbuf_str(&out, "\033[K\r\n");
        more = more && row_down(&line, &at);
    }
    if (prompt) cbuf_str(&out, prompt);
    else if (message[0]) cbuf_printf(&out, "\033[7m%.*s\033[0m", cols - 1, message);
    else {
        char status[200];
        const char *name = !strcmp(files[file_index], "-") ? "" : files[file_index];
        int n = snprintf(status, sizeof(status), "%s", name);
        if (file_count > 1 && n < (int)sizeof(status))
            n += snprintf(status + n, sizeof(status) - n, " (%d of %d)", file_index + 1, file_count);
        if (!more && complete && n < (int)sizeof(status)) snprintf(status + n, sizeof(status) - n, "%s(end)", n ? " " : "");
        else if (complete && text.n && n < (int)sizeof(status))
            snprintf(status + n, sizeof(status) - n, "%s%d%%", n ? " " : "", (int)(100ull * (starts[line] + at) / text.n));
        if (status[0]) cbuf_printf(&out, "\033[7m%.*s\033[0m", cols - 1, status);
        else cbuf_putc(&out, ':');
    }
    cbuf_str(&out, "\033[K\033[?25h");
    cmd_write_all(1, out.s, out.n);
    cbuf_free(&out);
    message[0] = 0;
}

static void move(long count)
{
    for (; count < 0 && row_up(&top, &top_byte); count++) {}
    for (; count > 0; count--) {
        /* Stop when the last row of the text is on the screen. */
        size_t line = top, at = top_byte;
        bool more = true;
        for (int i = 0; i < rows - 1 && more; i++) more = row_down(&line, &at);
        if (!more || !row_down(&top, &top_byte)) break;
    }
}

static void go_to_end(void)
{
    snprintf(message, sizeof(message), "reading ... (any key stops)");
    if (!complete) draw(NULL);
    while (!complete && !cmd_key_pending(keyboard)) read_some();
    top = line_count();
    top_byte = 0;
    if (!top) return;
    for (int i = 0; i < rows - 1 && row_up(&top, &top_byte); i++) {}
}

static void find_next(bool back, size_t from)
{
    size_t so, eo;
    if (!searching) {
        snprintf(message, sizeof(message), "nothing to search for");
        return;
    }
    for (size_t line = from; back ? line > 0 : have_line(line);) {
        if (back) line--;
        if (match(line, 0, &so, &eo)) {
            top = line;
            top_byte = 0;
            return;
        }
        if (!back) line++;
    }
    snprintf(message, sizeof(message), "not found");
}

static bool set_search(const char *pattern)
{
    int flags = REG_EXTENDED | REG_NEWLINE;
    bool small = true;
    for (const char *s = pattern; *s; s++) if (isupper((unsigned char)*s)) small = false;
    if (small || ignore_case) flags |= REG_ICASE;
    if (searching) regfree(&search);
    int code = regcomp(&search, pattern, flags);
    searching = !code;
    if (code) regerror(code, &search, message, sizeof(message));
    return searching;
}

/* Reads a line at the bottom; false if it was cancelled. */
static bool ask(char mark, char *out, size_t size)
{
    size_t n = 0;
    out[0] = 0;
    for (;;) {
        char prompt[300];
        snprintf(prompt, sizeof(prompt), "%c%s", mark, out);
        draw(prompt);
        int key = cmd_read_key(keyboard, -1);
        if (key == '\r' || key == '\n') return true;
        if (key == 27 || key == KEY_CTRL('c') || key == KEY_EOF) return false;
        if (key == 127 || key == 8) {
            if (!n) return false;
            while (n && ((unsigned char)out[--n] & 0xc0) == 0x80) {}
            out[n] = 0;
        } else if (key >= 32 && key < 0x110000 && n + 5 < size) {
            n += cmd_utf8_put(out + n, (uint32_t)key);
            out[n] = 0;
        }
    }
}

static bool open_file(int index)
{
    const char *name = files[index];
    int fd = !strcmp(name, "-") ? 0 : open(name, O_RDONLY | O_CLOEXEC);
    if (fd < 0 || (fd && cmd_is_dir(name))) {
        snprintf(message, sizeof(message), "%s: %s", name, fd < 0 ? strerror(errno) : "is a directory");
        if (fd > 0) close(fd);
        return false;
    }
    if (input > 0) close(input);
    if (!fd && changed_input) fd = -1;          /* a pipe can only be read once */
    if (!fd) changed_input = true;
    input = fd;
    complete = fd < 0;
    lines = 0;
    cbuf_reset(&text);
    top = top_byte = 0;
    shift = 0;
    file_index = index;
    return true;
}

static void show_help(void)
{
    cmd_write_all(1, "\033[H\033[2J", 7);
    for (const char *s = help; *s; s++) cmd_write_all(1, *s == '\n' ? "\r\n" : s, *s == '\n' ? 2 : 1);
    static const char prompt[] = "\r\n\033[7mpress a key\033[0m";
    cmd_write_all(1, prompt, sizeof(prompt) - 1);
    cmd_read_key(keyboard, -1);
}

static void restore(void)
{
    cmd_write_all(1, "\033[?1049l\033[?25h", 14);
    cmd_raw_end();
}

static void on_signal(int sig)
{
    restore();
    signal(sig, SIG_DFL);
    raise(sig);
}

static void suspend(void)
{
    restore();
    raise(SIGTSTP);
    cmd_raw_begin(keyboard);
    cmd_write_all(1, "\033[?1049h", 8);
}

static void run(const char *start)
{
    char typed[200];
    long number = 0;
    if (start && start[1] == '/') {
        if (set_search(start + 2)) find_next(false, 0);
    } else if (start && start[1] == 'G') go_to_end();
    else if (start) top = strtoul(start + 1, NULL, 10), top -= top > 0, top = have_line(top) ? top : 0;
    for (;;) {
        draw(NULL);
        int key = cmd_read_key(keyboard, -1);
        long times = number ? number : 1, page = rows - 1;
        if (key >= '0' && key <= '9') {
            if (number < 100000000) number = number * 10 + key - '0';
            continue;
        }
        switch (key) {
        case 'q': case 'Q': case KEY_EOF: case KEY_CTRL('c'): return;
        case ' ': case 'f': case KEY_PGDN: case KEY_CTRL('f'): move(page * times); break;
        case 'b': case KEY_PGUP: case KEY_CTRL('b'): move(-page * times); break;
        case 'd': case KEY_CTRL('d'): move(page / 2); break;
        case 'u': case KEY_CTRL('u'): move(-page / 2); break;
        case 'j': case 'e': case '\r': case '\n': case KEY_DOWN: move(times); break;
        case 'k': case 'y': case KEY_UP: move(-times); break;
        case KEY_LEFT: shift = shift > 16 ? shift - 16 : 0; break;
        case KEY_RIGHT: if (chop) shift += 16; break;
        case 'g': case '<': case KEY_HOME:
            top = top_byte = 0;
            if (number && have_line((size_t)number - 1)) top = (size_t)number - 1;
            else if (number) go_to_end();
            break;
        case 'G': case '>': case KEY_END:
            if (number && have_line((size_t)number - 1)) top = (size_t)number - 1, top_byte = 0;
            else go_to_end();
            break;
        case '/': case '?':
            if (!ask((char)key, typed, sizeof(typed))) break;
            backward = key == '?';
            if (typed[0] && !set_search(typed)) break;
            find_next(backward, backward ? top : top + (typed[0] ? 0 : 1));
            break;
        case 'n': find_next(backward, backward ? top : top + 1); break;
        case 'N': find_next(!backward, !backward ? top : top + 1); break;
        case ':':
            if (!ask(':', typed, sizeof(typed)) || !typed[0]) break;
            if (!strcmp(typed, "q")) return;
            else if (strcmp(typed, "n") && strcmp(typed, "p")) snprintf(message, sizeof(message), "commands: :n :p :q");
            else if (file_index + (typed[0] == 'n' ? 1 : -1) < 0 || file_index + (typed[0] == 'n' ? 1 : -1) >= file_count)
                snprintf(message, sizeof(message), "no more files");
            else open_file(file_index + (typed[0] == 'n' ? 1 : -1));
            break;
        case '=':
            snprintf(message, sizeof(message), "%s line %zu%s%zu, byte %zu", files[file_index], top + 1,
                     complete ? " of " : " of at least ", line_count(), lines ? starts[top] : 0);
            break;
        case 'h': case 'H': case KEY_F1: show_help(); break;
        case KEY_CTRL('z'): suspend(); break;
        case KEY_CTRL('l'): case 'r': cmd_write_all(1, "\033[2J", 4); break;
        }
        number = 0;
    }
}

int main(int argc, char **argv)
{
    int c;
    const char *start = NULL;
    char *stdin_only[] = {"-", NULL};
    cmd_init(argc, argv, help);
    /* "+..." is an operand for cmd_getopt(). */
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '+') continue;
        start = argv[i];
        memmove(argv + i, argv + i + 1, (argc - i) * sizeof(*argv));
        argc--, i--;
    }
    while ((c = cmd_getopt(argc, argv, "NSRFiXr", "LINE-NUMBERS:N chop-long-lines:S")) != -1) {
        if (c == 'N') numbers = true;
        if (c == 'S') chop = true;
        if (c == 'R' || c == 'r') raw_color = true;
        if (c == 'F') fits_quit = true;
        if (c == 'i') ignore_case = true;
    }
    files = cmd_optind < argc ? argv + cmd_optind : stdin_only;
    file_count = cmd_optind < argc ? argc - cmd_optind : 1;
    if (files == stdin_only && isatty(0)) cmd_usage("missing file");
    if (!isatty(1)) {                                   /* in a pipe: like cat */
        for (int i = 0; i < file_count; i++) {
            FILE *f = cmd_open(files[i]);
            char buf[8192];
            size_t n;
            while (f && (n = fread(buf, 1, sizeof(buf), f)) > 0) fwrite(buf, 1, n, stdout);
            if (f) cmd_close(f, files[i]);
        }
        return cmd_finish();
    }
    while (!open_file(file_index)) {
        cmd_errx("%s", message);
        if (++file_index == file_count) return 1;
    }
    message[0] = 0;
    cmd_term_size(&rows, &cols);
    keyboard = isatty(0) ? 0 : open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (keyboard < 0) cmd_die(1, "/dev/tty");
    if (fits_quit) {
        size_t line = 0, at = 0;
        int used = 1;
        bool more = have_line(0);
        while (more && used < rows && (more = row_down(&line, &at))) used++;
        if (!more) {
            cmd_write_all(1, text.s, text.n);
            return cmd_finish();
        }
    }
    if (!cmd_raw_begin(keyboard)) cmd_die(1, "terminal");
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    cmd_write_all(1, "\033[?1049h", 8);
    run(start);
    restore();
    return cmd_finish();
}
