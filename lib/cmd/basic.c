/* Diagnostics, options, memory, numbers and line input. */
#include <cmd.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

const char *cmd_name = "?";
int cmd_status, cmd_usage_status = 1;

void cmd_init(int argc, char **argv, const char *help)
{
    if (argc > 0 && argv[0]) cmd_name = cmd_basename(argv[0]);
    if (*cmd_name == '-') cmd_name++;       /* login shells */
    if (help && argc > 1 && !strcmp(argv[1], "--help")) {
        fputs(help, stdout);
        exit(cmd_finish());
    }
}

static void report(int error, const char *fmt, va_list ap)
{
    fflush(stdout);                 /* keep the order on a shared terminal */
    fprintf(stderr, "%s: ", cmd_name);
    if (fmt) vfprintf(stderr, fmt, ap);
    if (error) fprintf(stderr, ": %s", strerror(error));
    fputc('\n', stderr);
}

void cmd_err(const char *fmt, ...)
{
    int error = errno;
    va_list ap;
    va_start(ap, fmt);
    report(error, fmt, ap);
    va_end(ap);
    cmd_status = 1;
}

void cmd_errx(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    report(0, fmt, ap);
    va_end(ap);
    cmd_status = 1;
}

void cmd_die(int status, const char *fmt, ...)
{
    int error = errno;
    va_list ap;
    va_start(ap, fmt);
    report(error, fmt, ap);
    va_end(ap);
    exit(status);
}

void cmd_diex(int status, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    report(0, fmt, ap);
    va_end(ap);
    exit(status);
}

void cmd_usage(const char *fmt, ...)
{
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        report(0, fmt, ap);
        va_end(ap);
    }
    fprintf(stderr, "Try '%s --help' for more information.\n", cmd_name);
    exit(cmd_usage_status);
}

int cmd_finish(void)
{
    if (fflush(stdout) || ferror(stdout)) {
        if (errno != EPIPE) cmd_err("write error");
        if (!cmd_status) cmd_status = 1;
    }
    return cmd_status;
}

/* --- options ------------------------------------------------------------- */
char *cmd_optarg;
int cmd_optind;
static char **opt_pos;          /* next argument to look at; NULL = not started */
static char **opt_end;
static const char *opt_cluster; /* rest of "-abc" */

static const char *find_short(const char *shorts, int c)
{
    if (c == ':' || c == '?' || c == '+' || c == '#') return NULL;
    return strchr(shorts, c);
}

/* Finds the short option for "name" or "name=value"; unique prefixes count. */
static int find_long(const char *longs, const char *arg, const char **value)
{
    size_t n = strcspn(arg, "=");
    *value = arg[n] ? arg + n + 1 : NULL;
    int found = 0, matches = 0;
    for (const char *p = longs; p && *p;) {
        size_t len = strcspn(p, ":"), whole = strcspn(p, " ");
        if (len >= n && !strncmp(p, arg, n)) {
            if (len == n) return p[len + 1];
            if (found != p[len + 1]) matches++;
            found = p[len + 1];
        }
        p += whole;
        while (*p == ' ') p++;
    }
    return matches == 1 ? found : 0;
}

static bool is_number_option(const char *shorts, const char *arg)
{
    if (!strchr(shorts, '#') || !isdigit((unsigned char)arg[1])) return false;
    return arg[1 + strspn(arg + 1, "0123456789")] == 0;
}

/* Does the option argument `arg` consume the following one as its value? */
static bool takes_next(const char *shorts, const char *longs, const char *arg)
{
    const char *value;
    if (arg[1] == '-') {
        int c = find_long(longs, arg + 2, &value);
        const char *spec = c ? find_short(shorts, c) : NULL;
        return spec && spec[1] == ':' && !value;
    }
    for (const char *p = arg + 1; *p; p++) {
        const char *spec = find_short(shorts, *p);
        if (!spec) return false;
        if (spec[1] == '?') return false;
        if (spec[1] == ':') return !p[1];
    }
    return false;
}

/* Moves the options in front of the operands, keeping both in order. */
static void permute(int argc, char **argv, const char *shorts, const char *longs)
{
    char **operands = cmd_alloc((argc + 1) * sizeof(*operands));
    int out = 1, count = 0, i;
    bool marker = false;
    for (i = 1; i < argc; i++) {
        char *arg = argv[i];
        if (!strcmp(arg, "--")) {
            i++;
            marker = true;
            break;
        }
        if (arg[0] != '-' || !arg[1]) {
            if (shorts[0] == '+') break;
            operands[count++] = arg;
            continue;
        }
        argv[out++] = arg;
        if (!is_number_option(shorts, arg) && takes_next(shorts, longs, arg) && i + 1 < argc)
            argv[out++] = argv[++i];
    }
    opt_end = argv + out;
    if (marker) argv[out++] = "--";              /* argc must stay right */
    cmd_optind = out;
    while (i < argc) operands[count++] = argv[i++];
    memcpy(argv + out, operands, count * sizeof(*operands));
    argv[out + count] = NULL;
    free(operands);
    opt_pos = argv + 1;
}

