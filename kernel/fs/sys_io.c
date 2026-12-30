/* System calls on descriptors: data is copied through kernel buffers. */
#include "internal.h"

#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/syscall.h>

/* --- User memory as a stream --------------------------------------------------- */
int uio_init(struct uio *u, const struct iovec *iov, size_t count)
{
    *u = (struct uio){.iov = iov, .count = count};
    for (size_t i = 0; i < count; i++) {
        if (iov[i].iov_len > (size_t)INTPTR_MAX - u->left) return -EINVAL;
        if (!access_ok(iov[i].iov_base, iov[i].iov_len)) return -EFAULT;
        u->left += iov[i].iov_len;
    }
    return 0;
}
int uio_from_user(struct uio *u, const struct iovec __user *uiov, size_t count,
                  struct iovec *fast, size_t nfast, struct iovec **to_free)
{
    *to_free = NULL;
    if (count > IOV_LIMIT) return -EINVAL;
    struct iovec *iov = fast;
    if (count > nfast) {
        iov = *to_free = kmalloc(count * sizeof(*iov));
        if (!iov) return -ENOMEM;
    }
    int err = copy_from_user(iov, uiov, count * sizeof(*iov));
    if (!err) err = uio_init(u, iov, count);
    if (err) {
        kfree(*to_free);
        *to_free = NULL;
    }
    return err;
}
static int uio_move(struct uio *u, void *buf, size_t n, bool to_user)
{
    char *p = buf;
    while (n) {
        while (u->offset == u->iov->iov_len) u->iov++, u->count--, u->offset = 0;
        size_t part = MIN(n, u->iov->iov_len - u->offset);
        char __user *at = (char *)u->iov->iov_base + u->offset;
        if (to_user ? copy_to_user(at, p, part) : copy_from_user(p, at, part)) return -EFAULT;
        u->offset += part;
        u->left -= part;
        p += part;
        n -= part;
    }
    return 0;
}
int uio_read(struct uio *u, void *buf, size_t n) { return uio_move(u, buf, n, false); }
int uio_write(struct uio *u, const void *buf, size_t n) { return uio_move(u, (void *)buf, n, true); }

char *path_from_user(const char __user *path)
{
    char *buf = kmalloc(MINIOS_PATH_MAX);
    if (!buf) return ERR_PTR(-ENOMEM);
    ssize_t n = strncpy_from_user(buf, path, MINIOS_PATH_MAX);
    if (n >= 0) return buf;
    kfree(buf);
    return ERR_PTR(n);
}

/* --- Read and write ---------------------------------------------------------------- */
/* A kernel buffer of up to *size bytes.  Under memory pressure a smaller one
 * does unless the operation needs all of it (one message). */
static void *io_buffer(size_t *size, void *small, bool exact)
{
    if (*size <= IO_STACK) return small;
    for (;;) {
        void *p = kmalloc(*size);
        if (p) return p;
        if (exact) return NULL;
        *size /= 2;
        if (*size <= IO_STACK) {
            *size = IO_STACK;
            return small;
        }
    }
}
static ssize_t do_read(struct file *f, struct uio *u, u64 *pos)
{
    u8 small[IO_STACK];
    if ((f->flags & O_ACCMODE) == O_WRONLY) return -EBADF;
    if (!f->ops->read) return -EINVAL;
    if (!u->left) return 0;
    /* Pipes, sockets and terminals: one operation returns what there is. */
    bool once = f->ops->nonseekable, message = socket_is_message(f);
    size_t size = MIN(u->left, (size_t)(message ? SOCK_MSG_MAX : IO_CHUNK));
    void *buf = io_buffer(&size, small, message);
    if (!buf) return -ENOMEM;
    ssize_t total = 0, r;
    do {
        size_t want = MIN(u->left, size);
        r = f->ops->read(f, buf, want, pos);
        if (r <= 0) break;
        if (uio_write(u, buf, (size_t)r)) {
            r = -EFAULT;
            break;
        }
        total += r;
        if ((size_t)r < want) break;
        cond_resched();
    } while (!once && u->left && !signal_pending(current));
    if (buf != small) kfree(buf);
    current_proc->read_bytes += (u64)total;
    return total ? total : r;
}
static ssize_t do_write(struct file *f, struct uio *u, u64 *pos)
{
    u8 small[IO_STACK];
    if ((f->flags & O_ACCMODE) == O_RDONLY) return -EBADF;
    if (!f->ops->write) return -EINVAL;
    if (!u->left) return 0;
    bool message = socket_is_message(f);
    if (message && u->left > SOCK_MSG_MAX) return -EMSGSIZE;
    size_t size = MIN(u->left, (size_t)(message ? SOCK_MSG_MAX : IO_CHUNK));
    /* Pipes promise atomic small writes, so those need one buffer too. */
    void *buf = io_buffer(&size, small, message || u->left <= PIPE_BUF);
    if (!buf) return -ENOMEM;
    ssize_t total = 0, r;
    do {
        size_t want = MIN(u->left, size);
        r = uio_read(u, buf, want);
        if (r) break;
        r = f->ops->write(f, buf, want, pos);
        if (r <= 0) break;
        total += r;
        if ((size_t)r < want) break;
        cond_resched();
    } while (u->left && !signal_pending(current));
    if (buf != small) kfree(buf);
    current_proc->write_bytes += (u64)total;
    return total ? total : r;
}
typedef ssize_t (*transfer_fn)(struct file *f, struct uio *u, u64 *pos);

