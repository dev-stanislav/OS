/* Virtual filesystem.
 *
 *   path walk -> struct dentry (cached name, parent) -> struct vnode (object)
 *
 * Filesystem drivers implement vnode_ops on vnodes; dentries, mounts,
 * permissions, symlinks and ".." are handled entirely by the VFS.
 *
 * Locking: the VFS holds dir->lock around lookup/create/unlink/... and
 * vn->lock around read/write/truncate/setattr/fsync.  rename holds a global
 * rename mutex plus both directory locks.  Drivers therefore never lock
 * vnodes themselves; they protect their own per-mount state (bitmaps). */
#pragma once

#include <kernel/file.h>
#include <kernel/list.h>
#include <kernel/sync.h>
#include <kernel/types.h>
#include <minios/fs.h>

struct block_device;
struct vnode;
struct fs_type;

/* setattr mask */
#define ATTR_MODE 0x01
#define ATTR_UID 0x02
#define ATTR_GID 0x04
#define ATTR_ATIME 0x08
#define ATTR_MTIME 0x10
#define ATTR_SIZE 0x20

struct vattr {
    u32 mask;
    u32 mode;                   /* permission bits only */
    u32 uid, gid;
    u64 size;
    s64 atime, mtime;           /* unix ns */
};

/* readdir callback: return false to stop (buffer full).  `next` is the cookie
 * that continues AFTER this entry. */
typedef bool (*dir_emit_t)(void *ctx, const char *name, size_t len, u64 ino,
                           u8 dtype, u64 next);

/* Names are (pointer, length), not NUL terminated, never "." or "..".
 * New vnodes are returned with one reference owned by the caller. */
struct page;
struct vnode_ops {
    int (*lookup)(struct vnode *dir, const char *name, size_t len, struct vnode **out);
    int (*create)(struct vnode *dir, const char *name, size_t len, u32 mode,
                  u32 uid, u32 gid, u64 rdev, struct vnode **out);  /* any S_IF* but DIR/LNK */
    int (*mkdir)(struct vnode *dir, const char *name, size_t len, u32 mode,
                 u32 uid, u32 gid, struct vnode **out);
    int (*symlink)(struct vnode *dir, const char *name, size_t len,
                   const char *target, u32 uid, u32 gid, struct vnode **out);
    int (*link)(struct vnode *dir, const char *name, size_t len, struct vnode *vn);
    int (*unlink)(struct vnode *dir, const char *name, size_t len, struct vnode *vn);
    int (*rmdir)(struct vnode *dir, const char *name, size_t len, struct vnode *vn);
    /* target is the existing destination or NULL; replacing is atomic. */
    int (*rename)(struct vnode *odir, const char *oname, size_t olen, struct vnode *vn,
                  struct vnode *ndir, const char *nname, size_t nlen, struct vnode *target);
    int (*readdir)(struct vnode *dir, u64 cookie, dir_emit_t emit, void *ctx);
    ssize_t (*readlink)(struct vnode *vn, char *buf, size_t size);
    ssize_t (*read)(struct vnode *vn, void *buf, size_t n, u64 pos);
    ssize_t (*write)(struct vnode *vn, const void *buf, size_t n, u64 pos);
    int (*truncate)(struct vnode *vn, u64 size);
    /* A referenced, coherent page for MAP_SHARED. Called with vn->lock held. */
    int (*shared_page)(struct vnode *vn, u64 offset, struct page **page);
    int (*setattr)(struct vnode *vn, const struct vattr *attr);     /* not SIZE */
    int (*fsync)(struct vnode *vn);
    /* Last reference dropped: write back / free on-disk object when
     * nlink == 0, then release vn->priv.  The VFS frees the vnode. */
    void (*evict)(struct vnode *vn);
};

struct vnode {
    u32 refcount;
    struct mount *mnt;
    u64 ino;
    u32 mode;                   /* S_IF* | permissions */
    u32 nlink;
    u32 uid, gid;
    u64 size;
    u64 blocks;                 /* 512-byte units */
    u64 rdev;
    s64 atime, mtime, ctime, btime;     /* unix ns */
    const struct vnode_ops *ops;
    const struct file_ops *fops;        /* devices, FIFOs, sockets; else NULL */
    void *priv;                 /* filesystem data */
    void *dev_priv;             /* devfs: driver data passed to open */
    void *sock;                 /* bound AF_UNIX socket */
    struct mutex lock;
    list_t watches;             /* fs_watch */
    struct list_node hash_node;
};

