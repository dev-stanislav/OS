/* find - search for files. */
#include <cmd.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: find [path...] [expression]\n"
    "Search directories (by default the current one) for files.\n\n"
    "Tests, N may be +N (more) or -N (less):\n"
    "  -name PATTERN   file name matches (-iname: ignore case)\n"
    "  -path PATTERN   whole path matches (-ipath)\n"
    "  -type fdlcbps   file, directory, link, devices, pipe, socket\n"
    "  -size N[ckMG]   size in blocks of 512, bytes, KiB, MiB, GiB\n"
    "  -mtime N        changed N days ago (-mmin: minutes; -atime, -ctime)\n"
    "  -newer FILE     changed after FILE\n"
    "  -user NAME  -group NAME  -perm MODE  -links N  -inum N  -empty\n"
    "Actions:\n"
    "  -print  -print0  -delete  -prune  -quit\n"
    "  -exec COMMAND {} ;     run for each file\n"
    "  -exec COMMAND {} +     run with many files at once\n"
    "  -ok COMMAND {} ;       like -exec, but ask first\n"
    "Combination: ! EXPR, EXPR -a EXPR (or side by side), EXPR -o EXPR, ( EXPR )\n"
    "Limits: -maxdepth N, -mindepth N, -xdev, -depth\n";

enum kind {
    NOT, AND, OR, YES, NO, NAME, INAME, PATH, IPATH, TYPE, SIZE, MTIME, MMIN, ATIME, CTIME, NEWER, USER,
    GROUP, PERM, LINKS, INUM, EMPTY, PRINT, PRINT0, DELETE, PRUNE, QUIT, EXEC, EXEC_MANY, OK,
};
struct expr {
    enum kind kind;
    struct expr *a, *b;
    const char *text;
    int sign;                   /* -1 less, 0 equal, 1 more */
    long long n, unit;
    struct timespec time;
    char **command;             /* EXEC */
    int argc;
    char **files;               /* EXEC_MANY: collected */
    size_t count, bytes;
};

static char **args;             /* remaining words */
static bool acts, depth_first, one_device, pruned, quit;
static int max_depth = INT_MAX, min_depth;
static time_t now;

static struct expr *parse_or(void);

static struct expr *make(enum kind kind)
{
    struct expr *e = cmd_alloc(sizeof(*e));
    e->kind = kind;
    return e;
}

static const char *argument(const char *option)
{
    if (!*args) cmd_usage("%s needs an argument", option);
    return *args++;
}

static void parse_count(struct expr *e, const char *option, bool size)
{
    const char *s = argument(option), *whole = s;
    char digits[24];
    if (*s == '+') e->sign = 1, s++;
    else if (*s == '-') e->sign = -1, s++;
    size_t n = strspn(s, "0123456789");
    e->unit = 512;
    if (!n || n >= sizeof(digits)) cmd_usage("%s: '%s' is not a number", option, whole);
    memcpy(digits, s, n);
    digits[n] = 0;
    s += n;
    if (size && *s) {
        const char *hit = strchr("cbkMG", *s);
        static const long long units[] = {1, 512, 1024, 1 << 20, 1 << 30};
        if (!hit || s[1]) cmd_usage("%s: '%s' has an unknown unit", option, whole);
        e->unit = units[hit - "cbkMG"];
        s++;
    }
    if (*s || !cmd_number(digits, 0, LLONG_MAX, &e->n)) cmd_usage("%s: '%s' is not a number", option, whole);
}