static ssize_t transfer(int fd, struct uio *u, transfer_fn fn)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    ssize_t r;
    if (f->ops->nonseekable) {
        u64 pos = 0;
        r = fn(f, u, &pos);
    } else {
        mutex_lock(&f->pos_lock);
        r = fn(f, u, &f->pos);
        mutex_unlock(&f->pos_lock);
    }
    file_put(f);
    return r;
}
static ssize_t transfer_at(int fd, struct uio *u, u64 pos, transfer_fn fn)
{
    if (pos > INT64_MAX) return -EINVAL;
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    ssize_t r = f->ops->nonseekable ? -ESPIPE : fn(f, u, &pos);
    file_put(f);
    return r;
}
static struct iovec one_iov(void __user *buf, size_t n)
{
    return (struct iovec){buf, MIN(n, (size_t)0x7ffff000)};
}
SYSCALL3(read, int, fd, void __user *, buf, size_t, n)
{
    struct uio u;
    struct iovec iov = one_iov(buf, n);
    int err = uio_init(&u, &iov, 1);
    return err ? err : transfer(fd, &u, do_read);
}
SYSCALL3(write, int, fd, const void __user *, buf, size_t, n)
{
    struct uio u;
    struct iovec iov = one_iov((void *)buf, n);
    int err = uio_init(&u, &iov, 1);
    return err ? err : transfer(fd, &u, do_write);
}
SYSCALL5(pread, int, fd, void __user *, buf, size_t, n, u32, lo, u32, hi)
{
    struct uio u;
    struct iovec iov = one_iov(buf, n);
    int err = uio_init(&u, &iov, 1);
    return err ? err : transfer_at(fd, &u, make_u64(lo, hi), do_read);
}
SYSCALL5(pwrite, int, fd, const void __user *, buf, size_t, n, u32, lo, u32, hi)
{
    struct uio u;
    struct iovec iov = one_iov((void *)buf, n);
    int err = uio_init(&u, &iov, 1);
    return err ? err : transfer_at(fd, &u, make_u64(lo, hi), do_write);
}
static ssize_t vector_io(int fd, const struct iovec __user *uiov, size_t count, transfer_fn fn)
{
    struct iovec fast[8], *heap;
    struct uio u;
    ssize_t r = uio_from_user(&u, uiov, count, fast, ARRAY_SIZE(fast), &heap);
    if (r) return r;
    r = transfer(fd, &u, fn);
    kfree(heap);
    return r;
}
SYSCALL3(readv, int, fd, const struct iovec __user *, iov, size_t, n)
{
    return vector_io(fd, iov, n, do_read);
}
SYSCALL3(writev, int, fd, const struct iovec __user *, iov, size_t, n)
{
    return vector_io(fd, iov, n, do_write);
}

