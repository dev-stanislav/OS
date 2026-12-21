/* echo, printf and test, used as shell builtins and as programs. */
#include <cmd.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Prints the escape after a backslash at *sp; false for \c (stop). */
static bool put_escape(const char **sp, bool octal_needs_zero)
{
    static const char from[] = "abefnrtv\\\"'", to[] = "\a\b\033\f\n\r\t\v\\\"'";
    const char *s = *sp, *hit;
    if (*s == 'c') return false;
    if (*s && (hit = strchr(from, *s))) {
        putchar(to[hit - from]);
        s++;
    } else if (*s >= '0' && *s <= '7' && (!octal_needs_zero || *s == '0')) {
        int value = 0, digits = octal_needs_zero ? 4 : *s == '0' ? 4 : 3;
        while (digits-- && *s >= '0' && *s <= '7') value = value * 8 + (*s++ - '0');
        putchar(value & 255);
    } else if (*s == 'x' && isxdigit((unsigned char)s[1])) {
        int value = 0;
        s++;
        for (int i = 0; i < 2 && isxdigit((unsigned char)*s); i++, s++)
            value = value * 16 + (isdigit((unsigned char)*s) ? *s - '0' : (*s | 32) - 'a' + 10);
        putchar(value);
    } else {
        putchar('\\');
        if (*s) putchar(*s++);
    }
    *sp = s;
    return true;
}

int cmd_echo(int argc, char **argv)
{
    bool newline = true, escapes = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (argv[i][1 + strspn(argv[i] + 1, "neE")]) break;
        for (const char *p = argv[i] + 1; *p; p++) {
            if (*p == 'n') newline = false;
            else escapes = *p == 'e';
        }
    }
    for (int first = i; i < argc; i++) {
        if (i > first) putchar(' ');
        for (const char *s = argv[i]; *s;) {
            if (*s != '\\' || !escapes) putchar(*s++);
            else if (s++, !put_escape(&s, true)) return 0;
        }
    }
    if (newline) putchar('\n');
    return 0;
}

/* --- printf ---------------------------------------------------------------------- */
enum { MAX_FIELD = 1 << 20 };  /* widths: more is surely a mistake */
static int printf_status;

static long long integer(const char *s)
{
    char *end;
    if ((*s == '\'' || *s == '"') && s[1]) {
        const char *p = s + 1;
        return cmd_utf8_next(&p, s + strlen(s));
    }
    errno = 0;
    long long v = strtoll(s, &end, 0);
    if (errno == ERANGE && *s != '-') errno = 0, v = (long long)strtoull(s, &end, 0);
    if (errno || (end == s && *s) || *end) {
        cmd_errx("printf: %s: %s", s, errno ? "out of range" : "not a valid number");
        printf_status = 1;
    }
    return v;
}

static double number(const char *s)
{
    char *end;
    if ((*s == '\'' || *s == '"') && s[1]) return (unsigned char)s[1];
    double v = strtod(s, &end);
    if ((end == s && *s) || *end) {
        cmd_errx("printf: %s: not a valid number", s);
        printf_status = 1;
    }
    return v;
}

