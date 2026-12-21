/* Turning raw words into arguments: tilde, parameters, command substitution,
 * arithmetic, field splitting, pathname expansion, quote removal. */
#include "sh.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* The result is built with a flag per character, so that splitting and
 * globbing later know where each one came from. */
enum {
    F_QUOTED = 1,               /* literal for globbing */
    F_SPLIT = 2,                /* from an expansion: IFS applies */
    F_BREAK = 4,                /* not a character: a field ends here ("$@") */
    F_NULL = 8,                 /* not a character: a quoted empty string */
};
struct xbuf {
    struct cbuf text, flags;
    bool no_args;               /* "$@" without parameters was seen */
};

enum {
    M_DQUOTE = 1,               /* between double quotes */
    M_HERE = 2,                 /* here-document: '"' is ordinary */
    M_BRACE = 4,                /* the word of ${x:-word}: '"' may nest */
    M_ASSIGN = 8,               /* a tilde may follow ':' */
    M_SINGLE = 16,              /* the result stays one field */
    M_SPLIT = 32,               /* literal characters are split, too */
    M_ARITH = 64,               /* inside $(( )): '"' disappears */
};

static bool expand_into(struct xbuf *x, const char *s, const char *end, int mode);

static void put(struct xbuf *x, char c, int flags)
{
    cbuf_putc(&x->text, c);
    cbuf_putc(&x->flags, (char)flags);
}

static void put_value(struct xbuf *x, const char *s, int mode)
{
    int flags = mode & (M_DQUOTE | M_HERE | M_ARITH) ? F_QUOTED : F_SPLIT;
    for (; *s; s++) put(x, *s, flags);
}

static void xbuf_free(struct xbuf *x)
{
    cbuf_free(&x->text);
    cbuf_free(&x->flags);
}

static const char *ifs(void)
{
    const char *v = var_get("IFS");
    return v ? v : " \t\n";
}

/* --- tilde ------------------------------------------------------------------------ */
char *home_of(const char *user, size_t n)
{
    struct cmd_user u;
    if (!n) {
        const char *home = var_get("HOME");
        if (home) return cmd_strdup(home);
        return cmd_user_by_id(getuid(), &u) ? cmd_strdup(u.home) : NULL;
    }
    char *name = cmd_strndup(user, n);
    bool found = cmd_user_find(name, &u);
    free(name);
    return found ? cmd_strdup(u.home) : NULL;
}

/* `s` is at '~'.  Returns the position after the prefix, or s if it is not one. */
static const char *expand_tilde(struct xbuf *x, const char *s, const char *end, int mode)
{
    size_t n = 0;
    const char *user = s + 1;
    while (user + n < end && user[n] != '/' && !((mode & M_ASSIGN) && user[n] == ':')) {
        if (!is_name_char(user[n]) && user[n] != '-' && user[n] != '.') return s;
        n++;
    }
    char *home = home_of(user, n);
    if (!home) return s;
    for (char *p = home; *p; p++) put(x, *p, F_QUOTED);
    if (!*home) put(x, 0, F_NULL);
    free(home);
    return user + n;
}

/* --- parameters ------------------------------------------------------------------------- */
/* Value of a single-valued parameter, or NULL when unset.  `n` counts the
 * characters of the name; numbers are formatted into `scratch`. */
static const char *parameter(const char *name, size_t n, char scratch[32])
{
    if (is_name_start(*name)) {
        if (n == 6 && !memcmp(name, "LINENO", 6)) {
            snprintf(scratch, 32, "%d", sh.line);
            return scratch;
        }
        return var_get_n(name, n);
    }
    if (isdigit((unsigned char)*name)) {
        long index = 0;
        for (size_t i = 0; i < n && index < 100000000; i++) index = index * 10 + (name[i] - '0');
        if (index == 0) return sh.name;
        return index <= sh.nargs ? sh.args[index - 1] : NULL;
    }
    switch (*name) {
    case '#': snprintf(scratch, 32, "%d", sh.nargs); return scratch;
    case '?': snprintf(scratch, 32, "%d", sh.status); return scratch;
    case '$': snprintf(scratch, 32, "%d", (int)sh.pid); return scratch;
    case '!':
        if (!sh.last_bg) return NULL;
        snprintf(scratch, 32, "%d", (int)sh.last_bg);
        return scratch;
    case '-': {
        char *p = scratch;
        if (sh.opt_a) *p++ = 'a';
        if (sh.opt_C) *p++ = 'C';
        if (sh.opt_e) *p++ = 'e';
        if (sh.opt_f) *p++ = 'f';
        if (sh.interactive) *p++ = 'i';
        if (sh.monitor) *p++ = 'm';
        if (sh.opt_u) *p++ = 'u';
        if (sh.opt_v) *p++ = 'v';
        if (sh.opt_x) *p++ = 'x';
        *p = 0;
        return scratch;
    }
    }
    return NULL;
}

