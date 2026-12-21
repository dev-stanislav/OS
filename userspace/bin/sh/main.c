/* MiniOS shell: start-up, options, the command loop. */
#include "sh.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct shell sh;
struct arena *sh_arena;
static struct parser *current;          /* for line numbers in messages */

static const char help_text[] =
    "Usage: sh [-aCefilmnsuvx] [-o option] [file [argument...]]\n"
    "       sh [options] -c 'commands' [name [argument...]]\n"
    "The command interpreter.  Without a file it reads commands from standard\n"
    "input, interactively if that is a terminal.\n\n"
    "  -c  run the given text           -e  stop when a command fails\n"
    "  -i  interactive                  -u  unset variables are errors\n"
    "  -l  login shell, read profiles   -x  print commands before running them\n"
    "  -n  only check the syntax        -v  print input lines as they are read\n"
    "  -f  no file name patterns        -C  '>' does not replace files\n"
    "  -a  export all variables         -m  job control\n"
    "  -s  read standard input even if there are arguments\n"
    "  -o pipefail   a pipeline fails if any of its commands fails\n\n"
    "Inside the shell, 'help' lists all commands.\n";

static void message(const char *fmt, va_list ap)
{
    fflush(stdout);
    fprintf(stderr, "%s: ", sh.name ? cmd_basename(sh.name) : "sh");
    if (!sh.interactive && sh.line) fprintf(stderr, "line %d: ", sh.line);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
}

void sh_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    message(fmt, ap);
    va_end(ap);
}

void sh_fail(int status, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (sh.unwind != UW_ABORT && sh.unwind != UW_EXIT) message(fmt, ap);
    va_end(ap);
    sh.status = status;
    sh.unwind = sh.interactive ? UW_ABORT : UW_EXIT;
}

void set_args(char **args, int n)
{
    char **copy = cmd_alloc((n + 1) * sizeof(*copy));
    for (int i = 0; i < n; i++) copy[i] = cmd_strdup(args[i]);
    for (int i = 0; i < sh.nargs; i++) free(sh.args[i]);
    free(sh.args);
    sh.args = copy;
    sh.nargs = n;
}

void sh_exit(int status)
{
    sh.status = status;
    if (!sh.exiting) {
        sh.exiting = true;
        trap_exit();
        status = sh.status;
    }
    fflush(stdout);
    /* Not exit(): a forked child must not run handlers of the parent. */
    _exit(status & 255);
}

/* Executes everything the parser delivers. */
static void run_parser(struct parser *p, bool last_text)
{
    struct parser *outer = current;
    struct arena *outer_arena = sh_arena;
    current = p;
    while (!sh.unwind) {
        struct arena *arena;
        struct node *n = parse_command(p, &arena);
        if (p->error[0]) {
            sh.line = p->line;
            sh_fail(2, "%s", p->error);
        } else if (n && !sh.opt_n) {
            /* The very last command of "sh -c" may replace the process. */
            bool last = last_text && sh.subshell == 0 && !sh.interactive && p->pos >= p->len && !p->more;
            sh_arena = arena;
            exec_node(n, last && n->a && !n->a->next && n->a->type == N_CMD ? EX_EXIT : 0);
        }
        arena_unref(arena);
        if (p->eof || (n == NULL && p->error[0])) break;
    }
    current = outer;
    sh_arena = outer_arena;
}

int run_text(const char *text, size_t len)
{
    static int depth;
    struct parser p;
    if (depth >= 200) {
        sh_fail(2, "eval nested too deeply");
        return 2;
    }
    depth++;
    parser_init(&p, text, len);
    int line = sh.line;
    run_parser(&p, false);
    if (!sh.unwind) sh.line = line;
    parser_free(&p);
    depth--;
    return sh.status;
}

