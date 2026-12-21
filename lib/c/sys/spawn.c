/* posix_spawn() over SYS_spawn.
 *
 * The kernel wants the final descriptor table of the child, so the file
 * actions are executed on a model of that table here in the parent; files
 * opened by actions are opened (close-on-exec) by the parent as well. */
#include <spawn.h>
#include <fcntl.h>
#include <limits.h>
#include <paths.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "libc.h"
#include "exec.h"

struct __spawn_action {
    enum { OPEN, CLOSE, DUP2, CHDIR } kind;
    int fd, newfd, flags;
    mode_t mode;
    char *path;
};

#define TABLE 1024
struct model {
    int parent[TABLE];                  /* parent's descriptor or -1 */
    unsigned char cloexec[TABLE];
    int opened[64], nopened;
    char cwd[PATH_MAX];
    int has_cwd;
};

static const char *join(struct model *m, const char *path, char *buf)
{
    if (!m->has_cwd || path[0] == '/') return path;
    if (strlen(m->cwd) + strlen(path) + 2 > PATH_MAX) return path;
    strcpy(buf, m->cwd);
    strcat(buf, "/");
    return strcat(buf, path);
}

static int run_action(struct model *m, const struct __spawn_action *a)
{
    char buf[PATH_MAX];
    switch (a->kind) {
    case OPEN: {
        if (m->nopened == (int)countof(m->opened)) return EMFILE;
        long fd = SC(SYS_open, join(m, a->path, buf), a->flags | O_CLOEXEC, a->mode);
        if (is_error(fd)) return (int)-fd;
        m->opened[m->nopened++] = (int)fd;
        m->parent[a->fd] = (int)fd;
        m->cloexec[a->fd] = !!(a->flags & O_CLOEXEC);
        return 0;
    }
    case CLOSE:
        m->parent[a->fd] = -1;
        return 0;
    case DUP2:
        if (m->parent[a->fd] < 0) return EBADF;
        m->parent[a->newfd] = m->parent[a->fd];
        m->cloexec[a->newfd] = 0;
        return 0;
    case CHDIR: {
        const char *dir = join(m, a->path, buf);
        if (strlen(dir) >= sizeof(m->cwd)) return ENAMETOOLONG;
        memmove(m->cwd, dir, strlen(dir) + 1);
        m->has_cwd = 1;
        return 0;
    }
    }
    return EINVAL;
}

struct spawn_ctx {
    struct spawn_args args;
    struct model *model;
    const sigset_t *mask;
    pid_t pid;
};

static int try_spawn(const char *path, void *p)
{
    struct spawn_ctx *c = p;
    char buf[PATH_MAX];
    c->args.path = c->model ? join(c->model, path, buf) : path;
    /* The child starts with the mask of the calling thread. */
    sigset_t old;
    if (c->mask) SC(SYS_sigprocmask, SIG_SETMASK, c->mask, &old);
    long r = SC(SYS_spawn, &c->args);
    if (r == -ENOEXEC) {
        char *const *argv = c->args.argv;
        char **sh = __script_argv(c->args.path, argv);
        if (sh) {
            c->args.path = _PATH_BSHELL;
            c->args.argv = sh;
            r = SC(SYS_spawn, &c->args);
            c->args.argv = argv;
            free(sh);
        }
    }
    if (c->mask) SC(SYS_sigprocmask, SIG_SETMASK, &old, 0);
    if (is_error(r)) return (int)-r;
    c->pid = (pid_t)r;
    return 0;
}

static int spawn_common(pid_t *pid, const char *file, int search,
                        const posix_spawn_file_actions_t *actions,
                        const posix_spawnattr_t *attr, char *const argv[], char *const envp[])
{
    struct spawn_ctx c = { .args = { .argv = argv, .envp = envp ? envp : environ } };
    struct spawn_fdmap *map = 0;
    int r = 0;
    if (attr) {
        if (attr->__flags & POSIX_SPAWN_SETPGROUP) {
            c.args.flags |= SPAWN_SETPGID;
            c.args.pgid = attr->__pgroup;
        }
        if (attr->__flags & POSIX_SPAWN_SETSID) c.args.flags |= SPAWN_SETSID;
        if (attr->__flags & POSIX_SPAWN_SETSIGDEF) c.args.flags |= SPAWN_DEFSIGNALS;
        if (attr->__flags & POSIX_SPAWN_SETSIGMASK) c.mask = &attr->__mask;
        if (attr->__flags & POSIX_SPAWN_RESETIDS && getuid() != geteuid()) {
            c.args.flags |= SPAWN_SETCRED;
            c.args.uid = getuid();
            c.args.gid = getgid();
        }
    }
    if (actions && actions->__used) {
        struct model *m = c.model = malloc(sizeof(*m));
        if (!m) return ENOMEM;
        m->nopened = m->has_cwd = 0;
        for (int fd = 0; fd < TABLE; fd++) {
            long f = SC(SYS_fcntl, fd, F_GETFD, 0);
            m->parent[fd] = is_error(f) ? -1 : fd;
            m->cloexec[fd] = !is_error(f) && (f & FD_CLOEXEC);
        }
        for (int i = 0; i < actions->__used && !r; i++) r = run_action(m, &actions->__list[i]);
        uint32_t n = 0;
        for (int fd = 0; fd < TABLE; fd++) n += m->parent[fd] >= 0 && !m->cloexec[fd];
        if (!r && !(map = malloc((n + 1) * sizeof(*map)))) r = ENOMEM;
        if (!r) {
            n = 0;
            for (int fd = 0; fd < TABLE; fd++)
                if (m->parent[fd] >= 0 && !m->cloexec[fd])
                    map[n++] = (struct spawn_fdmap){ m->parent[fd], fd };
            c.args.fdmap = map;
            c.args.nfdmap = n;
            if (m->has_cwd) c.args.cwd = m->cwd;
        }
    }
    if (!r) r = search ? __search_path(file, try_spawn, &c) : try_spawn(file, &c);
    if (c.model) {
        for (int i = 0; i < c.model->nopened; i++) SC(SYS_close, c.model->opened[i]);
        free(c.model);
    }
    free(map);
    if (!r && pid) *pid = c.pid;
    return r;
}