int cmd_printf(int argc, char **argv)
{
    int i = 1;
    if (i < argc && !strcmp(argv[i], "--")) i++;
    if (i >= argc) {
        cmd_errx("usage: printf format [argument...]");
        return 2;
    }
    const char *format = argv[i++];
    printf_status = 0;
    bool consumed;
    do {
        consumed = false;
        for (const char *s = format; *s;) {
            if (*s == '\\') {
                s++;
                if (!put_escape(&s, false)) return printf_status;
                continue;
            }
            if (*s != '%') {
                putchar(*s++);
                continue;
            }
            if (*++s == '%') {
                putchar('%');
                s++;
                continue;
            }
            /* Rebuild the conversion with '*' resolved and our own length. */
            char spec[64] = "%";
            size_t n = 1;
            long long stars[2] = {0, -1};
            while (*s && strchr("-+ #0", *s) && n < 8) spec[n++] = *s++;
            for (int part = 0; part < 2; part++) {
                if (part) {
                    if (*s != '.') break;
                    s++;
                    stars[1] = 0;
                }
                if (*s == '*') {
                    stars[part] = i < argc ? integer(argv[i++]) : 0;
                    consumed = true;
                    s++;
                } else {
                    while (isdigit((unsigned char)*s)) {
                        if (stars[part] < MAX_FIELD) stars[part] = stars[part] * 10 + (*s - '0');
                        s++;
                    }
                }
            }
            int width = stars[0] > MAX_FIELD ? MAX_FIELD : stars[0] < -MAX_FIELD ? -MAX_FIELD : (int)stars[0];
            int precision = stars[1] > MAX_FIELD ? MAX_FIELD : stars[1] < 0 ? -1 : (int)stars[1];
            while (*s && strchr("hlLjzt", *s)) s++;
            char conversion = *s;
            if (!conversion || !strchr("diouxXeEfFgGaAcsb", conversion)) {
                cmd_errx("printf: %%%c: invalid conversion", conversion ? conversion : ' ');
                return 1;
            }
            s++;
            const char *arg = i < argc ? argv[i++] : NULL;
            consumed |= arg != NULL;
            if (conversion == 'b') {
                /* The text may hold NUL characters, so there is no padding. */
                for (const char *p = arg ? arg : ""; *p;) {
                    if (*p != '\\') putchar(*p++);
                    else if (p++, !put_escape(&p, false)) return printf_status;
                }
            } else if (conversion == 's' || conversion == 'c') {
                const char *text = arg ? arg : "";
                int shown = (int)strlen(text);
                if (conversion == 'c') shown = shown ? 1 : 0;
                else if (precision >= 0 && precision < shown) shown = precision;
                int fill = (width < 0 ? -width : width) - shown;
                bool left = width < 0 || memchr(spec, '-', n);
                for (int k = 0; !left && k < fill; k++) putchar(' ');
                fwrite(text, 1, shown, stdout);
                for (int k = 0; left && k < fill; k++) putchar(' ');
            } else if (strchr("diouxX", conversion)) {
                snprintf(spec + n, sizeof(spec) - n, "*.*ll%c", conversion);
                printf(spec, width, precision, arg ? integer(arg) : 0LL);
            } else {
                snprintf(spec + n, sizeof(spec) - n, "*.*%c", conversion);
                printf(spec, width, precision, arg ? number(arg) : 0.0);
            }
        }
    } while (consumed && i < argc);
    return printf_status;
}

/* --- test ------------------------------------------------------------------------------- */
struct test {
    char **v;
    int n;                      /* arguments left */
    bool error;
};

static bool test_error(struct test *t, const char *fmt, const char *what)
{
    if (!t->error) cmd_errx(fmt, what);
    t->error = true;
    return false;
}

static long long test_number(struct test *t, const char *s)
{
    char *end;
    errno = 0;
    while (isspace((unsigned char)*s)) s++;
    long long v = strtoll(s, &end, 10);
    while (isspace((unsigned char)*end)) end++;
    if (errno || end == s || *end) test_error(t, "%s: not a number", s);
    return v;
}

static bool is_unary(const char *s)
{
    return s[0] == '-' && s[1] && !s[2] && strchr("bcdefghkLnprSstuwxz", s[1]);
}

static bool unary(struct test *t, char op, const char *arg)
{
    struct stat st;
    switch (op) {
    case 'n': return *arg != 0;
    case 'z': return !*arg;
    case 't': return isatty((int)test_number(t, arg));
    case 'r': return !access(arg, R_OK);
    case 'w': return !access(arg, W_OK);
    case 'x': return !access(arg, X_OK);
    case 'h': case 'L': return !lstat(arg, &st) && S_ISLNK(st.st_mode);
    }
    if (stat(arg, &st)) return false;
    switch (op) {
    case 'e': return true;
    case 'f': return S_ISREG(st.st_mode);
    case 'd': return S_ISDIR(st.st_mode);
    case 'b': return S_ISBLK(st.st_mode);
    case 'c': return S_ISCHR(st.st_mode);
    case 'p': return S_ISFIFO(st.st_mode);
    case 'S': return S_ISSOCK(st.st_mode);
    case 's': return st.st_size > 0;
    case 'g': return st.st_mode & S_ISGID;
    case 'u': return st.st_mode & S_ISUID;
    case 'k': return st.st_mode & S_ISVTX;
    }
    return false;
}

static int binary_operator(const char *s)
{
    static const char *const names[] = {"=", "==", "!=", "<", ">", "-eq", "-ne", "-lt", "-le", "-gt", "-ge",
                                        "-nt", "-ot", "-ef"};
    for (size_t i = 0; i < CMD_COUNT(names); i++)
        if (!strcmp(s, names[i])) return (int)i;
    return -1;
}

