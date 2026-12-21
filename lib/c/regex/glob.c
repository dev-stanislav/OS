/* glob(): expands patterns to path names. */
#include "libc.h"
#include <dirent.h>
#include <fnmatch.h>
#include <glob.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct state {
    int flags;
    int (*errfunc)(const char *, int);
    glob_t *g;
    size_t capacity;
    int error;                          /* GLOB_NOSPACE or GLOB_ABORTED */
    char path[PATH_MAX];                /* the part that is already matched */
};

static int add(struct state *st, const char *path, int slash)
{
    glob_t *g = st->g;
    size_t used = g->gl_offs + g->gl_pathc, n = strlen(path);
    if (used + 2 > st->capacity) {
        size_t want = st->capacity * 2 > used + 16 ? st->capacity * 2 : used + 16;
        char **v = reallocarray(g->gl_pathv, want, sizeof(char *));
        if (!v) return st->error = GLOB_NOSPACE;
        if (!g->gl_pathv) memset(v, 0, g->gl_offs * sizeof(char *));
        g->gl_pathv = v;
        st->capacity = want;
    }
    char *copy = malloc(n + 2);
    if (!copy) return st->error = GLOB_NOSPACE;
    memcpy(copy, path, n + 1);
    if (slash && n && copy[n - 1] != '/') strcpy(copy + n, "/");
    g->gl_pathv[used] = copy;
    g->gl_pathv[used + 1] = NULL;
    g->gl_pathc++;
    return 0;
}

static int has_magic(const char *s, size_t n, int flags)
{
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\' && !(flags & GLOB_NOESCAPE) && i + 1 < n) i++;
        else if (s[i] == '*' || s[i] == '?' || (s[i] == '[' && memchr(s + i, ']', n - i))) return 1;
    }
    return 0;
}

static int failed(struct state *st, const char *dir, int err)
{
    if ((st->errfunc && st->errfunc(dir, err)) || st->flags & GLOB_ERR) st->error = GLOB_ABORTED;
    return st->error;
}

/* Appends the matches of `pat` below st->path[0..len). */
static int expand(struct state *st, size_t len, const char *pat)
{
    while (*pat == '/') {
        if (len + 1 >= sizeof(st->path)) return 0;
        st->path[len++] = *pat++;
    }
    st->path[len] = 0;
    struct stat sb;
    if (!*pat) {                        /* everything matched: does it exist? */
        if (lstat(st->path, &sb)) return 0;
        int dir = 0;
        if (st->flags & (GLOB_MARK | GLOB_ONLYDIR)) dir = !stat(st->path, &sb) && S_ISDIR(sb.st_mode);
        if (st->flags & GLOB_ONLYDIR && !dir) return 0;
        return add(st, st->path, dir && st->flags & GLOB_MARK);
    }
    size_t n = strcspn(pat, "/");
    if (!has_magic(pat, n, st->flags)) {        /* copied, not searched */
        size_t to = len;
        for (size_t i = 0; i < n; i++) {
            if (pat[i] == '\\' && !(st->flags & GLOB_NOESCAPE) && i + 1 < n) i++;
            if (to + 1 >= sizeof(st->path)) return 0;
            st->path[to++] = pat[i];
        }
        return expand(st, to, pat + n);
    }
    if (n > NAME_MAX * 4) return 0;
    char part[NAME_MAX * 4 + 1];
    memcpy(part, pat, n);
    part[n] = 0;
    DIR *dir = opendir(len ? st->path : ".");
    if (!dir) {
        if (errno == ENOENT || errno == ENOTDIR) return 0;
        return failed(st, len ? st->path : ".", errno);
    }
    int flags = (st->flags & GLOB_NOESCAPE ? FNM_NOESCAPE : 0) | (st->flags & GLOB_PERIOD ? 0 : FNM_PERIOD);
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(dir);
        if (!e) {
            if (errno) failed(st, st->path, errno);
            break;
        }
        size_t name = strlen(e->d_name);
        if (e->d_name[0] == '.' && part[0] != '.' && (name == 1 || (name == 2 && e->d_name[1] == '.')))
            continue;
        if (pat[n] == '/' && e->d_type != DT_UNKNOWN && e->d_type != DT_DIR && e->d_type != DT_LNK)
            continue;                   /* cannot have entries */
        if (fnmatch(part, e->d_name, flags) || len + name >= sizeof(st->path)) continue;
        memcpy(st->path + len, e->d_name, name + 1);
        if (expand(st, len + name, pat + n)) break;
        st->path[len] = 0;
    }
    closedir(dir);
    return st->error;
}

