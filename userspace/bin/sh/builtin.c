/* Builtin commands (jobs and signals are in jobs.c, exec in exec.c). */
#include "sh.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static int builtin_true(int argc, char **argv) { return 0; }
static int builtin_false(int argc, char **argv) { return 1; }

/* --- directories ------------------------------------------------------------- */
/* Resolves "." and ".." by text, so that `cd ..` undoes `cd link`. */
static char *logical_path(const char *base, const char *dir)
{
    struct cbuf out = {0};
    char *full = *dir == '/' ? cmd_strdup(dir) : cmd_join(base, dir);
    cbuf_putc(&out, '/');
    for (char *p = full; *p;) {
        size_t n = strcspn(p, "/");
        if (n == 2 && p[0] == '.' && p[1] == '.') {
            while (out.n > 1 && out.s[out.n - 1] != '/') out.n--;
            if (out.n > 1) out.n--;
            out.s[out.n] = 0;
        } else if (n && !(n == 1 && *p == '.')) {
            if (out.n > 1) cbuf_putc(&out, '/');
            cbuf_add(&out, p, n);
        }
        p += n;
        while (*p == '/') p++;
    }
    free(full);
    return out.s;
}

static int builtin_cd(int argc, char **argv)
{
    bool physical = false, show = false;
    int i = 1;
    for (; i < argc && (!strcmp(argv[i], "-L") || !strcmp(argv[i], "-P") || !strcmp(argv[i], "--")); i++)
        physical = argv[i][1] == 'P';
    if (i + 1 < argc) return sh_error("cd: too many arguments"), 2;
    const char *dir = i < argc ? argv[i] : var_get("HOME");
    if (!dir) return sh_error("cd: HOME is not set"), 2;
    if (!*dir) return 0;
    if (!strcmp(dir, "-")) {
        dir = var_get("OLDPWD");
        if (!dir) return sh_error("cd: OLDPWD is not set"), 2;
        show = true;
    }
    char *old = cmd_strdup(var_get("PWD") ? var_get("PWD") : "/"), *path = NULL;
    const char *cdpath = var_get("CDPATH");
    if (cdpath && *dir != '/' && strncmp(dir, "./", 2) && strncmp(dir, "../", 3) &&
        strcmp(dir, ".") && strcmp(dir, "..")) {
        for (const char *p = cdpath; !path && *p;) {
            size_t n = strcspn(p, ":");
            char *base = cmd_strndup(p, n), *try = n ? cmd_join(base, dir) : cmd_strdup(dir);
            if (cmd_is_dir(try)) path = logical_path(old, try), show = n > 0;
            free(base);
            free(try);
            p += n + (p[n] == ':');
        }
    }
    if (!path) path = logical_path(old, dir);
    int status = 0;
    /* If the text says it does not exist, the kernel may know better. */
    if (chdir(path) && chdir(dir)) {
        sh_error("cd: %s: %s", dir, strerror(errno));
        status = 2;
    } else {
        char real[1100];
        struct stat a, b;
        if ((physical || stat(path, &a) || stat(".", &b) || a.st_ino != b.st_ino || a.st_dev != b.st_dev) &&
            getcwd(real, sizeof(real))) {
            free(path);
            path = cmd_strdup(real);
        }
        var_set("OLDPWD", old, V_EXPORT);
        var_set("PWD", path, V_EXPORT);
        if (show) puts(path);
    }
    free(old);
    free(path);
    return status;
}

static int builtin_pwd(int argc, char **argv)
{
    char real[1100];
    const char *pwd = var_get("PWD");
    if (argc > 1 && !strcmp(argv[1], "-P")) pwd = NULL;
    if (!pwd && !(pwd = getcwd(real, sizeof(real)))) return sh_error("pwd: %s", strerror(errno)), 1;
    puts(pwd);
    return 0;
}

/* --- variables --------------------------------------------------------------------- */
static bool valid_name(const char *command, const char *text)
{
    size_t n = name_length(text, text + strlen(text));
    if (n && (!text[n] || text[n] == '=')) return true;
    sh_error("%s: %s: bad variable name", command, text);
    return false;
}