static void put_all_args(struct xbuf *x, char which, int mode)
{
    bool quoted = mode & (M_DQUOTE | M_HERE | M_ARITH);
    if (!sh.nargs) {
        if (which == '@') x->no_args = true;
        return;
    }
    bool joined = (mode & M_SINGLE) || (quoted && which == '*') || (mode & (M_HERE | M_ARITH));
    const char *separators = ifs();
    char sep = which == '@' ? ' ' : *separators;
    for (int i = 0; i < sh.nargs; i++) {
        if (i) {
            if (!joined) put(x, 0, F_BREAK);
            else if (sep) put(x, sep, quoted ? F_QUOTED : F_SPLIT);
        }
        if (!sh.args[i][0] && quoted && !joined) put(x, 0, F_NULL);
        put_value(x, sh.args[i], mode);
    }
}

/* Removes the shortest or longest matching prefix or suffix. */
static char *trim(const char *value, const char *pattern, char side, bool longest)
{
    size_t n = strlen(value);
    char *copy = cmd_strdup(value);
    if (side == '#') {
        for (size_t i = 0; i <= n; i++) {
            size_t cut = longest ? n - i : i;
            if (((unsigned char)value[cut] & 0xc0) == 0x80) continue;   /* inside a character */
            char saved = copy[cut];
            copy[cut] = 0;
            bool hit = cmd_match(pattern, copy, 0);
            copy[cut] = saved;
            if (hit) {
                memmove(copy, copy + cut, n - cut + 1);
                break;
            }
        }
    } else {
        for (size_t i = 0; i <= n; i++) {
            size_t cut = longest ? i : n - i;
            if (((unsigned char)value[cut] & 0xc0) == 0x80) continue;
            if (cmd_match(pattern, copy + cut, 0)) {
                copy[cut] = 0;
                break;
            }
        }
    }
    return copy;
}

static long text_length(const char *s)
{
    long n = 0;
    for (const char *end = s + strlen(s); s < end; n++) cmd_utf8_next(&s, end);
    return n;
}

static bool unset_error(const char *name, size_t n)
{
    sh_fail(2, "%.*s: parameter not set", (int)n, name);
    return false;
}

/* Expands a slice to one string without splitting. */
static char *expand_slice(const char *s, const char *end, int mode)
{
    struct xbuf x = {0};
    char *text = NULL;
    if (expand_into(&x, s, end, mode | M_SINGLE)) {
        struct cbuf out = {0};
        cbuf_reset(&out);
        for (size_t i = 0; i < x.text.n; i++)
            if (!(x.flags.s[i] & (F_BREAK | F_NULL))) cbuf_putc(&out, x.text.s[i]);
        text = out.s;
    }
    xbuf_free(&x);
    return text;
}

static char *slice_pattern(const char *s, const char *end, int mode)
{
    struct xbuf x = {0};
    char *text = NULL;
    if (expand_into(&x, s, end, mode | M_SINGLE)) {
        struct cbuf out = {0};
        cbuf_reset(&out);
        for (size_t i = 0; i < x.text.n; i++) {
            if (x.flags.s[i] & (F_BREAK | F_NULL)) continue;
            if ((x.flags.s[i] & F_QUOTED) && strchr("*?[]\\-!^", x.text.s[i])) cbuf_putc(&out, '\\');
            cbuf_putc(&out, x.text.s[i]);
        }
        text = out.s;
    }
    xbuf_free(&x);
    return text;
}