int cmd_getopt(int argc, char **argv, const char *shorts, const char *longs)
{
    if (!opt_pos) permute(argc, argv, shorts, longs);
    cmd_optarg = NULL;
    if (!opt_cluster) {
        if (opt_pos >= opt_end) {
            opt_pos = NULL;                     /* ready for another vector */
            return -1;
        }
        char *arg = *opt_pos++;
        if (is_number_option(shorts, arg)) {
            cmd_optarg = arg + 1;
            return '#';
        }
        if (arg[1] == '-') {
            const char *value;
            int c = find_long(longs, arg + 2, &value);
            if (!c && !strcmp(arg, "--help")) c = 'h';  /* only if declared */
            const char *spec = c ? find_short(shorts, c) : NULL;
            if (!spec) cmd_usage("unknown option '%s'", arg);
            if (spec[1] == ':') {
                if (!value && opt_pos >= opt_end) cmd_usage("option '%s' needs an argument", arg);
                cmd_optarg = value ? (char *)value : *opt_pos++;
            } else if (value && spec[1] != '?') {
                cmd_usage("option '%s' takes no argument", arg);
            } else {
                cmd_optarg = (char *)value;
            }
            return c;
        }
        opt_cluster = arg + 1;
    }
    int c = (unsigned char)*opt_cluster++;
    const char *spec = find_short(shorts, c);
    if (!spec) cmd_usage("unknown option '-%c'", c);
    if (spec[1] == ':' || spec[1] == '?') {
        if (*opt_cluster) cmd_optarg = (char *)opt_cluster;
        else if (spec[1] == ':') {
            if (opt_pos >= opt_end) cmd_usage("option '-%c' needs an argument", c);
            cmd_optarg = *opt_pos++;
        }
        opt_cluster = NULL;
    } else if (!*opt_cluster) {
        opt_cluster = NULL;
    }
    return c;
}

/* --- memory ----------------------------------------------------------------- */
static _Noreturn void no_memory(void)
{
    static const char text[] = ": out of memory\n";
    if (write(2, cmd_name, strlen(cmd_name)) < 0 || write(2, text, sizeof(text) - 1) < 0) _exit(126);
    _exit(125);
}

void *cmd_alloc(size_t size)
{
    void *p = calloc(1, size ? size : 1);
    if (!p) no_memory();
    return p;
}

void *cmd_realloc(void *old, size_t size)
{
    void *p = realloc(old, size ? size : 1);
    if (!p) no_memory();
    return p;
}

char *cmd_strndup(const char *s, size_t n)
{
    char *p = cmd_alloc(n + 1);
    memcpy(p, s, n);
    return p;
}

char *cmd_strdup(const char *s)
{
    return cmd_strndup(s, strlen(s));
}

void cbuf_reserve(struct cbuf *b, size_t extra)
{
    if (extra > SIZE_MAX / 2 - b->n) no_memory();
    size_t need = b->n + extra + 1;
    if (need <= b->cap) return;
    size_t cap = b->cap ? b->cap : 32;
    while (cap < need) cap *= 2;
    b->s = cmd_realloc(b->s, cap);
    b->cap = cap;
}

void cbuf_putc(struct cbuf *b, char c)
{
    if (b->n + 1 >= b->cap) cbuf_reserve(b, 1);
    b->s[b->n++] = c;
    b->s[b->n] = 0;
}

void cbuf_add(struct cbuf *b, const char *s, size_t n)
{
    cbuf_reserve(b, n);
    if (n) memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = 0;
}

void cbuf_str(struct cbuf *b, const char *s)
{
    cbuf_add(b, s, strlen(s));
}