static s64 do_seek(struct file *f, s64 offset, int whence)
{
    s64 base;
    if (f->ops->nonseekable) return -ESPIPE;
    if (whence == SEEK_SET) base = 0;
    else if (whence == SEEK_CUR) base = (s64)f->pos;
    else if (whence == SEEK_END) base = f->vnode ? (s64)f->vnode->size : (s64)shm_size(f);
    else return -EINVAL;
    if (__builtin_add_overflow(base, offset, &base)) return -EOVERFLOW;
    if (base < 0) return -EINVAL;
    f->pos = (u64)base;
    return base;
}
s64 fd_seek(int fd, s64 offset, int whence)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    mutex_lock(&f->pos_lock);
    s64 pos = do_seek(f, offset, whence);
    mutex_unlock(&f->pos_lock);
    file_put(f);
    return pos;
}
SYSCALL5(lseek, int, fd, u32, lo, u32, hi, int, whence, int64_t __user *, result)
{
    s64 pos = fd_seek(fd, (s64)make_u64(lo, hi), whence);
    if (pos < 0) return (long)pos;
    return result ? put_user(pos, result) : 0;
}

/* --- Directories ------------------------------------------------------------------- */
struct dents {
    char *buf;
    size_t size, used;
    bool full;
};
static bool emit_dirent(void *ctx, const char *name, size_t len, u64 ino, u8 type, u64 next)
{
    struct dents *d = ctx;
    size_t need = ALIGN_UP(offsetof(struct kdirent, d_name) + len + 1, 8);
    if (need > d->size - d->used) {
        d->full = true;
        return false;
    }
    struct kdirent *e = (struct kdirent *)(d->buf + d->used);
    memset(e, 0, need);
    e->d_ino = ino;
    e->d_off = (s64)next;
    e->d_reclen = (u16)need;
    e->d_type = type;
    memcpy(e->d_name, name, len);
    d->used += need;
    return true;
}
SYSCALL3(getdents, int, fd, void __user *, ubuf, size_t, size)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    struct dents d = {.size = MIN(size, (size_t)32768)};
    long r = -ENOMEM;
    d.buf = kmalloc(d.size);
    if (d.buf) {
        mutex_lock(&f->pos_lock);
        u64 start = f->pos;
        r = vfs_readdir(f, emit_dirent, &d);
        if (d.used) r = (long)d.used;
        else if (!r && d.full) r = -EINVAL;     /* not even one entry fits */
        if (r > 0 && copy_to_user(ubuf, d.buf, d.used)) {
            f->pos = start;
            r = -EFAULT;
        }
        mutex_unlock(&f->pos_lock);
        kfree(d.buf);
    }
    file_put(f);
    return r;
}

/* --- Descriptors --------------------------------------------------------------------- */
SYSCALL1(close, int, fd) { return fd_close(fd); }

static long dup_from(int fd, int min, bool cloexec)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    int r = fd_install(current_proc->files, f, min, cloexec);
    if (r < 0) file_put(f);
    return r;
}
SYSCALL1(dup, int, fd) { return dup_from(fd, 0, false); }
SYSCALL3(dup3, int, from, int, to, u32, flags)
{
    if (flags & ~(u32)O_CLOEXEC) return -EINVAL;
    struct file *f = fd_get(from);
    if (!f) return -EBADF;
    int r = from == to ? -EINVAL : fd_install_at(current_proc->files, f, to, flags & O_CLOEXEC);
    if (r < 0) file_put(f);
    return r;
}
#define SETTABLE (O_APPEND | O_NONBLOCK | O_SYNC)
SYSCALL3(fcntl, int, fd, int, cmd, uintptr_t, arg)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    struct files *t = current_proc->files;
    long r = 0;
    switch (cmd) {
    case F_DUPFD: case F_DUPFD_CLOEXEC:
        r = dup_from(fd, arg < FILES_MAX ? (int)arg : -1, cmd == F_DUPFD_CLOEXEC);
        break;
    case F_GETFD: r = t->cloexec[fd] ? FD_CLOEXEC : 0; break;
    case F_SETFD: t->cloexec[fd] = arg & FD_CLOEXEC; break;
    case F_GETFL: r = (long)f->flags; break;
    case F_SETFL: f->flags = (f->flags & ~(u32)SETTABLE) | ((u32)arg & SETTABLE); break;
    default: r = -EINVAL;
    }
    file_put(f);
    return r;
}
SYSCALL3(ioctl, int, fd, u32, cmd, uintptr_t, arg)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    long r = f->ops->ioctl ? f->ops->ioctl(f, cmd, arg) : -ENOTTY;
    file_put(f);
    return r;
}
SYSCALL1(fsync, int, fd)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    long r = f->ops->fsync ? f->ops->fsync(f) : -EINVAL;
    file_put(f);
    return r;
}
SYSCALL2(flock, int, fd, int, op)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    long r = vfs_flock(f, op);
    file_put(f);
    return r;
}