/* `s` is after "${", `end` at the closing brace. */
static bool expand_brace(struct xbuf *x, const char *s, const char *end, int mode)
{
    struct brace b;
    char scratch[32], number[32];
    if (!split_brace(s, end + 1, &b) || (!b.op && b.word != end)) {
        sh_fail(2, "${%.*s}: bad substitution", (int)(end - s), s);
        return false;
    }
    bool all = *b.name == '@' || *b.name == '*';
    if (b.length) {
        long n = all ? sh.nargs : 0;
        if (!all) {
            const char *v = parameter(b.name, b.name_len, scratch);
            if (!v && sh.opt_u) return unset_error(b.name, b.name_len);
            n = v ? text_length(v) : 0;
        }
        snprintf(number, sizeof(number), "%ld", n);
        put_value(x, number, mode);
        return true;
    }
    const char *value = all ? (sh.nargs ? sh.args[0] : NULL) : parameter(b.name, b.name_len, scratch);
    bool set = value && !(b.colon && !*value && (!all || sh.nargs == 1));
    int word_mode = (mode & ~M_ASSIGN) | M_BRACE | (mode & M_DQUOTE ? 0 : M_SPLIT);
    switch (b.op) {
    case '-':
        if (!set) return expand_into(x, b.word, end, word_mode);
        break;
    case '+':
        return !set || expand_into(x, b.word, end, word_mode);
    case '=':
        if (!set) {
            if (!is_name_start(*b.name)) {
                sh_fail(2, "%.*s: cannot assign in this way", (int)b.name_len, b.name);
                return false;
            }
            char *text = expand_slice(b.word, end, mode & M_DQUOTE ? M_DQUOTE | M_BRACE : M_BRACE);
            if (!text) return false;
            char *name = cmd_strndup(b.name, b.name_len);
            bool ok = var_set(name, text, 0);
            free(name);
            if (ok) put_value(x, text, mode);
            free(text);
            if (!ok) sh_fail(2, "%.*s: is read-only", (int)b.name_len, b.name);
            return ok;
        }
        break;
    case '?':
        if (!set) {
            char *text = expand_slice(b.word, end, 0);
            if (text) sh_fail(2, "%.*s: %s", (int)b.name_len, b.name, *text ? text : "parameter not set");
            free(text);
            return false;
        }
        break;
    case '#': case '%': {
        if (!value && sh.opt_u && !all) return unset_error(b.name, b.name_len);
        char *pattern = slice_pattern(b.word, end, 0);
        if (!pattern) return false;
        char *text = trim(value ? value : "", pattern, b.op, b.twice);
        put_value(x, text, mode);
        free(text);
        free(pattern);
        return true;
    }
    }
    if (all) {
        put_all_args(x, *b.name, mode);
        return true;
    }
    if (!value && sh.opt_u) return unset_error(b.name, b.name_len);
    if (value) put_value(x, value, mode);
    return true;
}

/* --- command substitution --------------------------------------------------------------------- */
static bool run_substitution(struct xbuf *x, const char *s, const char *end, int mode)
{
    int fds[2];
    if (pipe(fds)) {
        sh_fail(2, "cannot create a pipe: %s", strerror(errno));
        return false;
    }
    pid_t pid = job_fork(NULL, false);
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        sh_fail(2, "cannot fork: %s", strerror(errno));
        return false;
    }
    if (pid == 0) {
        close(fds[0]);
        if (fds[1] != 1) {
            dup2(fds[1], 1);
            close(fds[1]);
        }
        enter_subshell();
        run_text(s, end - s);
        sh_exit(sh.status);
    }
    close(fds[1]);
    char buf[4096];
    struct cbuf out = {0};
    cbuf_reset(&out);
    for (;;) {
        ssize_t n = read(fds[0], buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        for (ssize_t i = 0; i < n; i++)
            if (buf[i]) cbuf_putc(&out, buf[i]);
    }
    close(fds[0]);
    sh.subst_status = wait_pid(pid);
    while (out.n && out.s[out.n - 1] == '\n') out.s[--out.n] = 0;
    put_value(x, out.s, mode);
    cbuf_free(&out);
    return !sh.unwind;
}

