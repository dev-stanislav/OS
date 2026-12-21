/* System calls that take path names. */
#include "internal.h"

#include <kernel/string.h>
#include <kernel/syscall.h>

SYSCALL3(open, const char __user *, upath, u32, flags, u32, mode)
{
    char *path = path_from_user(upath);
    if (IS_ERR(path)) return PTR_ERR(path);
    struct file *f = file_open(path, flags, mode);
    kfree(path);
    if (IS_ERR(f)) return PTR_ERR(f);
    int fd = fd_install(current_proc->files, f, 0, flags & O_CLOEXEC);
    if (fd < 0) file_put(f);
    return fd;
}

/* Runs fn(path, arg) with a kernel copy of the user's path. */
typedef int (*path_fn)(const char *path, u32 a, u64 b);
static long with_path(const char __user *upath, path_fn fn, u32 a, u64 b)
{
    char *path = path_from_user(upath);
    if (IS_ERR(path)) return PTR_ERR(path);
    int r = fn(path, a, b);
    kfree(path);
    return r;
}
static long with_two(const char __user *ua, const char __user *ub,
                     int (*fn)(const char *, const char *))
{
    char *a = path_from_user(ua);
    if (IS_ERR(a)) return PTR_ERR(a);
    char *b = path_from_user(ub);
    int r = IS_ERR(b) ? (int)PTR_ERR(b) : fn(a, b);
    if (!IS_ERR(b)) kfree(b);
    kfree(a);
    return r;
}
static int do_mkdir(const char *path, u32 mode, u64 b) { return vfs_mkdir(path, mode); }
static int do_rmdir(const char *path, u32 a, u64 b) { return vfs_rmdir(path); }
static int do_unlink(const char *path, u32 a, u64 b) { return vfs_unlink(path); }
SYSCALL2(mkdir, const char __user *, path, u32, mode) { return with_path(path, do_mkdir, mode, 0); }
SYSCALL1(rmdir, const char __user *, path) { return with_path(path, do_rmdir, 0, 0); }
SYSCALL1(unlink, const char __user *, path) { return with_path(path, do_unlink, 0, 0); }
/* rdev fits a register: devfs hands out 32-bit device numbers. */
SYSCALL3(mknod, const char __user *, path, u32, mode, uintptr_t, rdev)
{
    return with_path(path, vfs_mknod, mode, rdev);
}
SYSCALL2(rename, const char __user *, from, const char __user *, to)
{
    return with_two(from, to, vfs_rename);
}
SYSCALL2(link, const char __user *, from, const char __user *, to)
{
    return with_two(from, to, vfs_link);
}
SYSCALL2(symlink, const char __user *, target, const char __user *, path)
{
    return with_two(target, path, vfs_symlink);
}

/* --- Attributes ------------------------------------------------------------------ */
static long stat_path(const char __user *upath, struct stat __user *ust, u32 flags)
{
    struct path p;
    struct stat st;
    char *path = path_from_user(upath);
    if (IS_ERR(path)) return PTR_ERR(path);
    int err = path_lookup(path, flags, &p);
    kfree(path);
    if (err) return err;
    vfs_stat(p.dentry->vnode, &st);
    path_put(&p);
    return copy_to_user(ust, &st, sizeof(st));
}
SYSCALL2(stat, const char __user *, path, struct stat __user *, st)
{
    return stat_path(path, st, LOOKUP_FOLLOW);
}
SYSCALL2(lstat, const char __user *, path, struct stat __user *, st)
{
    return stat_path(path, st, 0);
}
static int do_chmod(const char *path, u32 mode, u64 b)
{
    struct path p;
    int err = path_lookup(path, LOOKUP_FOLLOW, &p);
    if (err) return err;
    err = vfs_chmod(&p, p.dentry->vnode, mode);
    path_put(&p);
    return err;
}
static int do_chown(const char *path, u32 flags, u64 ids)
{
    struct path p;
    int err = path_lookup(path, flags, &p);
    if (err) return err;
    err = vfs_chown(&p, p.dentry->vnode, (u32)ids, (u32)(ids >> 32));
    path_put(&p);
    return err;
}
SYSCALL2(chmod, const char __user *, path, u32, mode) { return with_path(path, do_chmod, mode, 0); }
SYSCALL3(chown, const char __user *, path, u32, uid, u32, gid)
{
    return with_path(path, do_chown, LOOKUP_FOLLOW, make_u64(uid, gid));
}
SYSCALL3(lchown, const char __user *, path, u32, uid, u32, gid)
{
    return with_path(path, do_chown, 0, make_u64(uid, gid));
}
static int do_truncate(const char *path, u32 a, u64 size)
{
    struct path p;
    int err = path_lookup(path, LOOKUP_FOLLOW, &p);
    if (err) return err;
    err = S_ISDIR(p.dentry->vnode->mode) ? -EISDIR : vfs_permission(p.dentry->vnode, W_OK);
    if (!err) err = vfs_truncate(&p, p.dentry->vnode, size);
    path_put(&p);
    return err;
}
SYSCALL3(truncate, const char __user *, path, u32, lo, u32, hi)
{
    u64 size = make_u64(lo, hi);
    return size > INT64_MAX ? -EINVAL : with_path(path, do_truncate, 0, size);
}