struct dentry {
    u32 refcount;
    struct dentry *parent;      /* self for a root */
    struct vnode *vnode;        /* NULL = negative (name known absent) */
    struct mount *mounted;      /* filesystem mounted here */
    char *name;
    u32 len, hash;
    struct list_node hash_node, lru_node, sibling;
    list_t children;
};

struct mount {
    struct fs_type *type;
    struct block_device *bdev;
    u32 flags;                  /* MS_* */
    u32 id;                     /* st_dev */
    struct dentry *root;
    struct mount *parent;       /* where it is mounted */
    struct dentry *mountpoint;
    void *priv;
    char source[32];
    char label[32];
    struct list_node node;
};

struct fs_type {
    const char *name;           /* "mnfs", "tmpfs", "devfs", "fat", ... */
    bool needs_device;
    /* Fill mnt->priv/label and return the root vnode (with a reference). */
    int (*mount)(struct mount *mnt, const char *options, struct vnode **root);
    int (*unmount)(struct mount *mnt);  /* flush and free priv */
    int (*sync)(struct mount *mnt);
    int (*remount)(struct mount *mnt, u32 flags);
    int (*statfs)(struct mount *mnt, struct statfs *out);
    struct fs_type *next;
};
int fs_register(struct fs_type *type);

/* --- Services for filesystem drivers -------------------------------------- */
/* The in-memory vnode for (mnt, ino).  *is_new tells the driver to fill it
 * (mode, size, ops, priv...).  A new vnode is locked against concurrent
 * lookups until vnode_ready(); on failure call vnode_abort().  ERR_PTR when
 * out of memory. */
struct vnode *vnode_get_or_new(struct mount *mnt, u64 ino, bool *is_new);
void vnode_ready(struct vnode *vn);
void vnode_abort(struct vnode *vn);
void vnode_get(struct vnode *vn);
void vnode_put(struct vnode *vn);

/* --- Path operations (paths are kernel strings, relative to the cwd) ------- */
#define LOOKUP_FOLLOW 1         /* follow a final symlink */
#define LOOKUP_DIRECTORY 2      /* -ENOTDIR otherwise */
/* NULL base selects the caller's working directory. Absolute names always
 * start at the root. A non-NULL base must be a referenced directory. */
int path_lookup_at(const struct path *base, const char *path, u32 flags, struct path *out);
int vfs_unlink_at(const struct path *base, const char *path);
int vfs_rmdir_at(const struct path *base, const char *path);
int vfs_mkdir_at(const struct path *base, const char *path, u32 mode);
int vfs_rename_at(const struct path *src, const char *from, const struct path *dst, const char *to);
int path_lookup(const char *path, u32 flags, struct path *out);
/* Parent directory plus final component ("a/b/c" -> dir a/b, "c"). */
int path_lookup_parent(const char *path, struct path *dir, char *name, size_t size);
void path_get(const struct path *p);
void path_put(struct path *p);
/* Absolute path as seen from the root; returns buf or ERR_PTR. */
char *path_to_string(const struct path *p, char *buf, size_t size);

int vfs_permission(const struct vnode *vn, u32 want);   /* R_OK|W_OK|X_OK */
int vfs_stat(const struct vnode *vn, struct stat *out);
int vfs_mkdir(const char *path, u32 mode);
int vfs_mknod(const char *path, u32 mode, u64 rdev);
int vfs_symlink(const char *target, const char *path);
int vfs_unlink(const char *path);
int vfs_rmdir(const char *path);
int vfs_rename(const char *from, const char *to);
int vfs_mount(const char *source, const char *target, const char *fstype,
              u32 flags, const char *options);
int vfs_umount(const char *target, u32 flags);
void vfs_sync_all(void);
/* First mount: "/" (called once by kmain through the init ramdisk or root=).*/
int vfs_mount_root(const char *source, const char *fstype, u32 flags, const char *options);
struct mount *vfs_mount_next(struct mount *prev);       /* NULL = first */

/* Change notification hooks used by the VFS itself. */
void vfs_notify(struct vnode *vn, u32 mask, const char *name, size_t len);

/* --- devfs: /dev ------------------------------------------------------------ */
/* name may contain directories ("pts/0").  Usable before /dev is mounted. */
int devfs_register(const char *name, u32 mode, const struct file_ops *fops, void *priv);
int devfs_set_owner(const char *name, u32 uid, u32 gid, u32 mode);
void devfs_unregister(const char *name);

/* --- Init ramdisk (ustar) ----------------------------------------------------- */
/* Unpack an archive into the current root filesystem. */
int initrd_unpack(const void *data, size_t size);