static int declare(int argc, char **argv, unsigned flag)
{
    int status = 0, i = 1;
    if (i < argc && !strcmp(argv[i], "-p")) i++;
    if (i < argc && !strcmp(argv[i], "--")) i++;
    if (i >= argc) {
        var_print(flag, flag == V_EXPORT ? "export " : "readonly ");
        return 0;
    }
    for (; i < argc; i++) {
        if (!valid_name(argv[0], argv[i])) status = 2;
        else if (!var_assign(argv[i], flag)) {
            sh_fail(2, "%s: %.*s: is read-only", argv[0], (int)strcspn(argv[i], "="), argv[i]);
            return 2;
        }
    }
    return status;
}

static int builtin_export(int argc, char **argv) { return declare(argc, argv, V_EXPORT); }
static int builtin_readonly(int argc, char **argv) { return declare(argc, argv, V_READONLY); }

static int builtin_local(int argc, char **argv)
{
    if (!sh.functions) return sh_error("local: only inside a function"), 2;
    for (int i = 1; i < argc; i++) {
        if (!valid_name("local", argv[i])) return 2;
        char *name = cmd_strndup(argv[i], strcspn(argv[i], "="));
        var_save(name);
        bool ok = var_assign(argv[i], 0);
        free(name);
        if (!ok) {
            sh_fail(2, "local: %s: is read-only", argv[i]);
            return 2;
        }
    }
    return 0;
}

static int builtin_unset(int argc, char **argv)
{
    bool functions_only = false, variables_only = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "-f")) functions_only = true;
        else if (!strcmp(argv[i], "-v")) variables_only = true;
        else return sh_error("unset: %s: unknown option", argv[i]), 2;
    }
    for (; i < argc; i++) {
        if (functions_only) {
            function_unset(argv[i]);
        } else if (!variables_only && !var_get(argv[i]) && function_find(argv[i])) {
            function_unset(argv[i]);
        } else if (!valid_name("unset", argv[i])) {
            return 2;
        } else if (!var_unset(argv[i])) {
            sh_fail(2, "unset: %s: is read-only", argv[i]);
            return 2;
        }
    }
    return 0;
}

static int builtin_set(int argc, char **argv)
{
    bool stop;
    if (argc == 1) {
        var_print(0, "");
        return 0;
    }
    int first = parse_options(argc, argv, &stop, false);
    if (first < 0) return sh.unwind = sh.interactive ? UW_NONE : UW_EXIT, sh.status = 2;
    if (first < argc || stop) set_args(argv + first, argc - first);
    return 0;
}

static int builtin_shift(int argc, char **argv)
{
    long long n = 1;
    if (argc > 1 && !cmd_number(argv[1], 0, 1 << 30, &n)) return sh_error("shift: %s: bad number", argv[1]), 2;
    if (n > sh.nargs) {
        sh_fail(2, "shift: cannot shift that many");
        return 2;
    }
    for (int i = 0; i < n; i++) free(sh.args[i]);
    memmove(sh.args, sh.args + n, (sh.nargs - n + 1) * sizeof(*sh.args));
    sh.nargs -= (int)n;
    return 0;
}

/* --- control flow -------------------------------------------------------------------- */
static bool status_argument(int argc, char **argv, int *status)
{
    long long n;
    *status = sh.status;
    if (argc < 2) return true;
    if (!cmd_number(argv[1], -0x7fffffff, 0x7fffffff, &n)) {
        sh_error("%s: %s: bad number", argv[0], argv[1]);
        *status = 2;
    } else {
        *status = (int)(n & 255);
    }
    return true;
}

static int builtin_exit(int argc, char **argv)
{
    int status;
    status_argument(argc, argv, &status);
    sh.status = status;
    sh.unwind = UW_EXIT;
    return status;
}

static int builtin_return(int argc, char **argv)
{
    int status;
    status_argument(argc, argv, &status);
    sh.status = status;
    sh.unwind = UW_RETURN;
    return status;
}

