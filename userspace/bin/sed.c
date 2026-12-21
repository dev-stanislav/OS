/* sed - edit text in a pipeline. */
#include <cmd.h>
#include <ctype.h>
#include <errno.h>
#include <regex.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: sed [-nEi] script [file...]\n"
    "       sed [-nEi] -e script... -f file... [file...]\n"
    "Edit lines and print the result.\n\n"
    "  -n  print only what the script prints     -E  extended expressions\n"
    "  -i  change the files themselves; -i.bak keeps the old ones\n\n"
    "A command is [address[,address]][!]command, commands end at ; or a line\n"
    "break.  Addresses: a line number, $ (last line), /expression/, first~step,\n"
    "and +N as the second one.\n"
    "  s/expr/text/flags   replace; & and \\1..\\9 are parts of the match; flags:\n"
    "                      g all, N the Nth, p print, i ignore case\n"
    "  y/abc/xyz/  replace characters        p  print     =  print line number\n"
    "  d  delete the line, D up to the first line break\n"
    "  a text, i text, c text   add after, add before, replace lines\n"
    "  n, N  next line (N: append it)        q [status]  stop, Q without printing\n"
    "  h H g G x  copy to, append to, copy from, append from, swap hold space\n"
    "  r file, w file   insert a file, write to a file\n"
    "  :label, b label, t label, T label   jump (t: after a replacement)\n"
    "  { ... }  group\n";

struct address {
    enum { A_NONE, A_LINE, A_LAST, A_REGEX, A_STEP, A_PLUS } type;
    long line, step;
    regex_t *re;                /* NULL: the last one used */
};
struct command {
    struct address a, b;
    bool negate, active;
    long end;                   /* A_PLUS: last line of the range */
    char name;
    regex_t *re;                /* s */
    char *text;                 /* replacement, a/i/c text, label, file, y table */
    bool global, print;
    int nth;
    int target;                 /* b t T {: index to jump to */
    FILE *file;                 /* w */
};
static struct command *program;
static int size;
static bool silent, extended, edit_files;
static const char *suffix;
static regex_t *last_regex;

/* --- parsing --------------------------------------------------------------------- */
static const char *p;           /* script position */
static int open_blocks[32], open_count;

static void spaces(void)
{
    while (*p == ' ' || *p == '\t') p++;
}

/* Reads up to an unescaped `delimiter`.  \n becomes a newline, an escaped
 * delimiter loses its backslash; other escapes are for the caller. */
static char *read_part(char delimiter, bool regex)
{
    struct cbuf b = {0};
    bool bracket = false;
    cbuf_reset(&b);
    for (; *p && (*p != delimiter || bracket); p++) {
        if (*p == '\\' && p[1] && !bracket) {
            p++;
            if (*p == delimiter && delimiter != '&') {
                if (regex && strchr(".*[]^$+?(){}|", *p)) cbuf_putc(&b, '\\');
                cbuf_putc(&b, *p);
            }
            else if (*p == 'n' && regex) cbuf_putc(&b, '\n');
            else if (*p == 't' && regex) cbuf_putc(&b, '\t');
            else cbuf_putc(&b, '\\'), cbuf_putc(&b, *p);
            continue;
        }
        if (regex && !bracket && *p == '[') {
            bracket = true;
            cbuf_putc(&b, *p);
            if (p[1] == '^') cbuf_putc(&b, *++p);
            if (p[1] == ']') cbuf_putc(&b, *++p);
            continue;
        }
        if (bracket && *p == '[' && (p[1] == ':' || p[1] == '.' || p[1] == '=')) {
            const char *close = strchr(p + 2, p[1]);
            if (close && close[1] == ']') {
                cbuf_add(&b, p, close + 2 - p);
                p = close + 1;
                continue;
            }
        }
        if (bracket && *p == ']') bracket = false;
        cbuf_putc(&b, *p);
    }
    if (*p != delimiter) cmd_diex(1, "script: missing '%c'", delimiter);
    p++;
    return b.s;
}

