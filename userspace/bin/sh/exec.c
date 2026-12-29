/* Executes syntax trees: redirections, commands, pipelines, control flow. */
#include "sh.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* --- redirections ------------------------------------------------------------- */
struct saved_fd {
    int fd, copy;               /* copy: -1 = was closed */
};
struct saved_fds {
    struct saved_fd v[16];
    int n;
};
static struct saved_fds *active;        /* innermost set, for subshells */

static bool save_fd(struct saved_fds *s, int fd)
{
    if (!s) return true;
    for (int i = 0; i < s->n; i++)
        if (s->v[i].fd == fd) return true;
    if (s->n == (int)CMD_COUNT(s->v)) return errno = EMFILE, false;
    int copy = fcntl(fd, F_DUPFD_CLOEXEC, 10);
    if (copy < 0 && errno != EBADF) return false;
    s->v[s->n++] = (struct saved_fd){fd, copy};
    return true;
}

static void restore_fds(struct saved_fds *s)
{
    fflush(stdout);
    while (s->n) {
        struct saved_fd *f = &s->v[--s->n];
        if (f->copy < 0) close(f->fd);
        else {
            dup2(f->copy, f->fd);
            close(f->copy);
        }
    }
}

/* A here-document becomes a pipe if it surely fits, else an unlinked file. */
static int here_fd(const char *text)
{
    size_t n = strlen(text);
    int fds[2];
    if (n <= 4096) {
        if (pipe(fds)) return -1;
        cmd_write_all(fds[1], text, n);
        close(fds[1]);
        return fds[0];
    }
    char path[] = "/tmp/sh-here-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) return -1;
    int in = open(path, O_RDONLY | O_CLOEXEC);
    unlink(path);
    if (!cmd_write_all(fd, text, n) && in >= 0) close(in), in = -1;
    close(fd);
    return in;
}

/* `saves` NULL: the redirections stay (exec, or a child process). */
static bool redirect(struct redir *list, struct saved_fds *saves)
{
    for (struct redir *r = list; r; r = r->next) {
        int fd = -1;
        char *word = r->type == R_HERE ? (r->literal ? cmd_strdup(r->word) : expand_here(r->word))
                                       : expand_single(r->word, false);
        if (!word) return false;
        fflush(stdout);
        if (r->type == R_DUPIN || r->type == R_DUPOUT) {
            if (!strcmp(word, "-")) {
                bool ok = save_fd(saves, r->fd);
                close(r->fd);
                free(word);
                if (!ok) return false;
                continue;
            }
            long long n;
            if (!cmd_number(word, 0, 1000, &n)) {
                sh_error("%s: bad file descriptor", word);
                free(word);
                return false;
            }
            /* Descriptors saved by the shell itself are out of reach. */
            fd = fcntl((int)n, F_GETFD) < 0 || (n >= 10 && (fcntl((int)n, F_GETFD) & FD_CLOEXEC)) ? -1 : (int)n;
            if (fd < 0) {
                sh_error("%s: %s", word, strerror(EBADF));
                free(word);
                return false;
            }
            bool ok = save_fd(saves, r->fd);
            if (ok && fd != r->fd) ok = dup2(fd, r->fd) >= 0;
            if (!ok) sh_error("%s: %s", word, strerror(errno));
            free(word);
            if (!ok) return false;
            continue;
        }
        static const int modes[] = {
            [R_IN] = O_RDONLY, [R_OUT] = O_WRONLY | O_CREAT | O_TRUNC, [R_CLOBBER] = O_WRONLY | O_CREAT | O_TRUNC,
            [R_APPEND] = O_WRONLY | O_CREAT | O_APPEND, [R_RDWR] = O_RDWR | O_CREAT,
        };
        struct stat st;
        if (r->type == R_HERE) fd = here_fd(word);
        else if (r->type == R_OUT && sh.opt_C && !stat(word, &st) && S_ISREG(st.st_mode)) errno = EEXIST;
        else do fd = open(word, modes[r->type] | O_CLOEXEC, 0666);
        while (fd < 0 && errno == EINTR && !sh.interrupted);
        bool ok = fd >= 0;
        if (!ok) sh_error("cannot open %s: %s", r->type == R_HERE ? "here-document" : word, strerror(errno));
        /* The new descriptor may have got the number itself if that was closed. */
        if (ok && fd == r->fd) {
            fcntl(fd, F_SETFD, 0);
            if (saves && saves->n < (int)CMD_COUNT(saves->v)) saves->v[saves->n++] = (struct saved_fd){fd, -1};
        } else if (ok) {
            ok = save_fd(saves, r->fd) && dup2(fd, r->fd) >= 0;
            if (!ok) sh_error("%s", strerror(errno));
            close(fd);
        }
        free(word);
        if (!ok) return false;
    }
    return true;
}