static int compare(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* "~" and "~name" at the start; returns a new string, or NULL without memory. */
static char *expand_tilde(const char *pattern, int flags, int *unknown)
{
    size_t n = strcspn(pattern + 1, "/");
    char name[256], *result;
    const char *home = NULL;
    if (n >= sizeof(name)) return strdup(pattern);
    memcpy(name, pattern + 1, n);
    name[n] = 0;
    struct passwd *pw = NULL;
    if (!n && !(home = getenv("HOME"))) pw = getpwuid(getuid());
    if (n) pw = getpwnam(name);
    if (pw) home = pw->pw_dir;
    if (!home) {
        *unknown = !!(flags & GLOB_TILDE_CHECK);
        return strdup(pattern);
    }
    return asprintf(&result, "%s%s", home, pattern + 1 + n) < 0 ? NULL : result;
}

static int glob_one(struct state *st, const char *pattern)
{
    size_t before = st->g->gl_pathc;
    char *expanded = NULL;
    int unknown = 0;
    if (*pattern == '~' && st->flags & (GLOB_TILDE | GLOB_TILDE_CHECK)) {
        if (!(expanded = expand_tilde(pattern, st->flags, &unknown))) return GLOB_NOSPACE;
        pattern = expanded;
    }
    if (*pattern && !unknown) expand(st, 0, pattern);
    free(expanded);
    size_t found = st->g->gl_pathc - before;
    if (found && !(st->flags & GLOB_NOSORT))
        qsort(st->g->gl_pathv + st->g->gl_offs + before, found, sizeof(char *), compare);
    return st->error;
}

/* GLOB_BRACE: "a{b,c}d" is globbed as "abd" and "acd".  `budget` stops
 * patterns such as {a,b}{a,b}{a,b}... that would double for ever. */
static int braces(struct state *st, const char *pattern, int *budget)
{
    const char *open = NULL, *p;
    int depth;
    if (st->flags & GLOB_BRACE)
        for (p = pattern; *p; p++) {
            if (*p == '\\' && !(st->flags & GLOB_NOESCAPE) && p[1]) p++;
            else if (*p == '{' && p[1] == '}') p++;     /* "{}" is ordinary (find -exec) */
            else if (*p == '{') {
                open = p;
                break;
            }
        }
    const char *close = NULL;
    if (open)
        for (depth = 0, p = open; *p && !close; p++) {
            if (*p == '\\' && !(st->flags & GLOB_NOESCAPE) && p[1]) p++;
            else if (*p == '{') depth++;
            else if (*p == '}' && !--depth) close = p;
        }
    if (!close) {
        if (--*budget < 0) return st->error = GLOB_NOSPACE;
        return glob_one(st, pattern);
    }
    size_t head = (size_t)(open - pattern), tail = strlen(close + 1);
    for (const char *item = open + 1; item <= close;) {
        for (depth = 0, p = item; p < close && (depth || *p != ','); p++) {
            if (*p == '\\' && !(st->flags & GLOB_NOESCAPE) && p + 1 < close) p++;
            else if (*p == '{') depth++;
            else if (*p == '}') depth--;
        }
        size_t n = (size_t)(p - item);
        char *whole = malloc(head + n + tail + 1);
        if (!whole) return st->error = GLOB_NOSPACE;
        memcpy(whole, pattern, head);
        memcpy(whole + head, item, n);
        memcpy(whole + head + n, close + 1, tail + 1);
        int r = braces(st, whole, budget);
        free(whole);
        if (r) return r;
        item = p + 1;
    }
    return 0;
}

int glob(const char *restrict pattern, int flags, int (*errfunc)(const char *, int), glob_t *restrict g)
{
    struct state *st = malloc(sizeof(*st));
    if (!(flags & GLOB_DOOFFS)) g->gl_offs = 0;
    if (!(flags & GLOB_APPEND)) g->gl_pathc = 0, g->gl_pathv = NULL;
    if (!st) return GLOB_NOSPACE;
    *st = (struct state){ .flags = flags, .errfunc = errfunc, .g = g };
    size_t before = g->gl_pathc;
    st->capacity = g->gl_pathv ? g->gl_offs + before + 1 : 0;
    int budget = 10000;
    int r = braces(st, pattern, &budget);
    if (!r && g->gl_pathc == before) {
        if (flags & GLOB_NOCHECK || (flags & GLOB_NOMAGIC && !has_magic(pattern, strlen(pattern), flags)))
            r = add(st, pattern, 0);
        else r = GLOB_NOMATCH;
    }
    free(st);
    return r;
}

void globfree(glob_t *g)
{
    for (size_t i = 0; i < g->gl_pathc; i++) free(g->gl_pathv[g->gl_offs + i]);
    free(g->gl_pathv);
    g->gl_pathv = NULL;
    g->gl_pathc = 0;
}