static int leave_loop(int argc, char **argv, enum unwind how)
{
    long long n = 1;
    if (argc > 1 && !cmd_number(argv[1], 1, 1 << 30, &n)) {
        sh_fail(2, "%s: %s: bad number", argv[0], argv[1]);
        return 2;
    }
    if (!sh.loops) return 0;
    sh.unwind = how;
    sh.unwind_count = n > sh.loops ? sh.loops : (int)n;
    return 0;
}

static int builtin_break(int argc, char **argv) { return leave_loop(argc, argv, UW_BREAK); }
static int builtin_continue(int argc, char **argv) { return leave_loop(argc, argv, UW_CONTINUE); }

static int builtin_eval(int argc, char **argv)
{
    struct cbuf text = {0};
    cbuf_reset(&text);
    for (int i = 1; i < argc; i++) {
        if (i > 1) cbuf_putc(&text, ' ');
        cbuf_str(&text, argv[i]);
    }
    if (text.s[strspn(text.s, " \t\n")] == 0) sh.status = 0;
    else run_text(text.s, text.n);
    cbuf_free(&text);
    return sh.status;
}

static int builtin_source(int argc, char **argv)
{
    if (argc < 2) return sh_error("%s: file name expected", argv[0]), 2;
    char *path = NULL;
    if (!strchr(argv[1], '/')) {
        const char *p = var_get("PATH");
        for (; p && !path; p++) {               /* need not be executable */
            size_t n = strcspn(p, ":");
            char *dir = n ? cmd_strndup(p, n) : cmd_strdup("."), *full = cmd_join(dir, argv[1]);
            struct stat st;
            if (!stat(full, &st) && S_ISREG(st.st_mode)) path = full;
            else free(full);
            free(dir);
            p += n;
            if (!*p) break;
        }
    }
    char **args = sh.args;
    int nargs = sh.nargs;
    if (argc > 2) {
        sh.args = NULL;
        sh.nargs = 0;
        set_args(argv + 2, argc - 2);
    }
    int status = run_file(path ? path : argv[1], true);
    if (sh.unwind == UW_RETURN) sh.unwind = UW_NONE, status = sh.status;
    if (argc > 2) {
        set_args(NULL, 0);
        free(sh.args);
        sh.args = args;
        sh.nargs = nargs;
    }
    free(path);
    return status;
}

/* --- information ----------------------------------------------------------------------- */
static int builtin_type(int argc, char **argv)
{
    char **args = cmd_alloc((argc + 2) * sizeof(*args));
    args[0] = "command";
    args[1] = "-V";
    memcpy(args + 2, argv + 1, (argc - 1) * sizeof(*args));
    int status = argc > 1 ? builtin_command(argc + 1, args) : 0;
    free(args);
    return status;
}

static int builtin_alias(int argc, char **argv)
{
    int status = 0;
    if (argc == 1)
        for (struct alias *a = aliases; a; a = a->next) {
            printf("alias %s=", a->name);
            print_quoted(a->value);
            putchar('\n');
        }
    for (int i = 1; i < argc; i++) {
        size_t n = strcspn(argv[i], "=");
        if (argv[i][n] && n) {
            char *name = cmd_strndup(argv[i], n);
            if (name[strcspn(name, " \t\n\"'\\$`;&|<>()/")]) sh_error("alias: %s: bad name", name), status = 1;
            else alias_set(name, argv[i] + n + 1);
            free(name);
            continue;
        }
        struct alias *a = alias_find(argv[i], strlen(argv[i]));
        if (!a) {
            sh_error("alias: %s: not found", argv[i]);
            status = 1;
            continue;
        }
        printf("alias %s=", a->name);
        print_quoted(a->value);
        putchar('\n');
    }
    return status;
}

static int builtin_unalias(int argc, char **argv)
{
    int status = 0;
    if (argc > 1 && !strcmp(argv[1], "-a")) {
        while (aliases) alias_unset(aliases->name);
        return 0;
    }
    for (int i = 1; i < argc; i++)
        if (!alias_unset(argv[i])) sh_error("unalias: %s: not found", argv[i]), status = 1;
    return status;
}