static bool expand_dollar(struct xbuf *x, const char **ps, const char *end, int mode)
{
    const char *s = *ps, *after = scan_dollar(s, end, mode & (M_DQUOTE | M_HERE | M_ARITH));
    char scratch[32];
    if (!after || after > end) {
        sh_fail(2, "%s", scan_error ? scan_error : "bad substitution");
        return false;
    }
    char c = s + 1 < end ? s[1] : 0;
    *ps = after;
    if (c == '{') return expand_brace(x, s + 2, after - 1, mode);
    if (c == '(') {
        if (s[2] == '(' && scan_arith(s, end) == after) {
            char *text = expand_slice(s + 3, after - 2, M_ARITH);
            long long value;
            bool ok = text && arith_eval(text, &value);
            free(text);
            if (!ok) return false;
            snprintf(scratch, sizeof(scratch), "%lld", value);
            put_value(x, scratch, mode);
            return true;
        }
        return run_substitution(x, s + 2, after - 1, mode);
    }
    if (c == '\'' && !(mode & (M_DQUOTE | M_HERE | M_ARITH))) {
        put(x, 0, F_NULL);
        for (s += 2; s < after - 1; s++) {
            static const char from[] = "abefnrtv\\'\"", to[] = "\a\b\033\f\n\r\t\v\\'\"";
            const char *hit;
            if (*s != '\\') put(x, *s, F_QUOTED);
            else if (*++s && (hit = strchr(from, *s))) put(x, to[hit - from], F_QUOTED);
            else if (*s == 'x' && isxdigit((unsigned char)s[1])) {
                char hex[3] = {s[1], isxdigit((unsigned char)s[2]) ? s[2] : 0};
                char v = (char)strtol(hex, NULL, 16);
                s += strlen(hex);
                if (v) put(x, v, F_QUOTED);
            } else if (*s >= '0' && *s <= '7') {
                int v = 0, n = 0;
                for (; n < 3 && s[n] >= '0' && s[n] <= '7'; n++) v = v * 8 + (s[n] - '0');
                s += n - 1;
                if (v & 255) put(x, (char)v, F_QUOTED);
            } else {
                put(x, '\\', F_QUOTED);
                put(x, *s, F_QUOTED);
            }
        }
        return true;
    }
    size_t n = name_length(s + 1, end);
    if (!n && c && (isdigit((unsigned char)c) || strchr("@*#?$!-", c))) n = 1;
    if (!n) {
        put(x, '$', mode & M_DQUOTE ? F_QUOTED : 0);
        return true;
    }
    *ps = s + 1 + n;
    if (c == '@' || c == '*') {
        put_all_args(x, c, mode);
        return true;
    }
    const char *value = parameter(s + 1, n, scratch);
    if (!value && sh.opt_u) return unset_error(s + 1, n);
    if (value) put_value(x, value, mode);
    return true;
}

static bool expand_backquote(struct xbuf *x, const char **ps, const char *end, int mode)
{
    const char *after = scan_backquote(*ps, end);
    if (!after || after > end) {
        sh_fail(2, "syntax error: unterminated backquote");
        return false;
    }
    struct cbuf text = {0};
    cbuf_reset(&text);
    for (const char *s = *ps + 1; s < after - 1; s++) {
        if (*s == '\\' && s + 1 < after - 1 &&
            (strchr("$`\\", s[1]) || (s[1] == '"' && (mode & M_DQUOTE)))) s++;
        cbuf_putc(&text, *s);
    }
    *ps = after;
    bool ok = run_substitution(x, text.s, text.s + text.n, mode);
    cbuf_free(&text);
    return ok;
}

static bool expand_into(struct xbuf *x, const char *s, const char *end, int mode)
{
    bool quoted = mode & (M_DQUOTE | M_HERE | M_ARITH);
    int literal = quoted ? F_QUOTED : mode & M_SPLIT ? F_SPLIT : 0;
    if (!quoted && s < end && *s == '~') s = expand_tilde(x, s, end, mode);
    while (s < end) {
        char c = *s;
        if (c == '$') {
            if (!expand_dollar(x, &s, end, mode)) return false;
        } else if (c == '`') {
            if (!expand_backquote(x, &s, end, mode)) return false;
        } else if (c == '\\' && s + 1 < end) {
            char next = s[1];
            if (next == '\n') s += 2;
            else if (!quoted || strchr("$`\\", next) || (next == '"' && !(mode & M_HERE)) ||
                     (next == '}' && (mode & M_BRACE))) {
                put(x, next, F_QUOTED);
                s += 2;
            } else {
                put(x, c, F_QUOTED);
                s++;
            }
        } else if (c == '\'' && !quoted) {
            put(x, 0, F_NULL);
            for (s++; s < end && *s != '\''; s++) put(x, *s, F_QUOTED);
            s++;
        } else if (c == '"' && (mode & M_ARITH)) {
            s++;
        } else if (c == '"' && (!(mode & M_HERE) || (mode & M_BRACE))) {
            const char *after = scan_dquote(s, end);
            if (!after || after > end) {
                sh_fail(2, "syntax error: unterminated quoted string");
                return false;
            }
            size_t before = x->text.n;
            bool had = x->no_args;
            x->no_args = false;
            if (!expand_into(x, s + 1, after - 1, (mode & M_SINGLE) | M_DQUOTE)) return false;
            /* "" is a field, but "$@" without parameters is none. */
            if (x->text.n == before && !x->no_args) put(x, 0, F_NULL);
            x->no_args = had;
            s = after;
        } else {
            put(x, c, literal);
            s++;
            if (c == ':' && (mode & M_ASSIGN) && s < end && *s == '~') s = expand_tilde(x, s, end, mode);
        }
    }
    return true;
}