static struct expr *parse_primary(void)
{
    static const struct { const char *name; enum kind kind; } table[] = {
        {"-true", YES}, {"-false", NO}, {"-name", NAME}, {"-iname", INAME}, {"-path", PATH}, {"-ipath", IPATH},
        {"-type", TYPE}, {"-size", SIZE}, {"-mtime", MTIME}, {"-mmin", MMIN}, {"-atime", ATIME}, {"-ctime", CTIME},
        {"-newer", NEWER}, {"-user", USER}, {"-group", GROUP}, {"-perm", PERM}, {"-links", LINKS}, {"-inum", INUM},
        {"-empty", EMPTY}, {"-print", PRINT}, {"-print0", PRINT0}, {"-delete", DELETE}, {"-prune", PRUNE},
        {"-quit", QUIT}, {"-exec", EXEC}, {"-ok", OK},
    };
    if (!*args) cmd_usage("expression expected");
    const char *word = *args++;
    if (!strcmp(word, "!") || !strcmp(word, "-not")) {
        struct expr *e = make(NOT);
        e->a = parse_primary();
        return e;
    }
    if (!strcmp(word, "(")) {
        struct expr *e = parse_or();
        if (!*args || strcmp(*args++, ")")) cmd_usage("missing ')'");
        return e;
    }
    if (!strcmp(word, "-maxdepth") || !strcmp(word, "-mindepth")) {
        long long n;
        if (!cmd_number(argument(word), 0, INT_MAX, &n)) cmd_usage("%s needs a number", word);
        if (word[2] == 'a') max_depth = (int)n;
        else min_depth = (int)n;
        return make(YES);
    }
    if (!strcmp(word, "-xdev") || !strcmp(word, "-mount")) return one_device = true, make(YES);
    if (!strcmp(word, "-depth")) return depth_first = true, make(YES);
    size_t i = 0;
    while (i < CMD_COUNT(table) && strcmp(table[i].name, word)) i++;
    if (i == CMD_COUNT(table)) cmd_usage("unknown expression '%s'", word);
    struct expr *e = make(table[i].kind);
    struct cmd_user u;
    struct cmd_group g;
    struct stat st;
    mode_t mode;
    switch (e->kind) {
    case NAME: case INAME: case PATH: case IPATH: e->text = argument(word); break;
    case TYPE:
        e->text = argument(word);
        if (!*e->text || e->text[strspn(e->text, "fdlcbps,")]) cmd_usage("-type: unknown type '%s'", e->text);
        break;
    case SIZE: parse_count(e, word, true); break;
    case MTIME: case MMIN: case ATIME: case CTIME: case LINKS: case INUM: parse_count(e, word, false); break;
    case NEWER:
        if (stat(argument(word), &st)) cmd_die(1, "%s", args[-1]);
        e->time = st.st_mtim;
        break;
    case USER:
        e->text = argument(word);
        if (cmd_user_find(e->text, &u)) e->n = u.uid;
        else if (!cmd_number(e->text, 0, 0xfffffffeLL, &e->n)) cmd_diex(1, "'%s': unknown user", e->text);
        break;
    case GROUP:
        e->text = argument(word);
        if (cmd_group_find(e->text, &g)) e->n = g.gid;
        else if (!cmd_number(e->text, 0, 0xfffffffeLL, &e->n)) cmd_diex(1, "'%s': unknown group", e->text);
        break;
    case PERM:
        e->text = argument(word);
        if (*e->text == '-') e->sign = -1, e->text++;           /* all of these bits */
        else if (*e->text == '/') e->sign = 1, e->text++;       /* any of them */
        if (!cmd_parse_mode(e->text, 0, false, 0, &mode)) cmd_usage("-perm: bad mode '%s'", e->text);
        e->n = mode;
        break;
    case DELETE:
        depth_first = acts = true;
        break;
    case PRINT: case PRINT0: case QUIT: acts = true; break;
    case EXEC: case OK:
        acts = true;
        e->command = args;
        while (*args && strcmp(*args, ";") &&
               !(e->kind == EXEC && !strcmp(*args, "+") && args > e->command && !strcmp(args[-1], "{}"))) args++;
        if (!*args || args == e->command) cmd_usage("%s: command must end with ';' or '{} +'", word);
        e->argc = (int)(args - e->command);
        if (**args == '+') e->kind = EXEC_MANY, e->argc--;
        *args++ = NULL;
        break;
    default: break;
    }
    return e;
}