static int set_times(const struct path *p, const struct timespec ts[2])
{
    const struct cred *c = &current_proc->cred;
    struct vnode *vn = p->dentry->vnode;
    struct vattr attr = {0};
    s64 now = realtime_ns(), *field[2] = {&attr.atime, &attr.mtime};
    bool only_now = true;
    for (int i = 0; i < 2; i++) {
        if (ts[i].tv_nsec == UTIME_OMIT) {
            only_now = false;
            continue;
        }
        attr.mask |= i ? ATTR_MTIME : ATTR_ATIME;
        if (ts[i].tv_nsec == UTIME_NOW) {
            *field[i] = now;
            continue;
        }
        only_now = false;
        if (ts[i].tv_nsec < 0 || ts[i].tv_nsec >= (s64)NSEC_PER_SEC) return -EINVAL;
        if (ts[i].tv_sec > INT64_MAX / (s64)NSEC_PER_SEC - 1 ||
            ts[i].tv_sec < INT64_MIN / (s64)NSEC_PER_SEC + 1)
            return -EINVAL;
        *field[i] = timespec_to_ns(&ts[i]);
    }
    if (!attr.mask) return 0;
    /* Anyone who may write can "touch"; only the owner invents times. */
    if (!cred_is_root(c) && c->euid != vn->uid) {
        int err = only_now ? vfs_permission(vn, W_OK) : -EPERM;
        if (err) return err;
    }
    return vfs_setattr(p, vn, &attr);
}
SYSCALL3(utimens, const char __user *, upath, const struct timespec __user *, uts, u32, flags)
{
    struct timespec ts[2] = {{0, UTIME_NOW}, {0, UTIME_NOW}};
    struct path p;
    if (flags & ~(u32)AT_SYMLINK_NOFOLLOW) return -EINVAL;
    if (uts && copy_from_user(ts, uts, sizeof(ts))) return -EFAULT;
    char *path = path_from_user(upath);
    if (IS_ERR(path)) return PTR_ERR(path);
    int err = path_lookup(path, flags & AT_SYMLINK_NOFOLLOW ? 0 : LOOKUP_FOLLOW, &p);
    kfree(path);
    if (err) return err;
    err = set_times(&p, ts);
    path_put(&p);
    return err;
}

SYSCALL3(readlink, const char __user *, upath, char __user *, ubuf, size_t, size)
{
    struct path p;
    if (!size) return -EINVAL;
    char *path = path_from_user(upath);         /* reused for the result */
    if (IS_ERR(path)) return PTR_ERR(path);
    long r = path_lookup(path, 0, &p);
    if (!r) {
        r = vfs_readlink(p.dentry->vnode, path, MIN(size, (size_t)MINIOS_PATH_MAX));
        path_put(&p);
        if (r > 0 && copy_to_user(ubuf, path, (size_t)r)) r = -EFAULT;
    }
    kfree(path);
    return r;
}