static regex_t *compile(const char *text, int flags)
{
    if (!*text) return NULL;
    regex_t *re = cmd_alloc(sizeof(*re));
    int code = regcomp(re, text, flags | (extended ? REG_EXTENDED : 0));
    if (code) {
        char message[128];
        regerror(code, re, message, sizeof(message));
        cmd_diex(1, "%s: %s", text, message);
    }
    return re;
}

static bool parse_address(struct address *a, bool second)
{
    if (isdigit((unsigned char)*p)) {
        a->type = A_LINE;
        a->line = strtol(p, (char **)&p, 10);
        if (*p == '~') {
            a->type = A_STEP;
            a->step = strtol(p + 1, (char **)&p, 10);
        }
    } else if (*p == '+' && second && isdigit((unsigned char)p[1])) {
        a->type = A_PLUS;
        a->line = strtol(p + 1, (char **)&p, 10);
    } else if (*p == '$') {
        a->type = A_LAST;
        p++;
    } else if (*p == '/' || (*p == '\\' && p[1])) {
        char delimiter = *p == '/' ? '/' : *++p;
        p++;
        char *text = read_part(delimiter, true);
        int flags = 0;
        if (*p == 'I') flags = REG_ICASE, p++;
        a->type = A_REGEX;
        a->re = compile(text, flags);
        free(text);
    } else {
        return false;
    }
    return true;
}

static char *read_word(void)
{
    spaces();
    size_t n = strcspn(p, "\n;");
    char *s = cmd_strndup(p, n);
    p += n;
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    return s;
}

/* Text of a, i, c: "a text" or the classic "a\" and following lines. */
static char *read_text(void)
{
    struct cbuf b = {0};
    cbuf_reset(&b);
    spaces();
    if (*p == '\\') {
        p++;
        spaces();
        if (*p == '\n') p++;
    }
    for (; *p && *p != '\n'; p++) {
        if (*p == '\\' && p[1]) p++;
        cbuf_putc(&b, *p);
    }
    cbuf_putc(&b, '\n');
    return b.s;
}

static void parse_substitution(struct command *c)
{
    char delimiter = *p++;
    if (!delimiter || delimiter == '\n' || delimiter == '\\') cmd_diex(1, "script: bad delimiter for 's'");
    char *pattern = read_part(delimiter, true);
    c->text = read_part(delimiter, false);
    int flags = 0;
    for (;; p++) {
        if (*p == 'g') c->global = true;
        else if (*p == 'p') c->print = true;
        else if (*p == 'i' || *p == 'I') flags |= REG_ICASE;
        else if (*p >= '1' && *p <= '9') c->nth = (int)strtol(p, (char **)&p, 10), p--;
        else if (*p == 'w') {
            p++;
            char *name = read_word();
            c->file = fopen(name, "w");
            if (!c->file) cmd_die(1, "%s", name);
            free(name);
            break;
        } else break;
    }
    c->re = compile(pattern, flags);
    size_t groups = c->re ? c->re->re_nsub : 9;
    for (const char *s = c->text; *s; s++) {
        if (*s != '\\' || !*++s) continue;
        if (*s >= '1' && *s <= '9' && (size_t)(*s - '0') > groups)
            cmd_diex(1, "s: \\%c refers to a missing group", *s);
    }
    free(pattern);
}

/* "y/abc/xyz/" as pairs of characters: UTF-8 safe. */
static void parse_transliteration(struct command *c)
{
    char delimiter = *p++;
    char *from = read_part(delimiter, false), *to = read_part(delimiter, false);
    struct cbuf b = {0};
    const char *f = from, *t = to;
    cbuf_reset(&b);
    while (*f && *t) {
        for (int side = 0; side < 2; side++) {
            const char **s = side ? &t : &f;
            char special = 0, utf8[4];
            if (**s == '\\' && (*s)[1]) {
                ++*s;
                special = **s == 'n' ? '\n' : **s == 't' ? '\t' : **s;
                ++*s;
            }
            uint32_t v = special ? (unsigned char)special : cmd_utf8_next(s, *s + strlen(*s));
            int n = cmd_utf8_put(utf8, v);
            cbuf_putc(&b, (char)n);
            cbuf_add(&b, utf8, n);
        }
    }
    if (*f || *t) cmd_diex(1, "y: both texts must have the same length");
    c->text = b.s;
    free(from);
    free(to);
}

