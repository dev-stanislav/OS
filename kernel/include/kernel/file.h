/* Open files, descriptor tables and polling. */
#pragma once

#include <kernel/list.h>
#include <kernel/sync.h>
#include <kernel/types.h>
#include <minios/fs.h>

struct vnode;
struct dentry;
struct mount;
struct vmspace;
struct file;
struct poll_table;

struct path {
    struct mount *mnt;
    struct dentry *dentry;
};

/* Buffers given to read/write are KERNEL memory; the system call layer copies
 * to and from user space in chunks.  Only ioctl sees raw user values.
 *  - read returns 0 at end of file; -EAGAIN if O_NONBLOCK and it would block;
 *    blocking operations sleep interruptibly and return -EINTR.
 *  - `pos` points at the file position (or pread/pwrite offset). */
struct file_ops {
    int (*open)(struct vnode *vn, struct file *f);      /* may replace priv */
    void (*release)(struct file *f);                    /* last reference */
    ssize_t (*read)(struct file *f, void *buf, size_t n, u64 *pos);
    ssize_t (*write)(struct file *f, const void *buf, size_t n, u64 *pos);
    long (*ioctl)(struct file *f, u32 cmd, uintptr_t arg);
    /* Report readiness (POLL*), registering with poll_wait() first. */
    u32 (*poll)(struct file *f, struct poll_table *pt);
    /* Call one of vm_map_*(); NULL = default (regular files only). */
    int (*mmap)(struct file *f, struct vmspace *vm, vaddr_t *addr, size_t len,
                u32 prot, u32 flags, u64 offset);
    int (*fsync)(struct file *f);
    bool nonseekable;                                   /* lseek -> ESPIPE */
};

struct file {
    u32 refcount;
    u32 flags;                  /* O_ACCMODE | O_APPEND | O_NONBLOCK ... */
    u64 pos;
    const struct file_ops *ops;
    struct path path;           /* dentry == NULL for pipes, sockets, shm */
    struct vnode *vnode;        /* may be NULL */
    void *priv;
    struct mutex pos_lock;
#ifdef __x86_64__
    struct epoll_item *watches; /* weak, removed before file_ops.release */
#endif
};

/* Create an anonymous open file (refcount 1), or ERR_PTR. */
struct file *file_alloc(const struct file_ops *ops, void *priv, u32 flags);
void file_get(struct file *f);
void file_put(struct file *f);

/* In-kernel file access (exec, module loading, journaling tools). */
struct file *file_open_at(const struct path *base, const char *path, u32 flags, u32 mode);
struct file *file_open(const char *path, u32 flags, u32 mode);
ssize_t file_read_at(struct file *f, void *kbuf, size_t n, u64 pos);
ssize_t file_write_at(struct file *f, const void *kbuf, size_t n, u64 pos);

/* --- Descriptor tables ---------------------------------------------------- */
#define FILES_MAX 1024
struct files {
    u32 refcount;
    u32 capacity;               /* grows up to FILES_MAX */
    struct file **slots;
    u8 *cloexec;                /* one byte per slot */
};
struct files *files_create(void);
struct files *files_clone(struct files *src);           /* fork */
void files_put(struct files *files);
void files_close_on_exec(struct files *files);
u32 files_count(struct files *files);
/* Lowest free descriptor >= min; consumes the reference on success. */
int fd_install(struct files *files, struct file *f, int min, bool cloexec);
int fd_install_at(struct files *files, struct file *f, int fd, bool cloexec);
struct file *fd_get(int fd);    /* current process; +1 reference or NULL */
int fd_close(int fd);
s64 fd_seek(int fd, s64 offset, int whence);
int fd_stat(int fd, struct stat *st);
int poll_subscribe(struct file *f, int (*attach)(void *, struct waitq *), void *context);
long poll_user(struct pollfd __user *ufds, unsigned n, u64 timeout);

/* --- Polling --------------------------------------------------------------- */
/* Registers the polling thread on `q`; does nothing when pt is NULL. */
void poll_wait(struct file *f, struct waitq *q, struct poll_table *pt);
static inline u32 file_poll(struct file *f, struct poll_table *pt)
{
    return f->ops->poll ? f->ops->poll(f, pt) : (POLLIN | POLLOUT);
}