static char *read_file(const char *path, size_t *len)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct cbuf b = {0};
    char buf[4096];
    ssize_t n;
    if (fd < 0) return NULL;
    cbuf_reset(&b);
    while ((n = read(fd, buf, sizeof(buf))) != 0) {
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            int error = errno;
            close(fd);
            cbuf_free(&b);
            errno = error;
            return NULL;
        }
        cbuf_add(&b, buf, n);
    }
    close(fd);
    *len = b.n;
    return b.s;
}

int run_file(const char *path, bool required)
{
    size_t len;
    char *text = read_file(path, &len);
    if (!text) {
        if (!required) return 0;
        sh_error("%s: %s", path, strerror(errno));
        return errno == ENOENT ? 127 : 126;
    }
    if (memchr(text, 0, len < 256 ? len : 256)) {
        sh_error("%s: not a text file", path);
        free(text);
        return 126;
    }
    sh.status = 0;
    run_text(text, len);
    free(text);
    return sh.status;
}

/* --- options ------------------------------------------------------------------------ */
static const struct {
    char letter;
    const char *name;
    bool *flag;
} options[] = {
    {'a', "allexport", &sh.opt_a}, {'C', "noclobber", &sh.opt_C}, {'e', "errexit", &sh.opt_e},
    {'f', "noglob", &sh.opt_f}, {'m', "monitor", &sh.monitor}, {'n', "noexec", &sh.opt_n},
    {'u', "nounset", &sh.opt_u}, {'v', "verbose", &sh.opt_v}, {'x', "xtrace", &sh.opt_x},
    {0, "pipefail", &sh.pipefail},
};
static bool want_c, want_stdin, want_monitor, monitor_given;

static bool set_option(int i, bool on, bool startup)
{
    if (options[i].flag == &sh.monitor) {
        if (startup) want_monitor = on, monitor_given = true;
        else jobs_enable(on);
    } else {
        *options[i].flag = on;
    }
    return true;
}

void print_options(void)
{
    for (size_t i = 0; i < CMD_COUNT(options); i++)
        printf("%-12s%s\n", options[i].name, *options[i].flag ? "on" : "off");
}

/* Returns the index of the first operand or -1; *stop: "--" or "-" was seen. */
int parse_options(int argc, char **argv, bool *stop, bool startup)
{
    int i = 1;
    *stop = false;
    for (; i < argc && (argv[i][0] == '-' || argv[i][0] == '+'); i++) {
        bool on = argv[i][0] == '-';
        if (!argv[i][1]) {
            if (on) *stop = true, i++;
            break;
        }
        if (!strcmp(argv[i], "--")) {
            *stop = true;
            i++;
            break;
        }
        int used = 0;
        for (const char *p = argv[i] + 1; *p; p++) {
            if (*p == 'o') {
                if (i + used + 1 >= argc) {
                    if (startup) return sh_error("-o needs an option name"), -1;
                    print_options();
                    continue;
                }
                const char *name = argv[i + ++used];
                size_t k = 0;
                while (k < CMD_COUNT(options) && strcmp(options[k].name, name)) k++;
                if (k == CMD_COUNT(options)) return sh_error("unknown option: %s", name), -1;
                set_option((int)k, on, startup);
                continue;
            }
            if (startup && *p == 'c') want_c = true;
            else if (startup && *p == 'i') sh.interactive = on;
            else if (startup && *p == 'l') sh.login = on;
            else if (startup && *p == 's') want_stdin = true;
            else {
                size_t k = 0;
                while (k < CMD_COUNT(options) && options[k].letter != *p) k++;
                if (k == CMD_COUNT(options)) return sh_error("unknown option: %c%c", on ? '-' : '+', *p), -1;
                set_option((int)k, on, startup);
            }
        }
        i += used;
    }
    return i;
}