static void parse_script(const char *script)
{
    for (p = script;;) {
        while (isspace((unsigned char)*p) || *p == ';') p++;
        if (!*p) return;
        if (*p == '#') {
            p += strcspn(p, "\n");
            continue;
        }
        program = cmd_realloc(program, (size + 1) * sizeof(*program));
        struct command *c = &program[size];
        *c = (struct command){.target = -1};
        if (parse_address(&c->a, false)) {
            spaces();
            if (*p == ',') {
                p++;
                spaces();
                if (!parse_address(&c->b, true)) cmd_diex(1, "script: bad second address");
            }
        }
        spaces();
        while (*p == '!') c->negate = true, p++, spaces();
        c->name = *p ? *p++ : 0;
        switch (c->name) {
        case '{':
            if (open_count == (int)CMD_COUNT(open_blocks)) cmd_diex(1, "script: too many '{'");
            open_blocks[open_count++] = size;
            size++;
            continue;
        case '}':
            if (!open_count) cmd_diex(1, "script: unexpected '}'");
            program[open_blocks[--open_count]].target = size;
            c->a.type = A_NONE;
            break;
        case 's': parse_substitution(c); break;
        case 'y': parse_transliteration(c); break;
        case 'a': case 'i': case 'c': c->text = read_text(); break;
        case ':': case 'b': case 't': case 'T': case 'r': case 'w':
            c->text = read_word();
            if (c->name == 'w' && !(c->file = fopen(c->text, "w"))) cmd_die(1, "%s", c->text);
            if (c->name == 'b' || c->name == 't' || c->name == 'T') {      /* "b;}" and "b}" */
                char *brace = strchr(c->text, '}');
                if (brace) p -= strlen(brace), *brace = 0;
            }
            break;
        case 'q': case 'Q':
            spaces();
            if (isdigit((unsigned char)*p)) c->nth = (int)strtol(p, (char **)&p, 10);
            break;
        case 'd': case 'D': case 'p': case 'P': case '=': case 'n': case 'N': case 'h': case 'H': case 'g':
        case 'G': case 'x': case 'l':
            break;
        default:
            if (c->name) cmd_diex(1, "script: unknown command '%c'", c->name);
            cmd_diex(1, "script: missing command");
        }
        size++;
        spaces();
        if (*p && !strchr(";\n}#", *p)) cmd_diex(1, "script: extra characters after '%c'", c->name);
    }
}

static void resolve_labels(void)
{
    if (open_count) cmd_diex(1, "script: missing '}'");
    for (int i = 0; i < size; i++) {
        struct command *c = &program[i];
        if (c->name != 'b' && c->name != 't' && c->name != 'T') continue;
        c->target = size;
        if (!*c->text) continue;
        int k = 0;
        while (k < size && !(program[k].name == ':' && !strcmp(program[k].text, c->text))) k++;
        if (k == size) cmd_diex(1, "script: unknown label '%s'", c->text);
        c->target = k;
    }
}

/* --- input ------------------------------------------------------------------------- */
static char **files;
static FILE *in, *out;
static struct cbuf next_line, space, hold;
static bool have_next, next_newline, newline;   /* does the text end in "\n"? */
static bool file_ended;         /* -i: wait for finish_edit() */
static long line_number;
static char *current, *temporary;

static void finish_edit(void)
{
    if (!temporary) return;
    if (fflush(out) || ferror(out)) cmd_die(4, "%s", temporary);
    fclose(out);
    out = stdout;
    if (suffix && *suffix) {
        struct cbuf backup = {0};
        cbuf_printf(&backup, "%s%s", current, suffix);
        if (rename(current, backup.s)) cmd_err("%s", backup.s);
        cbuf_free(&backup);
    }
    if (rename(temporary, current)) cmd_die(4, "%s", current);
    free(temporary);
    temporary = NULL;
}