void cbuf_printf(struct cbuf *b, const char *fmt, ...)
{
    va_list ap, again;
    va_start(ap, fmt);
    va_copy(again, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    if (n > 0) {
        cbuf_reserve(b, n);
        vsnprintf(b->s + b->n, n + 1, fmt, again);
        b->n += n;
    }
    va_end(again);
    va_end(ap);
}

void cbuf_reset(struct cbuf *b)
{
    cbuf_reserve(b, 0);
    b->n = 0;
    b->s[0] = 0;
}

void cbuf_free(struct cbuf *b)
{
    free(b->s);
    *b = (struct cbuf){0};
}

/* --- numbers ------------------------------------------------------------------- */
char *cmd_human(char out[16], uint64_t bytes)
{
    static const char units[] = "KMGTPE";
    if (bytes < 1024) {
        snprintf(out, 16, "%u", (unsigned)bytes);
        return out;
    }
    /* Work in tenths of the unit and round up, as df and ls do. */
    int unit = -1;
    uint64_t whole = bytes, rest = 0;       /* rest: anything cut off so far? */
    do {
        rest = whole % 1024 + (rest ? 1 : 0);
        whole /= 1024;
        unit++;
    } while (whole >= 1024 && unit < 5);
    uint64_t tenths = whole * 10 + (rest * 10 + 1023) / 1024;
    if (tenths < 100) {
        snprintf(out, 16, "%u.%u%c", (unsigned)(tenths / 10), (unsigned)(tenths % 10), units[unit]);
    } else {
        whole += rest != 0;
        if (whole >= 1024 && unit < 5) snprintf(out, 16, "1.0%c", units[unit + 1]);
        else snprintf(out, 16, "%u%c", (unsigned)whole, units[unit]);
    }
    return out;
}

bool cmd_number(const char *s, long long min, long long max, long long *out)
{
    char *end;
    if (!*s || isspace((unsigned char)*s)) return false;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    if (errno || end == s || *end || v < min || v > max) return false;
    *out = v;
    return true;
}

bool cmd_size(const char *s, long long *out)
{
    char *end;
    if (!isdigit((unsigned char)*s)) return false;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    if (errno || end == s) return false;
    int shift = 0;
    switch (*end) {
    case 0: break;
    case 'k': case 'K': shift = 10; end++; break;
    case 'm': case 'M': shift = 20; end++; break;
    case 'g': case 'G': shift = 30; end++; break;
    case 't': case 'T': shift = 40; end++; break;
    default: return false;
    }
    if (*end == 'i' && end[1] == 'B') end += 2;
    else if (*end == 'B') end++;
    if (*end || v > LLONG_MAX >> shift) return false;
    *out = v << shift;
    return true;
}

bool cmd_duration(const char *s, double *seconds)
{
    /* Parsed by hand: strtod would accept "inf" and hexadecimal. */
    double v = 0, scale = 1;
    bool digits = false;
    for (; isdigit((unsigned char)*s); s++) v = v * 10 + (*s - '0'), digits = true;
    if (*s == '.')
        for (s++; isdigit((unsigned char)*s); s++) v += (*s - '0') * (scale /= 10), digits = true;
    if (!digits) return false;
    if (*s == 's') s++;
    else if (*s == 'm') v *= 60, s++;
    else if (*s == 'h') v *= 3600, s++;
    else if (*s == 'd') v *= 86400, s++;
    if (*s || v > 1e9) return false;
    *seconds = v;
    return true;
}

bool cmd_confirm(const char *fmt, ...)
{
    va_list ap;
    fflush(stdout);
    fprintf(stderr, "%s: ", cmd_name);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputs("? [y/N] ", stderr);
    fflush(stderr);
    int c, first = 0;
    while ((c = getchar()) != EOF && c != '\n')
        if (!first && !isspace(c)) first = c;
    return first == 'y' || first == 'Y';
}

static const struct {
    int number;
    const char *name;
} signals[] = {
    {SIGHUP, "HUP"}, {SIGINT, "INT"}, {SIGQUIT, "QUIT"}, {SIGILL, "ILL"}, {SIGTRAP, "TRAP"},
    {SIGABRT, "ABRT"}, {SIGBUS, "BUS"}, {SIGFPE, "FPE"}, {SIGKILL, "KILL"}, {SIGUSR1, "USR1"},
    {SIGSEGV, "SEGV"}, {SIGUSR2, "USR2"}, {SIGPIPE, "PIPE"}, {SIGALRM, "ALRM"},
    {SIGTERM, "TERM"}, {SIGCHLD, "CHLD"}, {SIGCONT, "CONT"}, {SIGSTOP, "STOP"},
    {SIGTSTP, "TSTP"}, {SIGTTIN, "TTIN"}, {SIGTTOU, "TTOU"}, {SIGWINCH, "WINCH"},
};

int cmd_signal_number(const char *name)
{
    long long n;
    if (cmd_number(name, 0, 64, &n)) return (int)n;
    if (!strncasecmp(name, "SIG", 3)) name += 3;
    for (size_t i = 0; i < CMD_COUNT(signals); i++)
        if (!strcasecmp(name, signals[i].name)) return signals[i].number;
    return -1;
}

const char *cmd_signal_name(int sig)
{
    for (size_t i = 0; i < CMD_COUNT(signals); i++)
        if (signals[i].number == sig) return signals[i].name;
    return NULL;
}

/* --- input ------------------------------------------------------------------------- */
bool cmd_getline(FILE *in, struct cbuf *line, bool *had_newline)
{
    int c;
    cbuf_reset(line);
    if (had_newline) *had_newline = false;
    while ((c = getc(in)) != EOF) {
        if (c == '\n') {
            if (had_newline) *had_newline = true;
            return true;
        }
        cbuf_putc(line, (char)c);
    }
    return line->n > 0;
}

FILE *cmd_open(const char *path)
{
    struct stat st;
    if (!strcmp(path, "-")) return stdin;
    FILE *f = fopen(path, "r");
    if (f && !fstat(fileno(f), &st) && S_ISDIR(st.st_mode)) {
        fclose(f);
        f = NULL;
        errno = EISDIR;
    }
    if (!f) cmd_err("%s", path);
    return f;
}

void cmd_close(FILE *f, const char *path)
{
    if (ferror(f)) {
        if (!errno) errno = EIO;
        cmd_err("%s", path);
    }
    if (f != stdin) fclose(f);
    else clearerr(f);
}