/* --- finding and starting programs ------------------------------------------------- */
char *find_command(const char *name, const char *path)
{
    struct stat st;
    if (strchr(name, '/')) return cmd_strdup(name);
    if (!path) path = "/System/Commands";
    char *denied = NULL;
    for (const char *p = path;; p++) {
        size_t n = strcspn(p, ":");
        char *dir = n ? cmd_strndup(p, n) : cmd_strdup(".");
        char *full = cmd_join(dir, name);
        free(dir);
        if (!stat(full, &st) && S_ISREG(st.st_mode)) {
            if (!access(full, X_OK)) {
                free(denied);
                return full;
            }
            if (!denied) denied = full, full = NULL;
        }
        free(full);
        p += n;
        if (!*p) break;
    }
    return denied;
}

static bool windows_program(const char *name, const char *path)
{
    size_t n = strlen(name);
    if (n <= 4 || strcasecmp(name + n - 4, ".exe")) return false;
    /* A bare Windows name can also refer to the user's imported programs.
     * Keep regular ELF executables and scripts with a .exe suffix working. */
    if (!path) return true;
    struct stat st;
    if (stat(path, &st) || !S_ISREG(st.st_mode)) return false;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    char magic[2];
    bool pe = read(fd, magic, sizeof magic) == 2 && magic[0] == 'M' && magic[1] == 'Z';
    close(fd);
    return pe;
}

static _Noreturn void run_program(char **argv, const char *path_list)
{
    char *path = find_command(argv[0], path_list);
    if (windows_program(argv[0], path)) {
        /* This is a data file for the userspace interpreter. Preserve argv
         * exactly, including spaces, and never pass the file to the shell. */
        int count = 0;
        while (argv[count]) count++;
        char **args = cmd_alloc((count + 2) * sizeof(*args));
        args[0] = "winrun";
        args[1] = path ? path : argv[0];
        memcpy(args + 2, argv + 1, count * sizeof(*args));
        fflush(NULL);
        char **env = var_environment();
        signals_for_child();
        execve("/System/Commands/winrun", args, env);
        sh_error("winrun: %s", strerror(errno));
        _exit(126);
    }
    if (!path) {
        sh_error("%s: not found", argv[0]);
        _exit(127);
    }
    fflush(NULL);
    char **env = var_environment();
    signals_for_child();
    execve(path, argv, env);
    int error = errno;
    struct stat st;
    if (error == ENOEXEC && !stat(path, &st) && S_ISREG(st.st_mode)) {
        /* A script without "#!" (or something that is no program at all). */
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        char head[128];
        ssize_t n = fd >= 0 ? read(fd, head, sizeof(head)) : -1;
        if (n == 0) _exit(0);
        if (n > 0 && !memchr(head, 0, n)) {
            int count = 0;
            while (argv[count]) count++;
            char **args = cmd_alloc((count + 2) * sizeof(*args));
            args[0] = "sh";
            args[1] = path;
            memcpy(args + 2, argv + 1, count * sizeof(*args));
            execve(sh.self, args, env);
        }
    }
    if (!stat(path, &st) && S_ISDIR(st.st_mode)) error = EISDIR;
    sh_error("%s: %s", argv[0], error == ENOENT ? "not found" : strerror(error));
    _exit(error == ENOENT || error == ENOTDIR ? 127 : 126);
}