/* --- input --------------------------------------------------------------------------------- */
/* Byte by byte, so that commands of the script can read what follows. */
static bool more_plain(struct parser *p)
{
    char c;
    size_t before = p->buf.n;
    if (sh.interactive) {
        const char *ps = var_get(p->context ? "PS2" : "PS1");
        char *prompt = expand_prompt(ps ? ps : "");
        fflush(stdout);
        fputs(prompt, stderr);
        fflush(stderr);
        free(prompt);
        p->context = p;
    }
    for (;;) {
        ssize_t n = read(0, &c, 1);
        if (n < 0 && errno == EINTR) {
            if (!sh.interrupted) continue;
            fputc('\n', stderr);
            p->eof = true;
            return false;
        }
        if (n <= 0) break;
        if (c) cbuf_putc(&p->buf, c);
        if (c == '\n') break;
    }
    if (sh.opt_v) fwrite(p->buf.s + before, 1, p->buf.n - before, stderr);
    return p->buf.n > before;
}

static struct cbuf typed;               /* the command as entered, for the history */

static bool more_edited(struct parser *p)
{
    struct cbuf line = {0};
    const char *ps = var_get(p->context ? "PS2" : "PS1");
    char *prompt = expand_prompt(ps ? ps : p->context ? "> " : "\\$ ");
    fflush(stdout);
    p->context = p;                     /* the next line continues this one */
    bool ok = line_read(prompt, &line);
    free(prompt);
    if (ok) {
        cbuf_add(&p->buf, line.s ? line.s : "", line.n);
        cbuf_putc(&p->buf, '\n');
        cbuf_printf(&typed, "%s%s", typed.n ? "\n" : "", line.s ? line.s : "");
        if (sh.opt_v) fprintf(stderr, "%s\n", line.s);
    }
    cbuf_free(&line);
    return ok;
}

static void interactive_loop(void)
{
    struct parser p;
    const char *term = var_get("TERM");
    bool edit = isatty(0) && isatty(1) && term && *term && strcmp(term, "dumb");
    int warned = 0;
    parser_init(&p, NULL, 0);
    p.more = edit ? more_edited : more_plain;
    history_load();
    for (;;) {
        struct arena *arena;
        sh.unwind = UW_NONE;
        sh.interrupted = 0;
        sh.tested = sh.loops = 0;
        if (sh.pending) traps_run();
        jobs_notify();
        p.context = NULL;
        p.eof = false;
        parser_trim(&p);
        struct node *n = parse_command(&p, &arena);
        if (typed.n) history_add(typed.s, typed.n);
        cbuf_reset(&typed);
        if (sh.interrupted) {
            sh.status = 130;
        } else if (p.error[0]) {
            sh_error("%s", p.error);
            sh.status = 2;
        } else if (n) {
            sh_arena = arena;
            exec_node(n, 0);
            if (sh.unwind != UW_ABORT || !sh.interrupted) warned = warned ? warned - 1 : 0;
        }
        arena_unref(arena);
        bool leave = sh.unwind == UW_EXIT || (p.eof && !sh.interrupted);
        if (!leave) continue;
        if (p.eof) fputs("exit\n", stderr);
        if (!warned && jobs_stopped()) {
            fputs("There are stopped jobs.\n", stderr);
            warned = 2;
            continue;
        }
        break;
    }
    parser_free(&p);
}

static void find_self(const char *argv0)
{
    char *path = strchr(argv0, '/') ? realpath(argv0, NULL) : NULL;
    if (!path) path = find_command("sh", var_get("PATH"));
    snprintf(sh.self, sizeof(sh.self), "%s", path ? path : "/System/Commands/sh");
    free(path);
}