/* --- fields ------------------------------------------------------------------------------------- */
void fields_add(struct fields *f, char *text)
{
    if (f->n + 2 > f->cap) f->v = cmd_realloc(f->v, (f->cap = f->cap ? f->cap * 2 : 8) * sizeof(*f->v));
    f->v[f->n++] = text;
    f->v[f->n] = NULL;
}

void fields_free(struct fields *f)
{
    for (int i = 0; i < f->n; i++) free(f->v[i]);
    free(f->v);
    *f = (struct fields){0};
}

static void finish_field(struct xbuf *f, struct fields *out)
{
    bool glob = false;
    if (!sh.opt_f)
        for (size_t i = 0; i < f->text.n; i++)
            if (!(f->flags.s[i] & F_QUOTED) && strchr("*?[", f->text.s[i])) glob = true;
    int before = out->n;
    if (glob) {
        struct cbuf pattern = {0};
        for (size_t i = 0; i < f->text.n; i++) {
            if ((f->flags.s[i] & F_QUOTED) && strchr("*?[]\\-!^", f->text.s[i])) cbuf_putc(&pattern, '\\');
            cbuf_putc(&pattern, f->text.s[i]);
        }
        glob_expand(pattern.s, out);
        cbuf_free(&pattern);
    }
    if (out->n == before) fields_add(out, cmd_strndup(f->text.n ? f->text.s : "", f->text.n));
    cbuf_reset(&f->text);
    cbuf_reset(&f->flags);
}

static void split_fields(const struct xbuf *x, struct fields *out)
{
    struct xbuf field = {0};
    const char *separators = ifs();
    bool open = false;          /* the current field exists, maybe empty */
    bool after_blank = false;   /* ended by a blank: "a : b" has two fields */
    cbuf_reset(&field.text);
    cbuf_reset(&field.flags);
    for (size_t i = 0; i < x->text.n; i++) {
        char c = x->text.s[i];
        int flags = x->flags.s[i];
        if (flags & F_NULL) {
            open = true;
        } else if (flags & F_BREAK) {
            if (open) finish_field(&field, out);
            open = after_blank = false;
        } else if ((flags & F_SPLIT) && strchr(separators, c)) {
            if (c == ' ' || c == '\t' || c == '\n') {
                if (open) finish_field(&field, out), after_blank = true;
            } else {
                if (open || !after_blank) finish_field(&field, out);
                after_blank = false;
            }
            open = false;
        } else {
            put(&field, c, flags);
            open = true;
            after_blank = false;
        }
    }
    if (open) finish_field(&field, out);
    xbuf_free(&field);
}

bool expand_word(const char *raw, struct fields *out)
{
    struct xbuf x = {0};
    bool ok = expand_into(&x, raw, raw + strlen(raw), 0);
    if (ok) split_fields(&x, out);
    xbuf_free(&x);
    return ok;
}

char *expand_single(const char *raw, bool assignment)
{
    const char *end = raw + strlen(raw);
    size_t name = assignment ? name_length(raw, end) : 0;
    if (!name || raw[name] != '=') return expand_slice(raw, end, 0);
    char *value = expand_slice(raw + name + 1, end, M_ASSIGN);
    if (!value) return NULL;
    struct cbuf out = {0};
    cbuf_add(&out, raw, name + 1);
    cbuf_str(&out, value);
    free(value);
    return out.s;
}

char *expand_pattern(const char *raw)
{
    return slice_pattern(raw, raw + strlen(raw), 0);
}

char *expand_here(const char *body)
{
    return expand_slice(body, body + strlen(body), M_HERE);
}

/* --- pathname expansion ------------------------------------------------------------------------------ */
static bool has_magic(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\') i++;
        else if (strchr("*?[", s[i])) return true;
    }
    return false;
}

static void add_unescaped(struct cbuf *b, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\' && i + 1 < n) i++;
        cbuf_putc(b, s[i]);
    }
}