/* access(2) asks on behalf of the REAL user (for set-uid programs). */
static int do_access(const char *path, u32 mode, u64 b)
{
    struct cred real = current_proc->cred;
    struct walk w;
    real.euid = real.uid;
    real.egid = real.gid;
    int err = walk_path(&w, path, FOLLOW, &real);
    if (err) return err;
    struct vnode *vn = w.child.dentry->vnode;
    if (!vn) err = -ENOENT;
    else if (mode) err = cred_permission(vn, mode, &real);
    if (!err && (mode & W_OK) && (w.child.mnt->flags & MS_RDONLY) &&
        (S_ISREG(vn->mode) || S_ISDIR(vn->mode)))
        err = -EROFS;
    if (!err && (mode & X_OK) && S_ISREG(vn->mode) && (w.child.mnt->flags & MS_NOEXEC))
        err = -EACCES;
    walk_end(&w);
    return err;
}
SYSCALL2(access, const char __user *, path, u32, mode)
{
    return mode & ~7u ? -EINVAL : with_path(path, do_access, mode, 0);
}

/* --- Working directory --------------------------------------------------------------- */
static int do_chdir(const char *path, u32 a, u64 b)
{
    struct path p;
    int err = path_lookup(path, LOOKUP_FOLLOW | LOOKUP_DIRECTORY, &p);
    if (err) return err;
    err = vfs_permission(p.dentry->vnode, X_OK);
    if (!err) {
        struct path old = current_proc->cwd;
        current_proc->cwd = p;
        p = old;
    }
    path_put(&p);
    return err;
}
SYSCALL1(chdir, const char __user *, path) { return with_path(path, do_chdir, 0, 0); }
/* Returns the bytes stored, including the NUL. */
SYSCALL2(getcwd, char __user *, ubuf, size_t, size)
{
    char *buf = kmalloc(MINIOS_PATH_MAX);
    if (!buf) return -ENOMEM;
    char *path = path_to_string(current_proc->cwd.dentry ? &current_proc->cwd : &vfs_root,
                                buf, MINIOS_PATH_MAX);
    long r;
    if (IS_ERR(path)) r = PTR_ERR(path);
    else {
        size_t n = strlen(path) + 1;
        r = n > size ? -ERANGE : copy_to_user(ubuf, path, n) ? -EFAULT : (long)n;
    }
    kfree(buf);
    return r;
}

/* --- Filesystems ------------------------------------------------------------------------ */
SYSCALL0(sync)
{
    vfs_sync_all();
    return 0;
}
SYSCALL5(mount, const char __user *, usource, const char __user *, utarget,
         const char __user *, utype, u32, flags, const char __user *, udata)
{
    const char __user *user[4] = {usource, utarget, utype, udata};
    char *text[4] = {NULL};
    long r = 0;
    if (!capable()) return -EPERM;
    for (int i = 0; i < 4 && !r; i++) {
        if (!user[i]) continue;
        text[i] = path_from_user(user[i]);
        if (!IS_ERR(text[i])) continue;
        r = PTR_ERR(text[i]);
        text[i] = NULL;
    }
    if (!r) r = text[1] ? vfs_mount(text[0], text[1], text[2], flags, text[3]) : -EFAULT;
    for (int i = 0; i < 4; i++) kfree(text[i]);
    return r;
}
static int do_umount(const char *path, u32 flags, u64 b) { return vfs_umount(path, flags); }
SYSCALL2(umount, const char __user *, path, u32, flags)
{
    return capable() ? with_path(path, do_umount, flags, 0) : -EPERM;
}
SYSCALL2(statfs, const char __user *, upath, struct statfs __user *, ufs)
{
    struct path p;
    struct statfs fs;
    char *path = path_from_user(upath);
    if (IS_ERR(path)) return PTR_ERR(path);
    int err = path_lookup(path, LOOKUP_FOLLOW, &p);
    kfree(path);
    if (err) return err;
    err = vfs_statfs(p.dentry->vnode, p.mnt->flags, &fs);
    path_put(&p);
    return err ? err : copy_to_user(ufs, &fs, sizeof(fs));
}