int builtin_exec(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--")) argc--, argv++;
    if (argc < 2) return 0;             /* only redirections */
    if (sh.interactive) {               /* a typing mistake must not end the session */
        char *path = find_command(argv[1], var_get("PATH"));
        bool found = path && ((!access(path, X_OK) && !cmd_is_dir(path)) || windows_program(argv[1], path));
        if (!found) sh_error("exec: %s: %s", argv[1], path ? strerror(EACCES) : "not found");
        free(path);
        if (!found) return 126;
    }
    run_program(argv + 1, var_get("PATH"));
}

/* --- simple commands -------------------------------------------------------------------- */
static void trace(struct word *assigns, char **values, char **argv)
{
    const char *ps4 = var_get("PS4");
    char *prefix = expand_prompt(ps4 ? ps4 : "+ ");
    fflush(stdout);
    fputs(prefix, stderr);
    free(prefix);
    bool first = true;
    for (int i = 0; assigns; assigns = assigns->next, i++, first = false)
        fprintf(stderr, "%s%s", first ? "" : " ", values[i]);
    for (; argv && *argv; argv++, first = false) {
        const char *s = *argv;
        bool plain = *s && s[strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
                                    "_-./:=,+%@^")] == 0;
        if (!first) fputc(' ', stderr);
        if (plain) fputs(s, stderr);
        else {
            fputc('\'', stderr);
            for (; *s; s++) {
                if (*s == '\'') fputs("'\\''", stderr);
                else fputc(*s, stderr);
            }
            fputc('\'', stderr);
        }
    }
    fputc('\n', stderr);
}

static int run_builtin(const struct builtin *b, int argc, char **argv)
{
    int status = b->run(argc, argv);
    if (fflush(stdout) || ferror(stdout)) {
        if (errno != EPIPE) sh_error("%s: write error: %s", argv[0], strerror(errno));
        clearerr(stdout);
        if (!status) status = 1;
    }
    return status;
}

static int call_function(struct function *f, int argc, char **argv)
{
    if (sh.functions >= 500) {
        sh_fail(2, "%s: functions nested too deeply", f->name);
        return 2;
    }
    struct arena *arena = f->arena, *outer_arena = sh_arena;
    struct node *body = f->body;
    char **args = sh.args;
    int nargs = sh.nargs, loops = sh.loops;
    size_t mark = var_mark();
    arena->refs++;                      /* it may redefine itself */
    sh.args = NULL;
    sh.nargs = 0;
    set_args(argv + 1, argc - 1);
    sh.functions++;
    sh.loops = 0;
    sh_arena = arena;                   /* functions defined inside live there */
    int status = exec_node(body, 0);
    sh_arena = outer_arena;
    sh.loops = loops;
    sh.functions--;
    if (sh.unwind == UW_RETURN) sh.unwind = UW_NONE, status = sh.status;
    set_args(NULL, 0);
    free(sh.args);
    sh.args = args;
    sh.nargs = nargs;
    var_restore(mark);
    arena_unref(arena);
    return status;
}

/* Runs an expanded command.  `name_only`: skip functions (`command`). */
static int run_command(struct node *n, int argc, char **argv, int flags, bool skip_functions, const char *path_list)
{
    const struct builtin *b = strchr(argv[0], '/') ? NULL : builtin_find(argv[0]);
    struct function *f = skip_functions || (b && (b->flags & B_SPECIAL)) || strchr(argv[0], '/')
                             ? NULL : function_find(argv[0]);
    if (b || f) {
        struct saved_fds saves = {.n = 0}, *outer = active;
        bool special = b && !f && (b->flags & B_SPECIAL) && !skip_functions;
        bool keep = !f && b->run == builtin_exec && argc == 1;
        int status = 0;
        active = &saves;
        if (!redirect(n ? n->redirs : NULL, keep ? NULL : &saves)) {
            status = 2;
            if (special && !sh.interactive && !sh.unwind) sh.unwind = UW_EXIT, sh.status = 2;
        } else if (f) {
            status = call_function(f, argc, argv);
        } else {
            status = run_builtin(b, argc, argv);
        }
        restore_fds(&saves);
        active = outer;
        return status;
    }

    struct job *j = NULL;
    if (!(flags & EX_EXIT) || traps_active()) {     /* a trap needs this process */
        j = job_new(n ? n->text : argv[0]);
        pid_t pid = job_fork(j, true);
        if (pid < 0) {
            sh_error("cannot fork: %s", strerror(errno));
            job_wait(j);
            return 126;
        }
        if (pid > 0) return job_wait(j);
        jobs_forget();
    }
    if (!redirect(n ? n->redirs : NULL, NULL)) _exit(2);
    run_program(argv, path_list);
}