static void default_variables(void)
{
    struct cmd_user u;
    char text[1200], cwd[1100];
    var_set("IFS", " \t\n", 0);
    var_set("OPTIND", "1", 0);
    if (!var_get("PATH")) var_set("PATH", "/System/Commands:/Library/Commands", V_EXPORT);
    if ((sh.interactive || sh.login) && !var_get("HOME") && cmd_user_by_id(getuid(), &u)) var_set("HOME", u.home, V_EXPORT);
    snprintf(text, sizeof(text), "%d", (int)getppid());
    var_set("PPID", text, 0);
    var_set("PS4", "+ ", 0);
    /* PWD from the environment is used only if it is true (it keeps links). */
    struct stat a, b;
    const char *pwd = var_get("PWD");
    if (!pwd || *pwd != '/' || stat(pwd, &a) || stat(".", &b) || a.st_ino != b.st_ino || a.st_dev != b.st_dev)
        var_set("PWD", getcwd(cwd, sizeof(cwd)) ? cwd : "/", V_EXPORT);
    if (sh.interactive) {
        if (!var_get("PS1"))
            var_set("PS1", geteuid() ? "\\[\\e[1;32m\\]\\u@\\h\\[\\e[0m\\]:\\[\\e[1;34m\\]\\w\\[\\e[0m\\]\\$ "
                                     : "\\[\\e[1;31m\\]\\u@\\h\\[\\e[0m\\]:\\[\\e[1;34m\\]\\w\\[\\e[0m\\]\\$ ", 0);
        const char *term = var_get("TERM");
        if (!term || !strcmp(term, "dumb")) var_set("PS1", "\\u@\\h:\\w\\$ ", 0);
        var_set("PS2", "> ", 0);
    }
}

int main(int argc, char **argv)
{
    extern char **environ;
    bool stop;
    cmd_init(argc, argv, help_text);
    sh.name = "sh";
    sh.login = argc > 0 && argv[0][0] == '-';
    int first = parse_options(argc, argv, &stop, true);
    if (first < 0) return 2;
    const char *text = NULL, *file = NULL;
    if (want_c) {
        if (first >= argc) return sh_error("-c needs an argument"), 2;
        text = argv[first++];
        if (first < argc) sh.name = argv[first++];
    } else if (first < argc && !want_stdin) {
        file = sh.name = argv[first++];
    } else {
        sh.name = argc > 0 ? argv[0] : "sh";
        if (isatty(0) && isatty(2)) sh.interactive = true;
    }
    jobs_init();
    var_import(environ);
    set_args(argv + first, argc > first ? argc - first : 0);
    find_self(argc > 0 ? argv[0] : "sh");
    default_variables();
    signals_init();
    if (monitor_given ? want_monitor : sh.interactive) jobs_enable(true);

    if (sh.login) {
        struct cbuf profile = {0};
        cbuf_printf(&profile, "%s/profile", cmd_config_dir);
        run_file(profile.s, false);
        cbuf_reset(&profile);
        if (!sh.unwind && var_get("HOME")) {
            cbuf_printf(&profile, "%s/.profile", var_get("HOME"));
            run_file(profile.s, false);
        }
        cbuf_free(&profile);
        if (sh.unwind == UW_ABORT) sh.unwind = UW_NONE;
    }
    if (sh.interactive && !sh.unwind && var_get("HOME")) {
        char *rc = cmd_join(var_get("HOME"), ".shrc");
        run_file(rc, false);
        free(rc);
        if (sh.unwind == UW_ABORT) sh.unwind = UW_NONE;
    }
    if (sh.unwind == UW_EXIT) sh_exit(sh.status);

    struct parser p;
    sh.status = 0;
    if (text) {
        parser_init(&p, text, strlen(text));
        run_parser(&p, true);
    } else if (file) {
        size_t len;
        char *script = read_file(file, &len);
        if (!script) {
            int error = errno;
            sh_error("%s: %s", file, strerror(error));
            return error == ENOENT ? 127 : 126;
        }
        if (memchr(script, 0, len < 256 ? len : 256)) return sh_error("%s: not a text file", file), 126;
        parser_init(&p, script, len);
        free(script);
        run_parser(&p, false);
    } else if (sh.interactive) {
        interactive_loop();
    } else {
        parser_init(&p, NULL, 0);
        p.more = more_plain;
        run_parser(&p, false);
    }
    sh_exit(sh.status);
}
