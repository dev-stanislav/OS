/* Modes, paths, tree walks, copying and removing. */
#include <cmd.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

char cmd_type_char(mode_t mode)
{
    return S_ISDIR(mode) ? 'd' : S_ISLNK(mode) ? 'l' : S_ISCHR(mode) ? 'c' : S_ISBLK(mode) ? 'b'
         : S_ISFIFO(mode) ? 'p' : S_ISSOCK(mode) ? 's' : '-';
}

char *cmd_mode_string(char out[11], mode_t mode)
{
    out[0] = cmd_type_char(mode);
    for (int i = 0; i < 9; i++) out[1 + i] = mode & (0400 >> i) ? "rwxrwxrwx"[i] : '-';
    if (mode & S_ISUID) out[3] = mode & S_IXUSR ? 's' : 'S';
    if (mode & S_ISGID) out[6] = mode & S_IXGRP ? 's' : 'S';
    if (mode & S_ISVTX) out[9] = mode & S_IXOTH ? 't' : 'T';
    out[10] = 0;
    return out;
}

bool cmd_parse_mode(const char *s, mode_t old, bool is_dir, mode_t umask_bits, mode_t *out)
{
    mode_t mode = old & 07777;
    if (*s >= '0' && *s <= '7') {
        unsigned v = 0;
        for (; *s >= '0' && *s <= '7'; s++)
            if ((v = v * 8 + (*s - '0')) > 07777) return false;
        *out = v;
        return !*s;
    }
    for (;;) {
        mode_t who = 0;
        bool all = false;
        for (;; s++) {
            if (*s == 'u') who |= 04700;
            else if (*s == 'g') who |= 02070;
            else if (*s == 'o') who |= 01007;
            else if (*s == 'a') who |= 07777;
            else break;
        }
        if (!who) who = 07777, all = true;
        if (*s != '+' && *s != '-' && *s != '=') return false;
        while (*s == '+' || *s == '-' || *s == '=') {
            char op = *s++;
            mode_t bits = 0;
            if (*s == 'u' || *s == 'g' || *s == 'o') {
                mode_t from = *s == 'u' ? mode >> 6 : *s == 'g' ? mode >> 3 : mode;
                bits = (from & 7) * 0111;
                s++;
            } else {
                for (;; s++) {
                    if (*s == 'r') bits |= 0444;
                    else if (*s == 'w') bits |= 0222;
                    else if (*s == 'x') bits |= 0111;
                    else if (*s == 'X') bits |= is_dir || (mode & 0111) ? 0111 : 0;
                    else if (*s == 's') bits |= 06000;
                    else if (*s == 't') bits |= 01000;
                    else break;
                }
            }
            bits &= who;
            if (all) bits &= ~umask_bits;
            if (op == '+') mode |= bits;
            else if (op == '-') mode &= ~bits;
            else mode = (mode & ~(who & (is_dir ? 01777 : 07777))) | bits;
        }
        if (!*s) break;
        if (*s++ != ',') return false;
    }
    *out = mode;
    return true;
}