static bool open_next(void)
{
    while (*files) {
        current = *files++;
        in = cmd_open(current);
        if (!in) continue;
        if (edit_files && in != stdin) {
            struct stat st;
            struct cbuf name = {0};
            cbuf_printf(&name, "%s.sed%d", current, (int)getpid());
            temporary = name.s;
            out = fopen(temporary, "w");
            if (!out) cmd_die(4, "%s", temporary);
            if (!fstat(fileno(in), &st)) {
                if (fchown(fileno(out), st.st_uid, st.st_gid)) st.st_mode &= 0777;
                fchmod(fileno(out), st.st_mode & 07777);
            }
        }
        return true;
    }
    return false;
}

static bool read_ahead(void)
{
    if (have_next) return true;
    while (!file_ended) {
        if (!in && !open_next()) return false;
        if (cmd_getline(in, &next_line, &next_newline)) return have_next = true;
        cmd_close(in, current);
        in = NULL;
        /* With -i each file is a text of its own; the output must stay open
         * until the script is done with the last line. */
        file_ended = edit_files;
    }
    return false;
}

static bool read_line(struct cbuf *to)
{
    if (!read_ahead()) return false;
    cbuf_add(to, next_line.s, next_line.n);
    newline = next_newline;
    have_next = false;
    line_number++;
    return true;
}

static bool is_last(void)
{
    return !read_ahead();
}

/* --- execution ------------------------------------------------------------------------ */
static bool regex_matches(regex_t *re, const char *text)
{
    if (!re) re = last_regex;
    if (!re) cmd_diex(1, "no previous regular expression");
    last_regex = re;
    return !regexec(re, text, 0, NULL, 0);
}

static bool at_address(const struct address *a)
{
    switch (a->type) {
    case A_LINE: return line_number == a->line;
    case A_LAST: return is_last();
    case A_REGEX: return regex_matches(a->re, space.s);
    case A_STEP: return a->step > 0 ? line_number >= a->line && (line_number - a->line) % a->step == 0
                                    : line_number == a->line;
    default: return true;
    }
}

static bool selected(struct command *c)
{
    if (c->a.type == A_NONE) return true;
    if (c->b.type == A_NONE) return at_address(&c->a);
    if (!c->active) {
        if (!at_address(&c->a)) return false;
        c->end = c->b.type == A_PLUS ? line_number + c->b.line : c->b.line;
        /* A second address in the past selects just this line. */
        c->active = !((c->b.type == A_PLUS || c->b.type == A_LINE) && line_number >= c->end) &&
                    !(c->b.type == A_LAST && is_last());
        return true;
    }
    if (c->b.type == A_PLUS || c->b.type == A_LINE) {
        if (line_number >= c->end) c->active = false;
        return line_number <= c->end;
    }
    if (at_address(&c->b)) c->active = false;
    return true;
}

static void emit(const char *s, size_t n, bool end)
{
    fwrite(s, 1, n, out);
    if (end) putc('\n', out);
}

