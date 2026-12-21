/* Names in the filesystem. */
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <unistd.h>
#include <utime.h>
#include "libc.h"

int stat(const char *restrict path, struct stat *restrict st) { return SCE(SYS_stat, path, st); }
int lstat(const char *restrict path, struct stat *restrict st) { return SCE(SYS_lstat, path, st); }
int fstat(int fd, struct stat *st) { return SCE(SYS_fstat, fd, st); }
int mkdir(const char *path, mode_t mode) { return SCE(SYS_mkdir, path, mode); }
int rmdir(const char *path) { return SCE(SYS_rmdir, path); }
int unlink(const char *path) { return SCE(SYS_unlink, path); }
int rename(const char *from, const char *to) { return SCE(SYS_rename, from, to); }
int link(const char *from, const char *to) { return SCE(SYS_link, from, to); }
int symlink(const char *target, const char *path) { return SCE(SYS_symlink, target, path); }
ssize_t readlink(const char *restrict path, char *restrict buf, size_t size)
{
    return SCE(SYS_readlink, path, buf, size);
}
int truncate(const char *path, off_t len) { return SCE(SYS_truncate, path, LOHI(len)); }
int chmod(const char *path, mode_t mode) { return SCE(SYS_chmod, path, mode); }
int fchmod(int fd, mode_t mode) { return SCE(SYS_fchmod, fd, mode); }
int chown(const char *path, uid_t u, gid_t g) { return SCE(SYS_chown, path, u, g); }
int lchown(const char *path, uid_t u, gid_t g) { return SCE(SYS_lchown, path, u, g); }
int fchown(int fd, uid_t u, gid_t g) { return SCE(SYS_fchown, fd, u, g); }
int access(const char *path, int mode) { return SCE(SYS_access, path, mode); }
mode_t umask(mode_t mask) { return (mode_t)SC(SYS_umask, mask); }
int mknod(const char *path, mode_t mode, dev_t dev) { return SCE(SYS_mknod, path, mode, LOHI(dev)); }
int mkfifo(const char *path, mode_t mode) { return mknod(path, S_IFIFO | (mode & 07777), 0); }
int chdir(const char *path) { return SCE(SYS_chdir, path); }
int fchdir(int fd) { return SCE(SYS_fchdir, fd); }

int remove(const char *path)
{
    long r = SC(SYS_unlink, path);
    if (r == -EISDIR || r == -EPERM) {
        long d = SC(SYS_rmdir, path);
        if (d != -ENOTDIR) r = d;
    }
    return __ret(r);
}

char *getcwd(char *buf, size_t size)
{
    char tmp[PATH_MAX];
    if (buf && !size) {
        errno = EINVAL;
        return 0;
    }
    if (!buf) {
        if (SCE(SYS_getcwd, tmp, sizeof(tmp)) < 0) return 0;
        size_t need = strlen(tmp) + 1;
        if (size && need > size) {
            errno = ERANGE;
            return 0;
        }
        buf = malloc(size ? size : need);
        return buf ? memcpy(buf, tmp, need) : 0;
    }
    return SCE(SYS_getcwd, buf, size) < 0 ? 0 : buf;
}

int utimensat(int dirfd, const char *path, const struct timespec times[2], int flags)
{
    if (dirfd != AT_FDCWD && path[0] != '/') {
        errno = ENOTSUP;
        return -1;
    }
    return SCE(SYS_utimens, path, times, flags);
}
int utimes(const char *path, const struct timeval tv[2])
{
    struct timespec ts[2];
    for (int i = 0; tv && i < 2; i++)
        ts[i] = (struct timespec){ tv[i].tv_sec, tv[i].tv_usec * 1000 };
    return utimensat(AT_FDCWD, path, tv ? ts : 0, 0);
}
int utime(const char *path, const struct utimbuf *t)
{
    struct timespec ts[2];
    if (t) ts[0] = (struct timespec){ t->actime, 0 }, ts[1] = (struct timespec){ t->modtime, 0 };
    return utimensat(AT_FDCWD, path, t ? ts : 0, 0);
}

int statfs(const char *path, struct statfs *buf) { return SCE(SYS_statfs, path, buf); }
int fstatfs(int fd, struct statfs *buf) { return SCE(SYS_fstatfs, fd, buf); }
static int convert(int r, const struct statfs *in, struct statvfs *out)
{
    if (r < 0) return r;
    *out = (struct statvfs){
        .f_bsize = in->f_bsize, .f_frsize = in->f_bsize, .f_blocks = in->f_blocks,
        .f_bfree = in->f_bfree, .f_bavail = in->f_bavail, .f_files = in->f_files,
        .f_ffree = in->f_ffree, .f_favail = in->f_ffree, .f_fsid = in->f_fsid,
        .f_flag = in->f_flags & (MS_RDONLY | MS_NOSUID), .f_namemax = in->f_namelen,
    };
    return 0;
}
int statvfs(const char *restrict path, struct statvfs *restrict buf)
{
    struct statfs st;
    return convert(statfs(path, &st), &st, buf);
}
int fstatvfs(int fd, struct statvfs *buf)
{
    struct statfs st;
    return convert(fstatfs(fd, &st), &st, buf);
}
int mount(const char *source, const char *target, const char *fstype, unsigned long flags,
          const void *options)
{
    return SCE(SYS_mount, source, target, fstype, flags, options);
}
int umount(const char *target) { return SCE(SYS_umount, target, 0); }
int umount2(const char *target, int flags) { return SCE(SYS_umount, target, flags); }