int builtin_command(int argc, char **argv)
{
    int i = 1;
    char mode = 0;
    const char *path = var_get("PATH");
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (const char *p = argv[i] + 1; *p; p++) {
            if (*p == 'v' || *p == 'V') mode = *p;
            else if (*p == 'p') path = "/System/Commands";
            else return sh_error("command: unknown option -%c", *p), 2;
        }
    }
    if (i >= argc) return 0;
    if (!mode) return run_command(NULL, argc - i, argv + i, 0, true, path);
    int status = 0;
    for (; i < argc; i++) {
        const char *name = argv[i];
        struct alias *a = alias_find(name, strlen(name));
        char *file = NULL;
        bool long_form = mode == 'V';
        if (a) {
            if (long_form) printf("%s is an alias for %s\n", name, a->value);
            else {
                printf("alias %s=", name);
                print_quoted(a->value);
                putchar('\n');
            }
        } else if (function_find(name)) printf("%s%s\n", name, long_form ? " is a shell function" : "");
        else if (builtin_find(name)) printf("%s%s\n", name, long_form ? " is a shell builtin" : "");
        else if ((file = find_command(name, path)) && !access(file, X_OK) && !cmd_is_dir(file)) {
            if (long_form) printf("%s is %s\n", name, file);
            else puts(file);
        } else {
            if (long_form) printf("%s: not found\n", name);
            status = long_form ? 1 : 127;
        }
        free(file);
    }
    return status;
}

static int exec_simple(struct node *n, int flags)
{
    struct fields args = {0}, values = {0};
    int status = 0;
    sh.line = n->line;
    sh.subst_status = -1;
    bool ok = true, declare = false;
    for (struct word *w = n->words; ok && w; w = w->next) {
        if (declare && word_is_assignment(w->text)) {
            char *text = expand_single(w->text, true);
            if (text) fields_add(&args, text);
            else ok = false;
        } else {
            ok = expand_word(w->text, &args);
        }
        if (w == n->words && args.n) {
            const struct builtin *b = builtin_find(args.v[0]);
            declare = b && (b->flags & B_DECLARE);
        }
    }
    /* "x=1 command": only for the command, unless it is a special builtin.
     * Each assignment is made before the next one is expanded. */
    const struct builtin *b = args.n ? builtin_find(args.v[0]) : NULL;
    bool temporary = args.n && !(b && ((b->flags & B_SPECIAL) || b->run == builtin_find("local")->run));
    size_t mark = var_mark();
    for (struct word *w = n->assigns; ok && w; w = w->next) {
        char *text = expand_single(w->text, true);
        if (!text) {
            ok = false;
            break;
        }
        fields_add(&values, text);
        if (temporary) {
            char *name = cmd_strndup(text, strcspn(text, "="));
            var_save(name);
            free(name);
        }
        if (!var_assign(text, temporary ? V_EXPORT : 0)) {
            sh_fail(2, "%.*s: is read-only", (int)strcspn(text, "="), text);
            ok = false;
        }
    }
    if (ok && sh.opt_x && (args.n || values.n)) trace(n->assigns, values.v, args.v);
    if (!ok) {
        status = sh.unwind == UW_NONE ? 1 : sh.status;
    } else if (!args.n) {
        struct saved_fds saves = {.n = 0};
        status = sh.subst_status > 0 ? sh.subst_status : 0;
        if (n->redirs && !redirect(n->redirs, &saves)) status = 2;
        restore_fds(&saves);
    } else {
        status = run_command(n, args.n, args.v, flags, false, var_get("PATH"));
    }
    if (temporary && n->assigns) var_restore(mark);
    fields_free(&args);
    fields_free(&values);
    return status;
}