/* `path` holds the directories matched so far, with a trailing slash. */
static void glob_level(struct cbuf *path, const char *pattern, struct fields *out)
{
    size_t base = path->n;
    struct stat st;
    while (*pattern == '/') cbuf_putc(path, *pattern++);
    size_t n = strcspn(pattern, "/");
    bool last = !pattern[n];
    if (!n || !has_magic(pattern, n)) {
        add_unescaped(path, pattern, n);
        if (last) {
            if (path->n && !lstat(path->s, &st)) fields_add(out, cmd_strdup(path->s));
        } else if (cmd_is_dir(path->s)) {
            glob_level(path, pattern + n, out);
        }
    } else {
        DIR *d = opendir(path->n ? path->s : ".");
        char *part = cmd_strndup(pattern, n);
        size_t here = path->n;
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) {
                if (part[0] != '.') continue;
            }
            if (!cmd_match(part, e->d_name, CMD_MATCH_PERIOD)) continue;
            cbuf_str(path, e->d_name);
            if (last) fields_add(out, cmd_strdup(path->s));
            else if (cmd_is_dir(path->s)) glob_level(path, pattern + n, out);
            path->n = here;
            path->s[here] = 0;
        }
        if (d) closedir(d);
        free(part);
    }
    path->n = base;
    path->s[base] = 0;
}

static int compare_text(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

void glob_expand(const char *pattern, struct fields *out)
{
    struct cbuf path = {0};
    int first = out->n;
    cbuf_reset(&path);
    glob_level(&path, pattern, out);
    cbuf_free(&path);
    if (out->n > first) qsort(out->v + first, out->n - first, sizeof(*out->v), compare_text);
}

/* --- prompts --------------------------------------------------------------------------------------------- */
char *expand_prompt(const char *s)
{
    struct cbuf out = {0};
    const char *end = s + strlen(s);
    char text[256];
    cbuf_reset(&out);
    while (s < end) {
        if (*s == '$') {
            const char *after = scan_dollar(s, end, true);
            size_t n = name_length(s + 1, end);
            if (after && (s[1] == '(' || s[1] == '{')) {}
            else if (n) after = s + 1 + n;
            else after = NULL;
            char *value = after ? expand_slice(s, after, M_DQUOTE) : NULL;
            if (value) {
                cbuf_str(&out, value);
                free(value);
                s = after;
                continue;
            }
        }
        if (*s != '\\' || s + 1 >= end) {
            cbuf_putc(&out, *s++);
            continue;
        }
        s++;
        switch (*s++) {
        case 'u': cbuf_str(&out, cmd_uid_name(geteuid())); break;
        case 'h':
            if (gethostname(text, sizeof(text))) strcpy(text, "?");
            text[sizeof(text) - 1] = 0;
            text[strcspn(text, ".")] = 0;
            cbuf_str(&out, text);
            break;
        case 'w': case 'W': {
            const char *cwd = var_get("PWD"), *home = var_get("HOME");
            size_t n = home ? strlen(home) : 0;
            if (!cwd) cwd = "?";
            bool in_home = n > 1 && !strncmp(cwd, home, n) && (!cwd[n] || cwd[n] == '/');
            if (s[-1] == 'W' && !(in_home && !cwd[n])) cbuf_str(&out, cwd[1] ? cmd_basename(cwd) : cwd);
            else if (in_home) cbuf_putc(&out, '~'), cbuf_str(&out, cwd + n);
            else cbuf_str(&out, cwd);
            break;
        }
        case 't': {
            time_t now = time(NULL);
            strftime(text, sizeof(text), "%H:%M:%S", localtime(&now));
            cbuf_str(&out, text);
            break;
        }
        case '$': cbuf_putc(&out, geteuid() ? '$' : '#'); break;
        case '?': cbuf_printf(&out, "%d", sh.status); break;
        case 'n': cbuf_putc(&out, '\n'); break;
        case 'a': cbuf_putc(&out, '\a'); break;
        case 'e': cbuf_putc(&out, '\033'); break;
        case '0':
            if (!strncmp(s, "33", 2)) cbuf_putc(&out, '\033'), s += 2;
            break;
        case '[': case ']': break;      /* the editor finds escape sequences itself */
        case '\\': cbuf_putc(&out, '\\'); break;
        default: cbuf_putc(&out, '\\'), cbuf_putc(&out, s[-1]);
        }
    }
    return out.s;
}