/* Resolves symbolic links by hand: the kernel has no /proc to ask. */
char *realpath(const char *restrict path, char *restrict resolved)
{
    char out[PATH_MAX], rest[PATH_MAX], target[PATH_MAX], part[NAME_MAX + 1];
    size_t len = 0;
    int links = 0;
    if (!path || !*path) {
        errno = path ? ENOENT : EINVAL;
        return 0;
    }
    if (strlcpy(rest, path, sizeof(rest)) >= sizeof(rest)) goto too_long;
    if (path[0] != '/') {
        if (!getcwd(out, sizeof(out))) return 0;
        len = strlen(out);
        if (len == 1) len = 0;
    }
    char *p = rest;
    for (;;) {
        while (*p == '/') p++;
        if (!*p) break;
        size_t n = strcspn(p, "/");
        if (n > NAME_MAX) goto too_long;
        memcpy(part, p, n);
        part[n] = 0;
        p += n;
        if (!strcmp(part, ".")) {
            struct stat st;             /* "file/." must fail */
            out[len] = 0;
            if (stat(len ? out : "/", &st) < 0) return 0;
            if (!S_ISDIR(st.st_mode)) goto not_dir;
            continue;
        }
        if (!strcmp(part, "..")) {
            while (len && out[len - 1] != '/') len--;
            if (len) len--;
            continue;
        }
        size_t parent = len;
        if (len + 1 + n + 1 > sizeof(out)) goto too_long;
        out[len++] = '/';
        memcpy(out + len, part, n + 1);
        len += n;
        struct stat st;
        if (lstat(out, &st) < 0) return 0;
        if (S_ISLNK(st.st_mode)) {
            if (++links > 40) {
                errno = ELOOP;
                return 0;
            }
            ssize_t t = readlink(out, target, sizeof(target) - 1);
            if (t < 0) return 0;
            target[t] = 0;
            if (strlcat(target, p, sizeof(target)) >= sizeof(target)) goto too_long;
            strcpy(rest, target);
            p = rest;
            len = target[0] == '/' ? 0 : parent;
        } else if (*p && !S_ISDIR(st.st_mode)) {
            goto not_dir;
        }
    }
    if (!len) out[len++] = '/';
    out[len] = 0;
    return resolved ? memcpy(resolved, out, len + 1) : strdup(out);
too_long:
    errno = ENAMETOOLONG;
    return 0;
not_dir:
    errno = ENOTDIR;
    return 0;
}

/* --- Temporary names ----------------------------------------------------- */
static const char alphabet[] = "0123456789abcdefghijklmnopqrstuvwxyz";
/* Only lower case: images may be unpacked on case-insensitive hosts. */

static int fill_template(char *templ, size_t suffix, char **xs)
{
    size_t len = strlen(templ);
    if (len < 6 + suffix || memcmp(templ + len - suffix - 6, "XXXXXX", 6)) {
        errno = EINVAL;
        return -1;
    }
    *xs = templ + len - suffix - 6;
    return 0;
}
static void randomise(char *xs)
{
    uint32_t r = arc4random();
    for (int i = 0; i < 6; i++, r /= 36) xs[i] = alphabet[r % 36];
}

int mkostemps(char *templ, int suffix, int flags)
{
    char *xs;
    if (suffix < 0 || fill_template(templ, (size_t)suffix, &xs) < 0) return -1;
    for (int tries = 0; tries < 200; tries++) {
        randomise(xs);
        int fd = open(templ, (flags & ~O_ACCMODE) | O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0 || errno != EEXIST) {
            if (fd < 0) memcpy(xs, "XXXXXX", 6);
            return fd;
        }
    }
    memcpy(xs, "XXXXXX", 6);
    return -1;
}
int mkstemps(char *templ, int suffix) { return mkostemps(templ, suffix, 0); }
int mkostemp(char *templ, int flags) { return mkostemps(templ, 0, flags); }
int mkstemp(char *templ) { return mkostemps(templ, 0, 0); }

char *mkdtemp(char *templ)
{
    char *xs;
    if (fill_template(templ, 0, &xs) < 0) return 0;
    for (int tries = 0; tries < 200; tries++) {
        randomise(xs);
        if (!mkdir(templ, 0700)) return templ;
        if (errno != EEXIST) break;
    }
    memcpy(xs, "XXXXXX", 6);
    return 0;
}

char *mktemp(char *templ)
{
    char *xs;
    struct stat st;
    if (fill_template(templ, 0, &xs) < 0) {
        *templ = 0;
        return templ;
    }
    for (int tries = 0; tries < 200; tries++) {
        randomise(xs);
        if (lstat(templ, &st) < 0 && errno == ENOENT) return templ;
    }
    *templ = 0;
    return templ;
}

char *tmpnam(char *s)
{
    static char buf[L_tmpnam];
    if (!s) s = buf;
    strcpy(s, P_tmpdir "/tmp.XXXXXX");
    return *mktemp(s) ? s : 0;
}

/* --- POSIX shared memory: files in a directory every user may write ------- */
static int shm_path(const char *name, char out[64 + NAME_MAX])
{
    while (*name == '/') name++;
    if (!*name || strchr(name, '/') || strlen(name) > NAME_MAX || !strcmp(name, ".") ||
        !strcmp(name, "..")) {
        errno = EINVAL;
        return -1;
    }
    strcpy(out, "/Temporary/.shm/");
    strcat(out, name);
    return 0;
}
int shm_open(const char *name, int flags, mode_t mode)
{
    char path[64 + NAME_MAX];
    if (shm_path(name, path) < 0) return -1;
    if (flags & O_CREAT && !mkdir("/Temporary/.shm", 0700)) chmod("/Temporary/.shm", 01777);
    return open(path, flags | O_NOFOLLOW | O_CLOEXEC, mode);
}
int shm_unlink(const char *name)
{
    char path[64 + NAME_MAX];
    return shm_path(name, path) < 0 ? -1 : unlink(path);
}