/* --- Attributes through a descriptor ---------------------------------------------------- */
u64 anon_ino_next(void)
{
    static u64 next = 1;
    return next++;
}
void anon_stat(struct file *f, struct stat *st)
{
    memset(st, 0, sizeof(*st));
    st->st_nlink = 1;
    st->st_blksize = PAGE_SIZE;
    st->st_uid = current_proc->cred.euid;
    st->st_gid = current_proc->cred.egid;
    st->st_mode = 0600;
    if (f->ops == &pipe_ops) {
        st->st_mode |= S_IFIFO;
        st->st_ino = pipe_ino(f);
    } else if (f->ops == &shm_ops) {
        st->st_mode |= S_IFREG;
        st->st_ino = shm_ino(f);
        st->st_size = (s64)shm_size(f);
        st->st_blocks = (s64)(ALIGN_UP(shm_size(f), (u64)PAGE_SIZE) / 512);
    } else if ((st->st_ino = socket_ino(f))) {
        st->st_mode |= S_IFSOCK;
    }
}
int fd_stat(int fd, struct stat *st)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    if (f->vnode) vfs_stat(f->vnode, st);
    else anon_stat(f, st);
    file_put(f);
    return 0;
}
SYSCALL2(fstat, int, fd, struct stat __user *, ust)
{
    struct stat st;
    int r = fd_stat(fd, &st);
    return r ? r : copy_to_user(ust, &st, sizeof(st));
}
SYSCALL3(ftruncate, int, fd, u32, lo, u32, hi)
{
    u64 size = make_u64(lo, hi);
    if (size > INT64_MAX) return -EINVAL;
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    long r;
    if ((f->flags & O_ACCMODE) == O_RDONLY) r = -EINVAL;
    else if (f->ops == &shm_ops) r = shm_truncate(f, size);
    else r = f->path.dentry ? vfs_truncate(&f->path, f->vnode, size) : -EINVAL;
    file_put(f);
    return r;
}
SYSCALL2(fchmod, int, fd, u32, mode)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    long r = f->path.dentry ? vfs_chmod(&f->path, f->vnode, mode) : -EINVAL;
    file_put(f);
    return r;
}
SYSCALL3(fchown, int, fd, u32, uid, u32, gid)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    long r = f->path.dentry ? vfs_chown(&f->path, f->vnode, uid, gid) : -EINVAL;
    file_put(f);
    return r;
}
SYSCALL2(fstatfs, int, fd, struct statfs __user *, ufs)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    struct statfs fs;
    long r = f->path.dentry ? vfs_statfs(f->vnode, f->path.mnt->flags, &fs) : -EINVAL;
    file_put(f);
    return r ? r : copy_to_user(ufs, &fs, sizeof(fs));
}
SYSCALL1(fchdir, int, fd)
{
    struct file *f = fd_get(fd);
    if (!f) return -EBADF;
    long r = -ENOTDIR;
    if (f->path.dentry && S_ISDIR(f->vnode->mode) && !(r = vfs_permission(f->vnode, X_OK))) {
        struct path old = current_proc->cwd;
        current_proc->cwd = f->path;
        path_get(&current_proc->cwd);
        path_put(&old);
    }
    file_put(f);
    return r;
}