static int builtin_umask(int argc, char **argv)
{
    mode_t mask = umask(0);
    umask(mask);
    bool symbolic = argc > 1 && !strcmp(argv[1], "-S");
    if (argc > 1 + symbolic) {
        const char *text = argv[1 + symbolic];
        mode_t allowed, value;
        if (*text >= '0' && *text <= '7') {
            if (!cmd_parse_mode(text, 0, false, 0, &value) || value > 0777) goto bad;
        } else {
            if (!cmd_parse_mode(text, ~mask & 0777, false, 0, &allowed)) goto bad;
            value = ~allowed & 0777;
        }
        umask(value);
        return 0;
    bad:
        sh_error("umask: %s: bad mask", text);
        return 2;
    }
    if (symbolic) {
        char text[11];
        cmd_mode_string(text, S_IFREG | (~mask & 0777));
        for (int i = 0; i < 3; i++) {
            printf("%s%c=", i ? "," : "", "ugo"[i]);
            for (int k = 1; k < 4; k++)
                if (text[i * 3 + k] != '-') putchar(text[i * 3 + k]);
        }
        putchar('\n');
    } else {
        printf("%04o\n", (unsigned)mask);
    }
    return 0;
}

static void print_time(struct timeval t, char end)
{
    long long ms = (long long)t.tv_sec * 1000 + t.tv_usec / 1000;
    printf("%lldm%lld.%03llds%c", ms / 60000, ms / 1000 % 60, ms % 1000, end);
}

static int builtin_times(int argc, char **argv)
{
    static const int who[] = {RUSAGE_SELF, RUSAGE_CHILDREN};
    for (int i = 0; i < 2; i++) {
        struct rusage r = {0};
        getrusage(who[i], &r);
        print_time(r.ru_utime, ' ');
        print_time(r.ru_stime, '\n');
    }
    return 0;
}

/* --- input ------------------------------------------------------------------------------------ */
static const char *separators(void)
{
    const char *v = var_get("IFS");
    return v ? v : " \t\n";
}

static bool is_blank_separator(const char *ifs, char c)
{
    return (c == ' ' || c == '\t' || c == '\n') && strchr(ifs, c);
}