int posix_spawn(pid_t *restrict pid, const char *restrict path,
                const posix_spawn_file_actions_t *actions, const posix_spawnattr_t *restrict attr,
                char *const argv[], char *const envp[])
{
    return spawn_common(pid, path, 0, actions, attr, argv, envp);
}
int posix_spawnp(pid_t *restrict pid, const char *restrict file,
                 const posix_spawn_file_actions_t *actions, const posix_spawnattr_t *restrict attr,
                 char *const argv[], char *const envp[])
{
    return spawn_common(pid, file, 1, actions, attr, argv, envp);
}

/* --- File actions -------------------------------------------------------- */
int posix_spawn_file_actions_init(posix_spawn_file_actions_t *a)
{
    *a = (posix_spawn_file_actions_t){ 0, 0, 0 };
    return 0;
}
int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *a)
{
    for (int i = 0; i < a->__used; i++) free(a->__list[i].path);
    free(a->__list);
    return posix_spawn_file_actions_init(a);
}
static int add(posix_spawn_file_actions_t *a, struct __spawn_action act, const char *path)
{
    if (act.fd < 0 || act.fd >= TABLE || act.newfd < 0 || act.newfd >= TABLE) return EBADF;
    if (a->__used == a->__size) {
        int size = a->__size ? 2 * a->__size : 8;
        struct __spawn_action *list = realloc(a->__list, (size_t)size * sizeof(*list));
        if (!list) return ENOMEM;
        a->__list = list;
        a->__size = size;
    }
    act.path = 0;
    if (path && !(act.path = strdup(path))) return ENOMEM;
    a->__list[a->__used++] = act;
    return 0;
}
int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *restrict a, int fd,
                                     const char *restrict path, int flags, mode_t mode)
{
    return add(a, (struct __spawn_action){ .kind = OPEN, .fd = fd, .flags = flags, .mode = mode }, path);
}
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *a, int fd)
{
    return add(a, (struct __spawn_action){ .kind = CLOSE, .fd = fd }, 0);
}
int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *a, int fd, int newfd)
{
    return add(a, (struct __spawn_action){ .kind = DUP2, .fd = fd, .newfd = newfd }, 0);
}
int posix_spawn_file_actions_addchdir_np(posix_spawn_file_actions_t *restrict a,
                                         const char *restrict path)
{
    return add(a, (struct __spawn_action){ .kind = CHDIR }, path);
}

/* --- Attributes ---------------------------------------------------------- */
int posix_spawnattr_init(posix_spawnattr_t *attr) { return *attr = (posix_spawnattr_t){ 0 }, 0; }
int posix_spawnattr_destroy(posix_spawnattr_t *attr) { return (void)attr, 0; }
int posix_spawnattr_setflags(posix_spawnattr_t *attr, short flags)
{
    const int known = POSIX_SPAWN_RESETIDS | POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF |
                      POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSID;
    if (flags & ~known) return EINVAL;
    attr->__flags = flags;
    return 0;
}
int posix_spawnattr_getflags(const posix_spawnattr_t *restrict attr, short *restrict flags)
{
    return *flags = attr->__flags, 0;
}
int posix_spawnattr_setpgroup(posix_spawnattr_t *attr, pid_t pg) { return attr->__pgroup = pg, 0; }
int posix_spawnattr_getpgroup(const posix_spawnattr_t *restrict attr, pid_t *restrict pg)
{
    return *pg = attr->__pgroup, 0;
}
int posix_spawnattr_setsigmask(posix_spawnattr_t *restrict attr, const sigset_t *restrict mask)
{
    return attr->__mask = *mask, 0;
}
/* SPAWN_DEFSIGNALS resets every ignored signal, a superset of `set`. */
int posix_spawnattr_setsigdefault(posix_spawnattr_t *restrict attr, const sigset_t *restrict set)
{
    return attr->__default = *set, 0;
}