static struct expr *parse_and(void)
{
    struct expr *left = parse_primary();
    while (*args && strcmp(*args, ")") && strcmp(*args, "-o") && strcmp(*args, "-or")) {
        if (!strcmp(*args, "-a") || !strcmp(*args, "-and")) args++;
        struct expr *e = make(AND);
        e->a = left;
        e->b = parse_primary();
        left = e;
    }
    return left;
}

static struct expr *parse_or(void)
{
    struct expr *left = parse_and();
    while (*args && (!strcmp(*args, "-o") || !strcmp(*args, "-or"))) {
        args++;
        struct expr *e = make(OR);
        e->a = left;
        e->b = parse_and();
        left = e;
    }
    return left;
}

static bool compare(const struct expr *e, long long value)
{
    return e->sign < 0 ? value < e->n : e->sign > 0 ? value > e->n : value == e->n;
}

static bool run(char **argv)
{
    int status;
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) return cmd_err("cannot fork"), false;
    if (pid == 0) {
        execvp(argv[0], argv);
        cmd_err("%s", argv[0]);
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* Every "{}" in the command is replaced, also inside a word. */
static bool run_for(const struct expr *e, const char *path)
{
    char **argv = cmd_alloc((e->argc + 1) * sizeof(*argv));
    for (int i = 0; i < e->argc; i++) {
        struct cbuf b = {0};
        const char *s = e->command[i], *hit;
        cbuf_reset(&b);
        for (; (hit = strstr(s, "{}")); s = hit + 2) cbuf_add(&b, s, hit - s), cbuf_str(&b, path);
        cbuf_str(&b, s);
        argv[i] = b.s;
    }
    bool ok = true;
    if (e->kind == OK) {
        fflush(stdout);
        for (int i = 0; i < e->argc; i++) fprintf(stderr, "%s ", argv[i]);
        ok = cmd_confirm("run this");
    }
    ok = ok && run(argv);
    for (int i = 0; i < e->argc; i++) free(argv[i]);
    free(argv);
    return ok;
}

static void run_collected(struct expr *e)
{
    if (!e->count) return;
    char **argv = cmd_alloc((e->argc + e->count + 1) * sizeof(*argv));
    memcpy(argv, e->command, e->argc * sizeof(*argv));
    memcpy(argv + e->argc, e->files, e->count * sizeof(*argv));
    if (!run(argv)) cmd_status = 1;
    free(argv);
    for (size_t i = 0; i < e->count; i++) free(e->files[i]);
    e->count = e->bytes = 0;
}

static void finish(struct expr *e)
{
    if (!e) return;
    if (e->kind == EXEC_MANY) run_collected(e);
    finish(e->a);
    finish(e->b);
}

static bool is_empty(const struct cmd_entry *entry)
{
    if (S_ISREG(entry->st.st_mode)) return entry->st.st_size == 0;
    DIR *d = S_ISDIR(entry->st.st_mode) ? opendir(entry->path) : NULL;
    if (!d) return false;
    bool empty = true;
    for (struct dirent *e; empty && (e = readdir(d));)
        empty = !strcmp(e->d_name, ".") || !strcmp(e->d_name, "..");
    closedir(d);
    return empty;
}

static bool evaluate(struct expr *e, const struct cmd_entry *f)
{
    const struct stat *st = &f->st;
    const char *name = f->depth ? f->name : cmd_basename(f->path);
    if (!*name) name = f->path;
    switch (e->kind) {
    case NOT: return !evaluate(e->a, f);
    case AND: return evaluate(e->a, f) && evaluate(e->b, f);
    case OR: return evaluate(e->a, f) || evaluate(e->b, f);
    case YES: return true;
    case NO: return false;
    case NAME: return cmd_match(e->text, name, 0);
    case INAME: return cmd_match(e->text, name, CMD_MATCH_NOCASE);
    case PATH: return cmd_match(e->text, f->path, 0);
    case IPATH: return cmd_match(e->text, f->path, CMD_MATCH_NOCASE);
    case TYPE: {
        char c = cmd_type_char(st->st_mode);
        return strchr(e->text, c == '-' ? 'f' : c) != NULL;
    }
    case SIZE: return compare(e, (st->st_size + e->unit - 1) / e->unit);
    case MTIME: return compare(e, (long long)(now - st->st_mtim.tv_sec) / 86400);
    case MMIN: return compare(e, (long long)(now - st->st_mtim.tv_sec) / 60);
    case ATIME: return compare(e, (long long)(now - st->st_atim.tv_sec) / 86400);
    case CTIME: return compare(e, (long long)(now - st->st_ctim.tv_sec) / 86400);
    case NEWER: return st->st_mtim.tv_sec > e->time.tv_sec ||
                       (st->st_mtim.tv_sec == e->time.tv_sec && st->st_mtim.tv_nsec > e->time.tv_nsec);
    case USER: return st->st_uid == (uid_t)e->n;
    case GROUP: return st->st_gid == (gid_t)e->n;
    case PERM: {
        mode_t bits = st->st_mode & 07777, want = (mode_t)e->n;
        return e->sign < 0 ? (bits & want) == want : e->sign > 0 ? !want || (bits & want) : bits == want;
    }
    case LINKS: return compare(e, st->st_nlink);
    case INUM: return compare(e, (long long)st->st_ino);
    case EMPTY: return is_empty(f);
    case PRINT: puts(f->path); return true;
    case PRINT0: fputs(f->path, stdout), putchar(0); return true;
    case DELETE:
        if (!f->depth && !strcmp(f->path, ".")) return true;
        if (!(S_ISDIR(st->st_mode) ? rmdir(f->path) : unlink(f->path))) return true;
        cmd_err("%s", f->path);
        return false;
    case PRUNE: pruned = true; return true;
    case QUIT: quit = true; return true;
    case EXEC: case OK: return run_for(e, f->path);
    case EXEC_MANY: {
        size_t n = strlen(f->path) + 1 + sizeof(char *);
        if (e->count && (e->bytes + n > 60000 || e->count >= 1000)) run_collected(e);
        if (!(e->count & 63)) e->files = cmd_realloc(e->files, (e->count + 64) * sizeof(*e->files));
        e->files[e->count++] = cmd_strdup(f->path);
        e->bytes += n;
        return true;
    }
    }
    return false;
}

static int visit(const struct cmd_entry *f, void *context)
{
    bool dir = S_ISDIR(f->st.st_mode);
    pruned = false;
    if (!(dir && depth_first && !f->post) && !(f->post && !depth_first) && f->depth >= min_depth)
        evaluate(context, f);
    if (quit) return CMD_WALK_STOP;
    if (dir && !f->post && f->depth >= max_depth) {
        /* Not entered, so there will be no second visit either. */
        if (depth_first && f->depth >= min_depth) evaluate(context, f);
        return quit ? CMD_WALK_STOP : CMD_WALK_PRUNE;
    }
    return pruned && !depth_first ? CMD_WALK_PRUNE : CMD_WALK_NEXT;
}

int main(int argc, char **argv)
{
    cmd_init(argc, argv, help);
    int i = 1, first;
    unsigned flags = 0;
    if (i < argc && !strcmp(argv[i], "-H")) flags = CMD_WALK_FOLLOW_ROOT, i++;
    for (first = i; i < argc && argv[i][0] != '-' && strcmp(argv[i], "(") && strcmp(argv[i], "!"); i++) {}
    int count = i - first;
    args = argv + i;
    now = time(NULL);
    struct expr *e = *args ? parse_or() : make(YES);
    if (*args) cmd_usage("unexpected '%s'", *args);
    if (!acts) {
        struct expr *both = make(AND);
        both->a = e;
        both->b = make(PRINT);
        e = both;
    }
    flags |= CMD_WALK_POST | (one_device ? CMD_WALK_XDEV : 0);
    if (!count) cmd_walk(".", flags, visit, e);
    for (int k = 0; k < count && !quit; k++) cmd_walk(argv[first + k], flags, visit, e);
    finish(e);
    return cmd_finish();
}
