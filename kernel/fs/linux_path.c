/* Directory-relative Linux operations hold the actual directory, including
 * across renames. Never change another thread's current working directory. */
#ifdef __x86_64__
#include "internal.h"

#include <kernel/linux64.h>
#include <kernel/mm.h>
#include <kernel/string.h>

#define AT_EMPTY_PATH 0x1000
#define AT_REMOVEDIR 0x200
#define O_LARGEFILE 0x8000

struct linux_stat {
    u64 dev, ino, nlink;
    u32 mode, uid, gid, pad;
    u64 rdev;
    s64 size, blksize, blocks;
    struct timespec atim, mtim, ctim;
    s64 reserved[3];
};
_Static_assert(sizeof(struct linux_stat) == 144, "x86-64 struct stat");

static int copy_stat(const struct stat *s, void __user *dst)
{
    struct linux_stat result = {
        .dev = s->st_dev, .ino = s->st_ino, .nlink = s->st_nlink,
        .mode = s->st_mode, .uid = s->st_uid, .gid = s->st_gid,
        .rdev = s->st_rdev, .size = s->st_size, .blksize = s->st_blksize,
        .blocks = s->st_blocks, .atim = s->st_atim, .mtim = s->st_mtim, .ctim = s->st_ctim,
    };
    return copy_to_user(dst, &result, sizeof(result)) ? -EFAULT : 0;
}

struct at_name {
    struct file *dir;
    const struct path *base;
    char *path;
};

static int resolve(struct at_name *n, int fd, uintptr_t name)
{
    *n = (struct at_name){.path = path_from_user((const char *)name)};
    if (IS_ERR(n->path)) return PTR_ERR(n->path);
    if (fd != LINUX_AT_FDCWD && n->path[0] && n->path[0] != '/') {
        n->dir = fd_get(fd);
        if (!n->dir || !n->dir->path.dentry || !S_ISDIR(n->dir->vnode->mode)) {
            int r = n->dir ? -ENOTDIR : -EBADF;
            file_put(n->dir);
            kfree(n->path);
            return r;
        }
        n->base = &n->dir->path;
    }
    return 0;
}

static void release(struct at_name *n)
{
    file_put(n->dir);
    kfree(n->path);
}

static int stat_at(struct at_name *n, int fd, void __user *dst, unsigned flags)
{
    if (flags & ~(AT_EMPTY_PATH | AT_SYMLINK_NOFOLLOW | 0x800u)) return -EINVAL;
    struct stat st;
    int r;
    if (!n || !*n->path) {
        if (!(flags & AT_EMPTY_PATH)) return -ENOENT;
        if (fd != LINUX_AT_FDCWD) {
            r = fd_stat(fd, &st);
            return r ? r : copy_stat(&st, dst);
        }
    }
    struct path p;
    r = path_lookup_at(n ? n->base : NULL, n && *n->path ? n->path : ".",
                       flags & AT_SYMLINK_NOFOLLOW ? 0 : LOOKUP_FOLLOW, &p);
    if (r) return r;
    r = vfs_stat(p.dentry->vnode, &st);
    path_put(&p);
    return r ? r : copy_stat(&st, dst);
}

static long read_link(struct at_name *n, void __user *dst, size_t size, const char *exe)
{
    if (!size) return -EINVAL;
    if (!strcmp(n->path, "/proc/self/exe")) {
        if (!*exe) return -ENOENT;
        size = MIN(strlen(exe), size);
        return copy_to_user(dst, exe, size) ? -EFAULT : (long)size;
    }
    struct path p;
    int r = path_lookup_at(n->base, n->path, 0, &p);
    if (r) return r;
    ssize_t len = vfs_readlink(p.dentry->vnode, n->path, MIN(size, (size_t)MINIOS_PATH_MAX));
    path_put(&p);
    return len > 0 && copy_to_user(dst, n->path, (size_t)len) ? -EFAULT : len;
}

static int open_at(struct at_name *n, u32 flags, u32 mode)
{
    struct file *f = file_open_at(n->base, n->path, flags & ~(u32)O_LARGEFILE, mode);
    if (IS_ERR(f)) return PTR_ERR(f);
    int fd = fd_install(current_proc->files, f, 0, flags & O_CLOEXEC);
    if (fd < 0) file_put(f);
    return fd;
}

long linux64_at(unsigned op, int fd, uintptr_t name, uintptr_t c, uintptr_t d, const char *exe)
{
    if (op == 262 && !name && (d & AT_EMPTY_PATH)) return stat_at(NULL, fd, (void *)c, d);
    struct at_name n, to;
    long r = resolve(&n, fd, name);
    if (r) return r;
    switch (op) {
    case 257: r = open_at(&n, c, d); break;
    case 258: r = vfs_mkdir_at(n.base, n.path, c); break;
    case 262: r = stat_at(&n, fd, (void *)c, d); break;
    case 263:
        if (c == AT_REMOVEDIR) r = vfs_rmdir_at(n.base, n.path);
        else r = c ? -EINVAL : vfs_unlink_at(n.base, n.path);
        break;
    case 264:
        r = resolve(&to, c, d);
        if (!r) {
            r = vfs_rename_at(n.base, n.path, to.base, to.path);
            release(&to);
        }
        break;
    case 267: r = read_link(&n, (void *)c, d, exe); break;
    default: r = -ENOSYS;
    }
    release(&n);
    return r;
}
#endif