const char *cmd_basename(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

char *cmd_join(const char *dir, const char *name)
{
    size_t n = strlen(dir);
    while (n > 1 && dir[n - 1] == '/') n--;
    struct cbuf b = {0};
    cbuf_add(&b, dir, n);
    if (n && b.s[n - 1] != '/') cbuf_putc(&b, '/');
    cbuf_str(&b, name);
    return b.s;
}

bool cmd_is_dir(const char *path)
{
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}

bool cmd_write_all(int fd, const void *data, size_t n)
{
    const char *p = data;
    while (n) {
        ssize_t done = write(fd, p, n);
        if (done < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        p += done;
        n -= done;
    }
    return true;
}

bool cmd_mkdirs(const char *path, mode_t mode)
{
    char *copy = cmd_strdup(path);
    bool ok = true;
    for (char *p = copy + 1; ok && copy[0]; p++) {
        if (*p && *p != '/') continue;
        char saved = *p;
        *p = 0;
        /* Parents must stay usable for the owner whatever the umask is. */
        if (mkdir(copy, saved ? 0777 : mode)) {
            int error = errno;
            if (!cmd_is_dir(copy)) errno = error == EEXIST ? ENOTDIR : error, ok = false;
        } else if (saved) {
            struct stat st;
            if (!stat(copy, &st)) chmod(copy, (st.st_mode & 07777) | 0300);
        }
        if (!saved) break;
        *p = saved;
        while (p[1] == '/') p++;
        if (!p[1]) break;
    }
    int error = errno;
    free(copy);
    errno = error;
    return ok;
}

/* --- walk ------------------------------------------------------------------- */
struct walk {
    struct cbuf path;
    unsigned flags;
    cmd_visit visit;
    void *context;
    dev_t dev;
};

static int by_name(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* The names are read completely first, so that a visitor may remove entries
 * and deep trees do not use up descriptors. */
static char **read_names(const char *path, size_t *count)
{
    DIR *d = opendir(path);
    if (!d) return NULL;
    char **names = cmd_alloc(sizeof(*names));
    size_t n = 0, cap = 1;
    struct dirent *e;
    errno = 0;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (n == cap) names = cmd_realloc(names, (cap *= 2) * sizeof(*names));
        names[n++] = cmd_strdup(e->d_name);
        errno = 0;
    }
    if (errno) cmd_err("%s", path);
    closedir(d);
    qsort(names, n, sizeof(*names), by_name);
    *count = n;
    return names;
}

static bool walk_one(struct walk *w, int depth)
{
    struct cmd_entry e = {.depth = depth};
    bool follow = depth == 0 && (w->flags & CMD_WALK_FOLLOW_ROOT);
    if (follow ? stat(w->path.s, &e.st) && lstat(w->path.s, &e.st) : lstat(w->path.s, &e.st)) {
        cmd_err("%s", w->path.s);
        return true;
    }
    if (depth == 0) w->dev = e.st.st_dev;
    e.path = w->path.s;
    e.name = depth ? cmd_basename(w->path.s) : w->path.s;
    int verdict = w->visit(&e, w->context);
    if (verdict != CMD_WALK_NEXT || !S_ISDIR(e.st.st_mode)) return verdict != CMD_WALK_STOP;
    if ((w->flags & CMD_WALK_XDEV) && e.st.st_dev != w->dev) return true;

    size_t count = 0, base = w->path.n;
    char **names = read_names(w->path.s, &count);
    bool go = true;
    if (!names) {
        cmd_err("%s", w->path.s);
    } else {
        for (size_t i = 0; i < count; i++) {
            if (go) {
                if (w->path.s[w->path.n - 1] != '/') cbuf_putc(&w->path, '/');
                cbuf_str(&w->path, names[i]);
                go = walk_one(w, depth + 1);
                w->path.n = base;
                w->path.s[base] = 0;
            }
            free(names[i]);
        }
        free(names);
    }
    if (go && (w->flags & CMD_WALK_POST)) {
        e.path = w->path.s;                     /* the buffer may have moved */
        e.name = depth ? cmd_basename(w->path.s) : w->path.s;
        e.post = true;
        go = w->visit(&e, w->context) != CMD_WALK_STOP;
    }
    return go;
}

bool cmd_walk(const char *path, unsigned flags, cmd_visit visit, void *context)
{
    struct walk w = {.flags = flags, .visit = visit, .context = context};
    cbuf_str(&w.path, path);
    bool go = walk_one(&w, 0);
    cbuf_free(&w.path);
    return go;
}

/* --- copy --------------------------------------------------------------------------- */
bool cmd_copy_data(int in, int out, const char *from, const char *to)
{
    size_t size = 64 * 1024;
    char *buf = cmd_alloc(size);
    ssize_t n;
    bool ok = true;
    while ((n = read(in, buf, size)) != 0) {
        if (n < 0) {
            if (errno == EINTR) continue;
            cmd_err("%s", from);
            ok = false;
            break;
        }
        if (!cmd_write_all(out, buf, n)) {
            cmd_err("%s", to);
            ok = false;
            break;
        }
    }
    free(buf);
    return ok;
}

/* Is `path` (which need not exist) inside the directory `dir`? */
static bool is_inside(const char *path, const struct stat *dir)
{
    struct cbuf p = {0};
    struct stat st, parent;
    bool inside = false;
    cbuf_str(&p, path);
    while (stat(p.s, &st)) {                    /* nearest existing parent */
        char *slash = strrchr(p.s, '/');
        cbuf_reset(&p);
        if (!slash) cbuf_str(&p, ".");
        else {
            const char *end = path + (slash - p.s);
            cbuf_add(&p, path, end == path ? 1 : (size_t)(end - path));
        }
        if (!strcmp(p.s, ".") || !strcmp(p.s, "/")) {
            if (stat(p.s, &st)) goto done;
            break;
        }
    }
    for (int depth = 0; depth < 256; depth++) {
        if (st.st_dev == dir->st_dev && st.st_ino == dir->st_ino) {
            inside = true;
            break;
        }
        cbuf_str(&p, S_ISDIR(st.st_mode) ? "/.." : "/../");
        if (stat(p.s, &parent) || (parent.st_ino == st.st_ino && parent.st_dev == st.st_dev)) break;
        st = parent;
    }
done:
    cbuf_free(&p);
    return inside;
}

static void keep_metadata(const char *to, const struct stat *st)
{
    struct timespec times[2] = {st->st_atim, st->st_mtim};
    bool link = S_ISLNK(st->st_mode);
    mode_t mode = st->st_mode & 07777;
    /* Ownership needs privileges; without them drop set-id bits instead. */
    if (lchown(to, st->st_uid, st->st_gid)) mode &= 01777;
    if (!link && chmod(to, mode)) cmd_err("%s", to);
    if (utimensat(AT_FDCWD, to, times, link ? AT_SYMLINK_NOFOLLOW : 0) && !link) cmd_err("%s", to);
}

static bool copy_link(const char *from, const char *to, bool exists)
{
    char target[4096];
    ssize_t n = readlink(from, target, sizeof(target) - 1);
    if (n < 0) return cmd_err("%s", from), false;
    target[n] = 0;
    if (exists && unlink(to)) return cmd_err("%s", to), false;
    if (symlink(target, to)) return cmd_err("%s", to), false;
    return true;
}

static bool copy_file(const char *from, const char *to, const struct stat *st,
                      const struct cmd_copy *o)
{
    int in = open(from, O_RDONLY | O_CLOEXEC);
    if (in < 0) return cmd_err("%s", from), false;
    int out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, st->st_mode & 0777);
    if (out < 0 && o->force && !unlink(to))
        out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, st->st_mode & 0777);
    if (out < 0) {
        cmd_err("%s", to);
        close(in);
        return false;
    }
    bool ok = cmd_copy_data(in, out, from, to);
    close(in);
    if (close(out)) cmd_err("%s", to), ok = false;
    return ok;
}