/* --- compound commands ------------------------------------------------------------------------ */
void enter_subshell(void)
{
    sh.subshell++;
    signals_subshell();
    jobs_forget();
    sh.interactive = false;
    sh.interrupted = 0;
    sh.loops = 0;
}

static int exec_pipe(struct node *n)
{
    struct job *j = job_new(n->text);
    int input = -1;
    for (struct node *c = n->a; c; c = c->next) {
        int fds[2] = {-1, -1};
        if (c->next && pipe(fds)) {
            sh_error("cannot create a pipe: %s", strerror(errno));
            if (input >= 0) close(input);
            job_wait(j);
            return 2;
        }
        pid_t pid = job_fork(j, true);
        if (pid == 0) {
            if (input >= 0) dup2(input, 0), close(input);
            if (fds[1] >= 0) {
                close(fds[0]);
                if (fds[1] != 1) dup2(fds[1], 1), close(fds[1]);
            }
            enter_subshell();
            sh.status = exec_node(c, EX_EXIT);
            sh_exit(sh.status);
        }
        if (input >= 0) close(input);
        if (fds[1] >= 0) close(fds[1]);
        input = fds[0];
        if (pid < 0) {
            sh_error("cannot fork: %s", strerror(errno));
            if (input >= 0) close(input);
            job_wait(j);
            return 2;
        }
    }
    return job_wait(j);
}

static int exec_background(struct node *n)
{
    struct job *j = job_new(n->text);
    bool monitor = sh.monitor;
    pid_t pid = job_fork(j, false);
    if (pid < 0) {
        sh_error("cannot fork: %s", strerror(errno));
        job_wait(j);
        return 2;
    }
    if (pid == 0) {
        enter_subshell();
        if (!monitor) {
            /* Without job control the terminal's keys must not reach it. */
            signal(SIGINT, SIG_IGN);
            signal(SIGQUIT, SIG_IGN);
            int fd = open("/dev/null", O_RDONLY);
            if (fd > 0) dup2(fd, 0), close(fd);
        }
        sh.status = exec_node(n->a, EX_EXIT);
        sh_exit(sh.status);
    }
    job_background(j);
    return 0;
}

/* After each iteration: true to leave the loop. */
static bool loop_done(void)
{
    if (sh.interactive && sh.interrupted) sh.unwind = UW_ABORT;
    if (sh.unwind == UW_NONE) return false;
    if (sh.unwind == UW_BREAK || sh.unwind == UW_CONTINUE) {
        if (--sh.unwind_count > 0) return true;         /* an outer loop's turn */
        bool leave = sh.unwind == UW_BREAK;
        sh.unwind = UW_NONE;
        return leave;
    }
    return true;
}

static int exec_loop(struct node *n)
{
    int status = 0;
    sh.loops++;
    for (;;) {
        sh.tested++;
        int test = exec_node(n->a, 0);
        sh.tested--;
        if (sh.unwind) {
            if (loop_done()) break;
            continue;
        }
        if ((test == 0) != (n->type == N_WHILE)) break;
        status = exec_node(n->b, 0);
        if (loop_done()) break;
    }
    sh.loops--;
    return sh.unwind == UW_NONE ? status : sh.status;
}

static int exec_for(struct node *n)
{
    struct fields items = {0};
    int status = 0;
    sh.line = n->line;
    for (struct word *w = n->words; w; w = w->next)
        if (!expand_word(w->text, &items)) {
            fields_free(&items);
            return sh.status;
        }
    sh.loops++;
    for (int i = 0; i < items.n; i++) {
        if (!var_set(n->name, items.v[i], 0)) {
            sh_fail(2, "%s: is read-only", n->name);
            break;
        }
        status = exec_node(n->a, 0);
        if (loop_done()) break;
    }
    sh.loops--;
    fields_free(&items);
    return sh.unwind == UW_NONE ? status : sh.status;
}