static bool binary(struct test *t, const char *a, int op, const char *b)
{
    struct stat x, y;
    if (op < 5) {
        int c = strcmp(a, b);
        return op < 2 ? !c : op == 2 ? c != 0 : op == 3 ? c < 0 : c > 0;
    }
    if (op < 11) {
        long long p = test_number(t, a), q = test_number(t, b);
        if (t->error) return false;
        switch (op) {
        case 5: return p == q;
        case 6: return p != q;
        case 7: return p < q;
        case 8: return p <= q;
        case 9: return p > q;
        default: return p >= q;
        }
    }
    bool have_x = !stat(a, &x), have_y = !stat(b, &y);
    if (op == 13) return have_x && have_y && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
    if (!have_x || !have_y) return op == 11 ? have_x && !have_y : have_y && !have_x;
    long long delta = (long long)x.st_mtim.tv_sec - y.st_mtim.tv_sec;
    if (!delta) delta = (long long)x.st_mtim.tv_nsec - y.st_mtim.tv_nsec;
    return op == 11 ? delta > 0 : delta < 0;
}

static bool test_or(struct test *t);

static bool test_primary(struct test *t)
{
    if (!t->n) return test_error(t, "%s: argument expected", "test");
    if (t->n >= 3 && binary_operator(t->v[1]) >= 0) {
        bool r = binary(t, t->v[0], binary_operator(t->v[1]), t->v[2]);
        t->v += 3, t->n -= 3;
        return r;
    }
    if (!strcmp(t->v[0], "!") && t->n > 1) {
        t->v++, t->n--;
        return !test_primary(t);
    }
    if (!strcmp(t->v[0], "(") && t->n > 1) {
        t->v++, t->n--;
        bool r = test_or(t);
        if (!t->n || strcmp(t->v[0], ")")) return test_error(t, "%s expected", "')'");
        t->v++, t->n--;
        return r;
    }
    if (t->n >= 2 && is_unary(t->v[0])) {
        bool r = unary(t, t->v[0][1], t->v[1]);
        t->v += 2, t->n -= 2;
        return r;
    }
    t->v++, t->n--;
    return *t->v[-1] != 0;
}

static bool test_and(struct test *t)
{
    bool r = test_primary(t);
    while (!t->error && t->n && !strcmp(t->v[0], "-a")) {
        t->v++, t->n--;
        if (!test_primary(t)) r = false;
    }
    return r;
}

static bool test_or(struct test *t)
{
    bool r = test_and(t);
    while (!t->error && t->n && !strcmp(t->v[0], "-o")) {
        t->v++, t->n--;
        if (test_and(t)) r = true;
    }
    return r;
}

/* Up to four arguments the meaning depends only on their number, which keeps
 * [ "$x" = "$y" ] right even when $x looks like an operator. */
static bool test_counted(struct test *t)
{
    char **v = t->v;
    int n = t->n, op;
    if (n == 0) return false;
    if (n == 1) return *v[0] != 0;
    if (n == 2) {
        if (!strcmp(v[0], "!")) return !*v[1];
        if (is_unary(v[0])) return unary(t, v[0][1], v[1]);
        return test_error(t, "%s: unknown operator", v[0]);
    }
    if (n == 3 && (op = binary_operator(v[1])) >= 0) return binary(t, v[0], op, v[2]);
    if (n == 3 && !strcmp(v[1], "-a")) return *v[0] && *v[2];
    if (n == 3 && !strcmp(v[1], "-o")) return *v[0] || *v[2];
    if ((n == 3 || n == 4) && !strcmp(v[0], "!")) {
        t->v++, t->n--;
        return !test_counted(t);
    }
    if ((n == 3 || n == 4) && !strcmp(v[0], "(") && !strcmp(v[n - 1], ")")) {
        t->v++, t->n -= 2;
        return test_counted(t);
    }
    bool r = test_or(t);
    if (!t->error && t->n) return test_error(t, "%s: unexpected argument", t->v[0]);
    return r;
}

int cmd_test(int argc, char **argv)
{
    struct test t = {.v = argv + 1, .n = argc - 1};
    if (!strcmp(cmd_basename(argv[0]), "[")) {
        if (argc < 2 || strcmp(argv[argc - 1], "]")) {
            cmd_errx("missing ]");
            return 2;
        }
        t.n--;
    }
    bool r = test_counted(&t);
    return t.error ? 2 : !r;
}
