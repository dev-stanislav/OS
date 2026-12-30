/* Private to the VFS, pipes and local sockets: state that filesystem drivers
 * must not depend on lives in wrappers around the public structures.  Every
 * vnode and mount is allocated here, so the casts below are always valid. */
#pragma once

#include <kernel/file.h>
#include <kernel/process.h>
#include <kernel/vfs.h>

/* --- Vnodes (vnode.c) ----------------------------------------------------- */
struct pipe;
struct vnode_int {
    struct vnode v;
    bool filling;               /* between vnode_get_or_new and vnode_ready */
    bool evicting;              /* last reference dropped, driver cleans up */
    bool removed;               /* directory: rmdir succeeded */
    struct pipe *pipe;          /* open FIFO */
    list_t flocks;              /* struct flock holders */
    struct waitq flock_wait;
#ifdef __x86_64__
    struct record_lock *records;
#endif
    struct list_node reap_node;
};
static inline struct vnode_int *VI(const struct vnode *vn)
{
    return container_of(vn, struct vnode_int, v);
}
/* vnode_put() for callers that must not block: eviction runs in a worker. */
void vnode_put_later(struct vnode *vn);
void vnode_reap(void);
/* No vnode of `mnt` but its root is alive, not counting fs_watch references.
 * Waits for evictions that are still writing. */
bool vnode_mount_idle(struct mount *mnt);

/* --- Dentries (dcache.c) --------------------------------------------------- */
u32 name_hash(const char *name, size_t len);
struct dentry *d_alloc(struct dentry *parent, const char *name, size_t len);
struct dentry *d_alloc_root(struct vnode *vn);          /* consumes vn */
void d_add(struct dentry *d, struct vnode *vn);         /* hash; consumes vn */
struct dentry *d_find(struct dentry *parent, const char *name, size_t len);
struct dentry *dget(struct dentry *d);
void dput(struct dentry *d);
void d_drop(struct dentry *d);                          /* forget the name */
void d_move(struct dentry *d, struct dentry *parent, char *name, size_t len);
bool d_is_dropped(const struct dentry *d);
void d_drop_if(bool (*match)(struct dentry *d, void *arg), void *arg);
void d_prune_mount(struct mount *mnt);
size_t dcache_count(void), dcache_unused(void);
size_t dcache_shrink(size_t want_pages);

/* --- Mounts (mount.c) ------------------------------------------------------- */
struct mount_int {
    struct mount m;
    u32 refs;                   /* struct path users */
    u32 writers;                /* files open for writing, running changes */
};
static inline struct mount_int *MI(const struct mount *mnt)
{
    return container_of(mnt, struct mount_int, m);
}
static inline bool mount_is_bind(const struct mount *mnt)
{
    return mnt->root->vnode->mnt != mnt;
}
extern struct path vfs_root;
struct mount *mount_at(struct mount *mnt, struct dentry *d);    /* or NULL */
/* The mount of the path and the filesystem itself must both be writable. */
int mnt_want_write(const struct path *p);
void mnt_drop_write(const struct path *p);
int vfs_statfs(struct vnode *vn, u32 mnt_flags, struct statfs *out);

/* --- Path walk (namei.c) ----------------------------------------------------- */
enum last_type { LAST_NORM, LAST_DOT, LAST_DOTDOT, LAST_ROOT };
enum follow { FOLLOW, NOFOLLOW, NEVER };        /* NEVER: not even with "link/" */
struct walk {
    struct path dir;            /* directory holding the last component */
    struct path child;          /* result; its dentry may be negative */
    const struct cred *cred;
    const char *rest;           /* what is left to walk */
    char *buf;                  /* backing store of `rest` after a symlink */
    const char *name;
    size_t len;
    enum last_type type;
    bool slash;                 /* trailing slash: must be a directory */
    unsigned links;
};
int walk_at(struct walk *w, const struct path *base, const char *path,
            enum follow follow, const struct cred *cred);
int walk_path(struct walk *w, const char *path, enum follow follow, const struct cred *cred);
void walk_end(struct walk *w);
int lookup_locked(struct dentry *dir, const char *name, size_t len, struct dentry **out);
int cred_permission(const struct vnode *vn, u32 want, const struct cred *cred);
int vfs_create_in(struct path *dir, struct dentry *d, u32 mode, u64 rdev);
int vfs_mknod_vnode(const char *path, u32 mode, u64 rdev, struct vnode **out);
int vfs_link(const char *from, const char *to);
int vfs_setattr(const struct path *p, struct vnode *vn, struct vattr *attr);
int vfs_chmod(const struct path *p, struct vnode *vn, u32 mode);
int vfs_chown(const struct path *p, struct vnode *vn, u32 uid, u32 gid);
int vfs_truncate(const struct path *p, struct vnode *vn, u64 size);
ssize_t vfs_readlink(struct vnode *vn, char *buf, size_t size);
bool dir_is_empty(struct vnode *dir);

/* --- Open files --------------------------------------------------------------- */
void flock_release(struct file *f);
#ifdef __x86_64__
void record_close(struct files *owner, struct vnode *vn);
#endif
int vfs_flock(struct file *f, int op);
void notify_dentry(struct dentry *d, u32 mask);         /* object and parent */
void watch_detach_mount(struct mount *mnt);
u32 watch_refs(const struct vnode *vn);
int vfs_readdir(struct file *f, dir_emit_t emit, void *ctx);
void anon_stat(struct file *f, struct stat *st);        /* files without vnode */

/* --- User copies: one or many buffers as a stream ------------------------------ */
#define IOV_LIMIT 1024
#define IO_CHUNK 65536u         /* most bytes in one kernel buffer */
#define IO_STACK 256u           /* transfers this small avoid kmalloc */
struct uio {
    const struct iovec *iov;    /* kernel copy; bases are user addresses */
    size_t count, offset;       /* offset into iov[0] */
    size_t left;
};
int uio_init(struct uio *u, const struct iovec *iov, size_t count);
int uio_from_user(struct uio *u, const struct iovec __user *iov, size_t count,
                  struct iovec *fast, size_t nfast, struct iovec **to_free);
int uio_read(struct uio *u, void *buf, size_t n);       /* user -> buf */
int uio_write(struct uio *u, const void *buf, size_t n);        /* buf -> user */
char *path_from_user(const char __user *path);          /* kfree, or ERR_PTR */

/* --- devfs ---------------------------------------------------------------------- */
const struct file_ops *devfs_find_rdev(u64 rdev, void **priv);

/* --- Pipes, shared memory (kernel/ipc) --------------------------------------------- */
#define PIPE_SIZE 65536u
#define PIPE_BUF 4096u          /* writes up to this size are atomic */
extern const struct file_ops pipe_ops, fifo_ops, shm_ops;
int pipe_create(struct file *out[2], u32 flags);
void pipe_free(struct pipe *p);
int shm_truncate(struct file *f, u64 size);
u64 shm_size(struct file *f);
struct file *socket_open(int family, int type, int protocol);    /* or ERR_PTR */
/* A socket whose reads and writes are whole messages (not a byte stream). */
bool socket_is_message(struct file *f);
#define SOCK_MSG_MAX (128u * 1024)      /* largest message the socket layer takes */
/* st_ino for files without a vnode, so that no two look the same. */
u64 anon_ino_next(void);
u64 pipe_ino(struct file *f), shm_ino(struct file *f), socket_ino(struct file *f);