static bool substitute(struct command *c)
{
    regex_t *re = c->re ? c->re : last_regex;
    if (!re) cmd_diex(1, "no previous regular expression");
    last_regex = re;
    struct cbuf result = {0};
    regmatch_t m[10];
    size_t at = 0, previous = (size_t)-1;       /* end of the last match */
    int number = 0;
    bool changed = false;
    cbuf_reset(&result);
    while (at <= space.n && !regexec(re, space.s + at, 10, m, at ? REG_NOTBOL : 0)) {
        size_t so = at + m[0].rm_so, eo = at + m[0].rm_eo;
        if (so == eo && so == previous) {       /* nothing between two matches */
            if (at < space.n) cbuf_putc(&result, space.s[at]);
            at++;
            previous = (size_t)-1;
            continue;
        }
        previous = eo;
        number++;
        cbuf_add(&result, space.s + at, so - at);
        if (number >= (c->nth ? c->nth : 1)) {
            for (const char *s = c->text; *s; s++) {
                int group = -1;
                if (*s == '&') group = 0;
                else if (*s == '\\' && s[1]) {
                    s++;
                    if (*s >= '0' && *s <= '9') group = *s - '0';
                    else cbuf_putc(&result, *s == 'n' ? '\n' : *s == 't' ? '\t' : *s);
                } else cbuf_putc(&result, *s);
                if (group >= 0 && group < 10 && m[group].rm_so >= 0)
                    cbuf_add(&result, space.s + at + m[group].rm_so, m[group].rm_eo - m[group].rm_so);
            }
            changed = true;
            at = eo;
            if (!c->global) break;
        } else {
            cbuf_add(&result, space.s + so, eo - so);
            at = eo;
        }
        if (eo == so) {                         /* an empty match must move on */
            if (at < space.n) cbuf_putc(&result, space.s[at]);
            at++;
        }
    }
    if (at < space.n) cbuf_add(&result, space.s + at, space.n - at);
    if (changed) {
        cbuf_free(&space);
        space = result;
    } else {
        cbuf_free(&result);
    }
    return changed;
}

static void transliterate(const char *table)
{
    struct cbuf result = {0};
    cbuf_reset(&result);
    for (const char *s = space.s, *end = s + space.n; s < end;) {
        const char *start = s;
        cmd_utf8_next(&s, end);
        const char *hit = NULL;
        for (const char *t = table, *to; *t && !hit; t = to + *to + 1) {
            to = t + *t + 1;
            if (*t == s - start && !memcmp(t + 1, start, *t)) hit = to;
        }
        if (hit) cbuf_add(&result, hit + 1, *hit);
        else cbuf_add(&result, start, s - start);
    }
    cbuf_free(&space);
    space = result;
}

static void insert_file(const char *name)
{
    FILE *f = fopen(name, "r");
    char buf[4096];
    size_t n;
    if (!f) return;                             /* POSIX: not an error */
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) fwrite(buf, 1, n, out);
    fclose(f);
}

static void list_line(void)
{
    for (size_t i = 0; i < space.n; i++) {
        static const char from[] = "\\\a\b\f\n\r\t\v", to[] = "\\abfnrtv";
        char c = space.s[i];
        const char *hit = c ? strchr(from, c) : NULL;
        if (hit) fprintf(out, "\\%c", to[hit - from]);
        else if (c >= 32 && c < 127) putc(c, out);
        else fprintf(out, "\\%03o", (unsigned char)c);
    }
    fputs("$\n", out);
}