static int exec_case(struct node *n, int flags)
{
    sh.line = n->line;
    char *value = expand_single(n->name, false);
    if (!value) return sh.status;
    struct case_item *hit = NULL;
    for (struct case_item *i = n->items; i && !hit; i = i->next)
        for (struct word *w = i->patterns; w && !hit; w = w->next) {
            char *pattern = expand_pattern(w->text);
            if (!pattern) {
                free(value);
                return sh.status;
            }
            if (cmd_match(pattern, value, 0)) hit = i;
            free(pattern);
        }
    free(value);
    if (hit && hit->body) return exec_node(hit->body, flags);
    return 0;
}

static int exec_body(struct node *n, int flags)
{
    switch (n->type) {
    case N_CMD: return exec_simple(n, flags);
    case N_PIPE: return exec_pipe(n);
    case N_NOT: {
        sh.tested++;
        int status = exec_node(n->a, 0);
        sh.tested--;
        return sh.unwind ? status : !status;
    }
    case N_AND: case N_OR: {
        sh.tested++;
        int status = exec_node(n->a, 0);
        sh.tested--;
        if (sh.unwind || (status == 0) != (n->type == N_AND)) return status;
        return exec_node(n->b, flags);
    }
    case N_LIST: {
        int status = 0;
        if (n->background) return exec_background(n);
        for (struct node *c = n->a; c; c = c->next) {
            status = exec_node(c, c->next ? 0 : flags);
            if (sh.unwind) break;
        }
        return status;
    }
    case N_SUBSHELL: {
        if (flags & EX_EXIT) {
            enter_subshell();
            return exec_node(n->a, flags);
        }
        struct job *j = job_new(n->text);
        pid_t pid = job_fork(j, true);
        if (pid < 0) {
            sh_error("cannot fork: %s", strerror(errno));
            job_wait(j);
            return 2;
        }
        if (pid == 0) {
            enter_subshell();
            sh.status = exec_node(n->a, EX_EXIT);
            sh_exit(sh.status);
        }
        return job_wait(j);
    }
    case N_GROUP: return exec_node(n->a, flags);
    case N_IF: {
        sh.tested++;
        int status = exec_node(n->a, 0);
        sh.tested--;
        if (sh.unwind) return status;
        if (status == 0) return exec_node(n->b, flags);
        return n->c ? exec_node(n->c, flags) : 0;
    }
    case N_WHILE: case N_UNTIL: return exec_loop(n);
    case N_FOR: return exec_for(n);
    case N_CASE: return exec_case(n, flags);
    case N_FUNC: return 0;              /* see exec_node */
    }
    return 0;
}

int exec_node(struct node *n, int flags)
{
    if (!n || sh.unwind) return sh.status;
    int status;
    if (n->type == N_FUNC) {
        function_define(n->name, n->a, sh_arena);
        status = 0;
    } else if (n->redirs && n->type != N_CMD) {
        struct saved_fds saves = {.n = 0}, *outer = active;
        active = &saves;
        if (redirect(n->redirs, &saves)) status = exec_body(n, 0);
        else {
            status = 2;
            if (sh.opt_e && !sh.tested && !sh.unwind) sh.unwind = UW_EXIT, sh.status = 2;
        }
        restore_fds(&saves);
        active = outer;
    } else {
        status = exec_body(n, flags);
    }
    if (sh.unwind == UW_NONE || sh.unwind == UW_BREAK || sh.unwind == UW_CONTINUE) sh.status = status;
    else status = sh.status;
    if (sh.pending) {
        traps_run();
        status = sh.status;
    }
    if (sh.interactive && sh.interrupted && !sh.unwind) {
        sh.unwind = UW_ABORT;
        sh.status = status = 130;
    }
    /* set -e looks at commands, not at the constructs around them: those
     * have already decided for their last command. */
    if (status && sh.opt_e && !sh.tested && !sh.unwind &&
        (n->type == N_CMD || n->type == N_PIPE || n->type == N_SUBSHELL)) sh.unwind = UW_EXIT;
    return status;
}