static int builtin_read(int argc, char **argv)
{
    bool raw = false, silent = false, end = false, tty;
    const char *prompt = NULL;
    double timeout = -1;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (const char *p = argv[i] + 1; *p; p++) {
            if (*p == 'r') raw = true;
            else if (*p == 's') silent = true;
            else if (*p == 'p' || *p == 't') {
                const char *value = p[1] ? p + 1 : i + 1 < argc ? argv[++i] : NULL;
                if (!value || (*p == 't' && !cmd_duration(value, &timeout)))
                    return sh_error("read: -%c needs an argument", *p), 2;
                if (*p == 'p') prompt = value;
                break;
            } else return sh_error("read: unknown option -%c", *p), 2;
        }
    }
    for (int k = i; k < argc; k++)
        if (!valid_name("read", argv[k])) return 2;
    struct termios old, quiet;
    tty = isatty(0) && !tcgetattr(0, &old);
    if (prompt && tty) fputs(prompt, stderr), fflush(stderr);
    if (silent && tty) {
        quiet = old;
        quiet.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(0, TCSADRAIN, &quiet);
    }
    /* `keep` marks characters that were escaped: they never separate. */
    struct cbuf line = {0}, keep = {0};
    cbuf_reset(&line);
    cbuf_reset(&keep);
    bool escaped = false, interrupted = false;
    struct timespec now, limit;
    clock_gettime(CLOCK_MONOTONIC, &limit);
    long long deadline = (long long)limit.tv_sec * 1000 + limit.tv_nsec / 1000000 + (long long)(timeout * 1000);
    for (;;) {
        char c;
        if (timeout >= 0) {
            clock_gettime(CLOCK_MONOTONIC, &now);
            long long left = deadline - ((long long)now.tv_sec * 1000 + now.tv_nsec / 1000000);
            struct pollfd p = {.fd = 0, .events = POLLIN};
            if (poll(&p, 1, left > 0 ? (int)left : 0) <= 0) {
                end = true;
                break;
            }
        }
        ssize_t n = read(0, &c, 1);
        if (n < 0 && errno == EINTR) {
            if (sh.interrupted || sh.pending) {
                interrupted = true;
                break;
            }
            continue;
        }
        if (n <= 0) {
            end = true;
            break;
        }
        if (!c) continue;
        if (escaped) {
            escaped = false;
            if (c == '\n') continue;
            cbuf_putc(&line, c);
            cbuf_putc(&keep, 1);
        } else if (c == '\\' && !raw) {
            escaped = true;
        } else if (c == '\n') {
            break;
        } else {
            cbuf_putc(&line, c);
            cbuf_putc(&keep, 0);
        }
    }
    if (silent && tty) {
        tcsetattr(0, TCSADRAIN, &old);
        fputc('\n', stderr);
    }
    const char *ifs = separators();
    size_t pos = 0, len = line.n;
    static char *reply[] = {"REPLY", NULL};
    char **names = i < argc ? argv + i : reply;
    bool failed = false;
    while (pos < len && !keep.s[pos] && is_blank_separator(ifs, line.s[pos])) pos++;
    for (; *names; names++) {
        size_t start = pos, stop;
        if (names[1]) {
            while (pos < len && (keep.s[pos] || !strchr(ifs, line.s[pos]))) pos++;
            stop = pos;
            while (pos < len && !keep.s[pos] && is_blank_separator(ifs, line.s[pos])) pos++;
            if (pos < len && !keep.s[pos] && strchr(ifs, line.s[pos]) && !is_blank_separator(ifs, line.s[pos])) {
                pos++;
                while (pos < len && !keep.s[pos] && is_blank_separator(ifs, line.s[pos])) pos++;
            }
        } else {
            /* The last variable takes the rest, without trailing separators:
             * blanks, and one other separator if it ends the only field. */
            stop = len;
            while (stop > start && !keep.s[stop - 1] && is_blank_separator(ifs, line.s[stop - 1])) stop--;
            if (stop > start && !keep.s[stop - 1] && strchr(ifs, line.s[stop - 1])) {
                size_t k = start;
                while (k < stop - 1 && (keep.s[k] || !strchr(ifs, line.s[k]))) k++;
                if (k == stop - 1) stop--;
                while (stop > start && !keep.s[stop - 1] && is_blank_separator(ifs, line.s[stop - 1])) stop--;
            }
            pos = len;
        }
        char *value = cmd_strndup(line.s + start, stop - start);
        if (!var_set(*names, value, 0)) sh_error("read: %s: is read-only", *names), failed = true;
        free(value);
    }
    cbuf_free(&line);
    cbuf_free(&keep);
    if (interrupted) return 130;
    return failed ? 2 : end;
}

static int builtin_getopts(int argc, char **argv)
{
    static int inner;           /* position inside a cluster such as -abc */
    static int expected = 1;    /* the OPTIND we set: another one restarts */
    if (argc < 3) return sh_error("usage: getopts options name [argument...]"), 2;
    const char *spec = argv[1];
    char **args = argc > 3 ? argv + 3 : sh.args;
    int n = argc > 3 ? argc - 3 : sh.nargs;
    bool silent = *spec == ':';
    long long index;
    const char *text = var_get("OPTIND");
    char value[2] = {0}, number[24];
    int status = 0;
    if (!text || !cmd_number(text, 1, 1 << 30, &index)) index = 1;
    if (index != expected) inner = 0;
    var_unset("OPTARG");
    const char *arg = index <= n ? args[index - 1] : NULL;
    if (!inner) {
        if (arg && !strcmp(arg, "--")) index++, arg = NULL;
        if (!arg || arg[0] != '-' || !arg[1]) {
            value[0] = '?';
            status = 1;
            goto done;
        }
        inner = 1;
    }
    if (!arg || (size_t)inner >= strlen(arg)) {
        inner = 0;
        value[0] = '?';
        status = 1;
        goto done;
    }
    value[0] = arg[inner++];
    const char *hit = value[0] == ':' ? NULL : strchr(spec, value[0]);
    if (!hit) {
        if (silent) var_set("OPTARG", value, 0);
        else sh_error("illegal option -%s", value);
        value[0] = '?';
    } else if (hit[1] == ':') {
        if (arg[inner]) {
            var_set("OPTARG", arg + inner, 0);
        } else if (index + 1 <= n) {
            var_set("OPTARG", args[index], 0);
            index++;
        } else {
            if (silent) var_set("OPTARG", value, 0);
            else sh_error("option -%s needs an argument", value);
            value[0] = silent ? ':' : '?';
        }
        inner = 0;
        index++;
        goto done;
    }
    if (!arg[inner]) inner = 0, index++;
done:
    snprintf(number, sizeof(number), "%lld", index);
    expected = (int)index;
    var_set("OPTIND", number, 0);
    if (!var_set(argv[2], value, 0)) return sh_error("getopts: %s: is read-only", argv[2]), 2;
    return status;
}