static bool copy_any(const char *from, const char *to, const struct cmd_copy *o, bool top)
{
    struct stat st, dst;
    if (o->recursive || o->no_deref ? lstat(from, &st) : stat(from, &st)) return cmd_err("%s", from), false;
    bool exists = !lstat(to, &dst);
    if (exists && S_ISLNK(dst.st_mode) && !S_ISLNK(st.st_mode)) {
        /* Write through links to files; a dangling link is replaced. */
        if (stat(to, &dst)) {
            if (unlink(to)) return cmd_err("%s", to), false;
            exists = false;
        }
    }
    if (exists && dst.st_dev == st.st_dev && dst.st_ino == st.st_ino) {
        cmd_errx("'%s' and '%s' are the same file", from, to);
        return false;
    }
    if (S_ISDIR(st.st_mode)) {
        if (!o->recursive) return cmd_errx("'%s' is a directory (use -r)", from), false;
        if (exists && !S_ISDIR(dst.st_mode))
            return cmd_errx("cannot replace '%s' with directory '%s'", to, from), false;
        if (top && is_inside(to, &st))
            return cmd_errx("cannot copy '%s' into itself, '%s'", from, to), false;
        /* Writable while it is being filled; the real mode follows. */
        if (!exists && mkdir(to, (st.st_mode & 0777) | 0700)) return cmd_err("%s", to), false;
        if (o->verbose) printf("'%s' -> '%s'\n", from, to);
        size_t count = 0;
        char **names = read_names(from, &count);
        if (!names) return cmd_err("%s", from), false;
        bool ok = true;
        for (size_t i = 0; i < count; i++) {
            char *a = cmd_join(from, names[i]), *b = cmd_join(to, names[i]);
            if (!copy_any(a, b, o, false)) ok = false;
            free(a);
            free(b);
            free(names[i]);
        }
        free(names);
        if (o->preserve) keep_metadata(to, &st);
        else if (!exists) {
            mode_t mask = umask(0);
            umask(mask);
            chmod(to, st.st_mode & 0777 & ~mask);
        }
        return ok;
    }
    if (exists && S_ISDIR(dst.st_mode)) return cmd_errx("'%s' is a directory", to), false;
    if (exists && o->interactive && !cmd_confirm("overwrite '%s'", to)) return true;
    bool ok;
    if (S_ISLNK(st.st_mode)) ok = copy_link(from, to, exists);
    else if (S_ISREG(st.st_mode) || !o->recursive) ok = copy_file(from, to, &st, o);
    else return cmd_errx("'%s' is a special file, skipped", from), false;
    if (ok && o->preserve) keep_metadata(to, &st);
    if (ok && o->verbose) printf("'%s' -> '%s'\n", from, to);
    return ok;
}

bool cmd_copy(const char *from, const char *to, const struct cmd_copy *options)
{
    return copy_any(from, to, options, true);
}

static int remove_visit(const struct cmd_entry *e, void *context)
{
    bool dir = S_ISDIR(e->st.st_mode);
    if (dir && !e->post) return CMD_WALK_NEXT;
    if (dir ? rmdir(e->path) : unlink(e->path)) {
        cmd_err("%s", e->path);
        *(bool *)context = false;
    }
    return CMD_WALK_NEXT;
}

bool cmd_remove_tree(const char *path)
{
    bool ok = true;
    cmd_walk(path, CMD_WALK_POST, remove_visit, &ok);
    return ok;
}