/* Returns true to go on with the next line. */
static bool run_script(int *status)
{
    struct cbuf later = {0};            /* output of a and r, at the end of the cycle */
    bool replaced = false, print = true, go = true, restart = false;
    cbuf_reset(&later);
    do {
        restart = false;
        for (int i = 0; i < size; i++) {
            struct command *c = &program[i];
            if (selected(c) == c->negate) {
                if (c->name == '{') i = c->target;
                continue;
            }
            switch (c->name) {
            case 's':
                if (!substitute(c)) break;
                replaced = true;
                if (c->print) emit(space.s, space.n, true);
                if (c->file) fprintf(c->file, "%s\n", space.s), fflush(c->file);
                break;
            case 'y': transliterate(c->text); break;
            case 'p': emit(space.s, space.n, true); break;
            case 'P': emit(space.s, strcspn(space.s, "\n"), true); break;
            case 'l': list_line(); break;
            case '=': fprintf(out, "%ld\n", line_number); break;
            case 'd': print = false; goto end;
            case 'D': {
                char *nl = strchr(space.s, '\n');
                if (!nl) {
                    print = false;
                    goto end;
                }
                size_t cut = nl + 1 - space.s;
                memmove(space.s, nl + 1, space.n - cut + 1);
                space.n -= cut;
                restart = true;
                i = size;
                break;
            }
            case 'n':
                if (!silent) emit(space.s, space.n, newline);
                if (is_last()) {
                    print = false;
                    goto end;
                }
                fputs(later.s, out);
                cbuf_reset(&later);
                cbuf_reset(&space);
                read_line(&space);
                break;
            case 'N':
                if (is_last()) goto end;
                fputs(later.s, out);
                cbuf_reset(&later);
                cbuf_putc(&space, '\n');
                read_line(&space);
                break;
            case 'a': cbuf_putc(&later, 'a'); cbuf_str(&later, c->text); cbuf_putc(&later, 1); break;
            case 'r': cbuf_putc(&later, 'r'); cbuf_str(&later, c->text); cbuf_putc(&later, 1); break;
            case 'i': fputs(c->text, out); break;
            case 'c':
                if (!c->active || c->negate) fputs(c->text, out);
                print = false;
                goto end;
            case 'q': *status = c->nth; go = false; goto end;
            case 'Q': *status = c->nth; go = false; print = false; goto end;
            case 'h': cbuf_reset(&hold); cbuf_add(&hold, space.s, space.n); break;
            case 'H': cbuf_putc(&hold, '\n'); cbuf_add(&hold, space.s, space.n); break;
            case 'g': cbuf_reset(&space); cbuf_add(&space, hold.s, hold.n); break;
            case 'G': cbuf_putc(&space, '\n'); cbuf_add(&space, hold.s, hold.n); break;
            case 'x': {
                struct cbuf t = space;
                space = hold;
                hold = t;
                break;
            }
            case 'w': fprintf(c->file, "%s\n", space.s); fflush(c->file); break;
            case 'b': i = c->target; break;
            case 't':
                if (replaced) replaced = false, i = c->target;
                break;
            case 'T':
                if (!replaced) i = c->target;
                replaced = false;
                break;
            }
        }
    } while (restart);
end:
    if (print && !silent) emit(space.s, space.n, newline);
    if (print && !silent && !newline && later.n) putc('\n', out);
    for (char *s = later.s; *s;) {
        char *stop = strchr(s, 1);
        *stop = 0;
        if (*s == 'a') fputs(s + 1, out);
        else insert_file(s + 1);
        s = stop + 1;
    }
    cbuf_free(&later);
    return go;
}

int main(int argc, char **argv)
{
    int c, status = 0;
    struct cbuf script = {0};
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "nErsi?e:f:", "quiet:n silent:n regexp-extended:E in-place:i expression:e "
                           "file:f separate:s")) != -1) {
        if (c == 'n') silent = true;
        if (c == 'E' || c == 'r') extended = true;
        if (c == 'i') edit_files = true, suffix = cmd_optarg;
        if (c == 'e') cbuf_printf(&script, "%s\n", cmd_optarg);
        if (c == 'f') {
            FILE *f = cmd_open(cmd_optarg);
            struct cbuf line = {0};
            if (!f) return 1;
            while (cmd_getline(f, &line, NULL)) cbuf_printf(&script, "%s\n", line.s);
            cbuf_free(&line);
            cmd_close(f, cmd_optarg);
        }
    }
    if (!script.n) {
        if (cmd_optind >= argc) cmd_usage("missing script");
        cbuf_printf(&script, "%s\n", argv[cmd_optind++]);
    }
    parse_script(script.s);
    resolve_labels();
    static char *stdin_only[] = {"-", NULL};
    files = cmd_optind < argc ? argv + cmd_optind : stdin_only;
    out = stdout;
    cbuf_reset(&hold);
    bool go = true;
    do {
        for (;;) {
            cbuf_reset(&space);
            if (!go || !read_line(&space)) break;
            go = run_script(&status);
        }
        if (edit_files) {
            finish_edit();
            line_number = 0;
            file_ended = false;
            for (int i = 0; i < size; i++) program[i].active = false;
        }
    } while (edit_files && go && *files);
    int written = cmd_finish();
    return status ? status : written;
}