/* --- table --------------------------------------------------------------------------------------- */
const struct builtin builtins[] = {
    {".", builtin_source, B_SPECIAL, "run commands from a file in this shell"},
    {":", builtin_true, B_SPECIAL, "do nothing"},
    {"[", cmd_test, 0, "like test, ends with ]"},
    {"alias", builtin_alias, 0, "define or show command abbreviations"},
    {"bg", builtin_bg, 0, "continue a stopped job in the background"},
    {"break", builtin_break, B_SPECIAL, "leave a loop"},
    {"cd", builtin_cd, 0, "change the directory (cd - goes back)"},
    {"command", builtin_command, 0, "run a command, ignoring functions; -v finds it"},
    {"continue", builtin_continue, B_SPECIAL, "start the next round of a loop"},
    {"echo", cmd_echo, 0, "print text"},
    {"eval", builtin_eval, B_SPECIAL, "run text as commands"},
    {"exec", builtin_exec, B_SPECIAL, "replace the shell by a program"},
    {"exit", builtin_exit, B_SPECIAL, "leave the shell"},
    {"export", builtin_export, B_SPECIAL | B_DECLARE, "pass variables to programs"},
    {"false", builtin_false, 0, "fail"},
    {"fg", builtin_fg, 0, "continue a job in the foreground"},
    {"getopts", builtin_getopts, 0, "parse options in scripts"},
    {"help", builtin_help, 0, "this list; help NAME explains one command"},
    {"history", builtin_history, 0, "show or clear (-c) earlier commands"},
    {"jobs", builtin_jobs, 0, "list background and stopped jobs"},
    {"kill", builtin_kill, 0, "send a signal to processes or jobs (%1)"},
    {"local", builtin_local, B_DECLARE, "variables of a function"},
    {"printf", cmd_printf, 0, "print formatted text"},
    {"pwd", builtin_pwd, 0, "print the current directory"},
    {"read", builtin_read, 0, "read a line into variables"},
    {"readonly", builtin_readonly, B_SPECIAL | B_DECLARE, "protect variables from changes"},
    {"return", builtin_return, B_SPECIAL, "leave a function"},
    {"set", builtin_set, B_SPECIAL, "shell options, positional parameters"},
    {"shift", builtin_shift, B_SPECIAL, "drop the first parameters"},
    {"source", builtin_source, 0, "same as ."},
    {"test", cmd_test, 0, "check files, strings, numbers"},
    {"times", builtin_times, B_SPECIAL, "processor time used"},
    {"trap", builtin_trap, B_SPECIAL, "run commands on signals or at the end"},
    {"true", builtin_true, 0, "succeed"},
    {"type", builtin_type, 0, "tell what a command name means"},
    {"umask", builtin_umask, 0, "permissions withheld from new files"},
    {"unalias", builtin_unalias, 0, "remove abbreviations"},
    {"unset", builtin_unset, B_SPECIAL, "remove variables or functions"},
    {"wait", builtin_wait, 0, "wait for background jobs"},
    {NULL, NULL, 0, NULL},
};

const struct builtin *builtin_find(const char *name)
{
    for (const struct builtin *b = builtins; b->name; b++)
        if (!strcmp(b->name, name)) return b;
    return NULL;
}
