/* Open files: life cycle, opening by path, access to regular files. */
#include "internal.h"

#include <kernel/log.h>
#ifdef __x86_64__
#include <kernel/linux64.h>
#endif
#include <kernel/string.h>

#define OPEN_KEEP (O_ACCMODE | O_APPEND | O_NONBLOCK | O_SYNC)

static bool counts_as_writer(const struct file *f)
{
    return f->path.dentry && (f->flags & O_ACCMODE) != O_RDONLY && S_ISREG(f->vnode->mode);
}

struct file *file_alloc(const struct file_ops *ops, void *priv, u32 flags)
{
    struct file *f = kzalloc(sizeof(*f));
    if (!f) return ERR_PTR(-ENOMEM);
    f->refcount = 1;
    f->ops = ops;
    f->priv = priv;
    f->flags = flags;
    mutex_init(&f->pos_lock);
    return f;
}
void file_get(struct file *f) { f->refcount++; }
void file_put(struct file *f)
{
    if (!f) return;
    ASSERT(f->refcount > 0);
    if (--f->refcount) return;
#ifdef __x86_64__
    if (f->watches) linux64_unwatch(f);
#endif
    if (f->ops->release) f->ops->release(f);
    if (f->vnode) flock_release(f);
    if (counts_as_writer(f)) mnt_drop_write(&f->path);
    path_put(&f->path);
    vnode_put(f->vnode);
    kfree(f);
}

/* --- Regular files and directories ------------------------------------------- */
static ssize_t vnode_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    struct vnode *vn = f->vnode;
    if (S_ISDIR(vn->mode)) return -EISDIR;
    if (!vn->ops->read) return -EINVAL;
    mutex_lock(&vn->lock);
    ssize_t r = vn->ops->read(vn, buf, n, *pos);
    mutex_unlock(&vn->lock);
    if (r > 0) *pos += (u64)r;
    return r;
}
static ssize_t vnode_write(struct file *f, const void *buf, size_t n, u64 *pos)
{
    struct vnode *vn = f->vnode;
    if (!vn->ops->write) return -EINVAL;
    if (!n) return 0;
    mutex_lock(&vn->lock);
    u64 at = f->flags & O_APPEND ? vn->size : *pos;
    ssize_t r = -EFBIG;
    if (at < INT64_MAX) r = vn->ops->write(vn, buf, MIN((u64)n, INT64_MAX - at), at);
    if (r > 0) {
        *pos = at + (u64)r;
        /* A modified program must not keep running with its owner's rights. */
        if ((vn->mode & (S_ISUID | S_ISGID)) && !capable() && vn->ops->setattr) {
            struct vattr attr = {.mask = ATTR_MODE, .mode = vn->mode & 01777};
            vn->ops->setattr(vn, &attr);
        }
        if ((f->flags & O_SYNC) && vn->ops->fsync) {
            int err = vn->ops->fsync(vn);
            if (err) r = err;
        }
    }
    mutex_unlock(&vn->lock);
    if (r > 0) notify_dentry(f->path.dentry, FSW_MODIFY);
    return r;
}
static int vnode_fsync(struct file *f)
{
    struct vnode *vn = f->vnode;
    if (!vn->ops->fsync) return 0;
    mutex_lock(&vn->lock);
    int err = vn->ops->fsync(vn);
    mutex_unlock(&vn->lock);
    return err;
}
static const struct file_ops vnode_file_ops = {
    .read = vnode_read,
    .write = vnode_write,
    .fsync = vnode_fsync,
};

/* Positions 0 and 1 are "." and ".."; the driver's cookies follow. */
struct readdir_ctx {
    struct file *f;
    dir_emit_t emit;
    void *ctx;
    bool stopped;
};
static bool readdir_emit(void *opaque, const char *name, size_t len, u64 ino, u8 type, u64 next)
{
    struct readdir_ctx *c = opaque;
    if (len == 0 || len > MINIOS_NAME_MAX || memchr(name, '/', len)) return true;
    if (!c->emit(c->ctx, name, len, ino, type, next + 2)) {
        c->stopped = true;
        return false;
    }
    c->f->pos = next + 2;
    return true;
}
static u64 parent_ino(const struct path *p)
{
    struct path at = *p;
    while (at.dentry == at.mnt->root && at.mnt->parent)
        at = (struct path){at.mnt->parent, at.mnt->mountpoint};
    return at.dentry->parent->vnode->ino;
}
int vfs_readdir(struct file *f, dir_emit_t emit, void *ctx)
{
    struct vnode *vn = f->vnode;
    struct readdir_ctx c = {f, emit, ctx, false};
    if (!vn || !S_ISDIR(vn->mode) || !vn->ops->readdir) return -ENOTDIR;
    int err = 0;
    mutex_lock(&vn->lock);
    if (VI(vn)->removed) goto out;
    if (f->pos == 0) {
        if (!emit(ctx, ".", 1, vn->ino, DT_DIR, 1)) goto out;
        f->pos = 1;
    }
    if (f->pos == 1) {
        if (!emit(ctx, "..", 2, parent_ino(&f->path), DT_DIR, 2)) goto out;
        f->pos = 2;
    }
    err = vn->ops->readdir(vn, f->pos - 2, readdir_emit, &c);
out:
    mutex_unlock(&vn->lock);
    return err;
}

/* --- Opening ---------------------------------------------------------------------- */
static struct file *open_path(struct path *p, u32 flags, bool created)
{
    struct vnode *vn = p->dentry->vnode;
    u32 mode = vn->mode, acc = flags & O_ACCMODE;
    bool writing = acc != O_RDONLY, truncate = (flags & O_TRUNC) && S_ISREG(mode);
    void *priv = NULL;
    const struct file_ops *ops = &vnode_file_ops;

    if (S_ISLNK(mode)) return ERR_PTR(-ELOOP);
    if ((flags & O_DIRECTORY) && !S_ISDIR(mode)) return ERR_PTR(-ENOTDIR);
    if (S_ISDIR(mode) && (writing || (flags & (O_TRUNC | O_CREAT)))) return ERR_PTR(-EISDIR);
    if (!created) {
        u32 want = (acc != O_WRONLY ? R_OK : 0) | (writing || truncate ? W_OK : 0);
        int err = vfs_permission(vn, want);
        if (err) return ERR_PTR(err);
    }
    if (S_ISSOCK(mode)) return ERR_PTR(-ENXIO);
    if (S_ISCHR(mode) || S_ISBLK(mode)) {
        if ((p->mnt->flags | vn->mnt->flags) & MS_NODEV) return ERR_PTR(-EACCES);
        ops = vn->fops;
        priv = vn->dev_priv;
        if (!ops) ops = devfs_find_rdev(vn->rdev, &priv);
        if (!ops) return ERR_PTR(-ENXIO);
    } else if (S_ISFIFO(mode)) {
        ops = &fifo_ops;
    }

    struct file *f = file_alloc(ops, priv, flags & (OPEN_KEEP | O_NOCTTY));
    if (IS_ERR(f)) return f;
    int err = 0;
    if (S_ISREG(mode) && writing && (err = mnt_want_write(p))) {
        kfree(f);
        return ERR_PTR(err);
    }
    f->path = *p;
    path_get(&f->path);
    f->vnode = vn;
    vnode_get(vn);
    if (ops->open && (err = ops->open(vn, f))) {
        f->ops = &vnode_file_ops;       /* nothing for the driver to release */
        file_put(f);
        return ERR_PTR(err);
    }
    f->flags &= OPEN_KEEP;
    if (truncate && !created && vn->size && (err = vfs_truncate(p, vn, 0))) {
        file_put(f);
        return ERR_PTR(err);
    }
    return f;
}

/* Creates the missing last component.  1 = somebody else was faster. */
static int create_last(struct walk *w, u32 mode)
{
    struct path *dir = &w->dir;
    struct dentry *d;
    int ro = mnt_want_write(dir);
    if (ro) return ro;
    mutex_lock(&dir->dentry->vnode->lock);
    int err = lookup_locked(dir->dentry, w->name, w->len, &d);
    if (!err) {
        if (d->vnode) err = 1;
        else err = vfs_create_in(dir, d, S_IFREG | (mode & 07777 & ~current_proc->umask), 0);
        if (!err) {
            struct path made = {dir->mnt, d};
            path_get(&made);
            path_put(&w->child);
            w->child = made;
        }
        dput(d);
    }
    mutex_unlock(&dir->dentry->vnode->lock);
    mnt_drop_write(dir);
    return err;
}

struct file *file_open(const char *path, u32 flags, u32 mode)
{
    return file_open_at(NULL, path, flags, mode);
}
struct file *file_open_at(const struct path *base, const char *path, u32 flags, u32 mode)
{
    struct walk w;
    bool excl = (flags & O_CREAT) && (flags & O_EXCL);
    if ((flags & O_ACCMODE) == O_ACCMODE) return ERR_PTR(-EINVAL);
    if ((flags & O_CREAT) && (flags & O_DIRECTORY)) return ERR_PTR(-EINVAL);
    for (int attempt = 0; attempt < 8; attempt++) {
        enum follow follow = excl ? NEVER : flags & O_NOFOLLOW ? NOFOLLOW : FOLLOW;
        int err = walk_at(&w, base, path, follow, &current_proc->cred);
        if (err) return ERR_PTR(err);
        struct file *f;
        bool created = false;
        if (!w.child.dentry->vnode) {
            if (!(flags & O_CREAT)) err = -ENOENT;
            else if (w.slash) err = -EISDIR;
            else err = create_last(&w, mode);
            created = !err;
        } else if (excl) {
            err = -EEXIST;
        }
        if (err <= 0) {
            f = err ? ERR_PTR(err) : open_path(&w.child, flags, created);
            walk_end(&w);
            return f;
        }
        walk_end(&w);
    }
    return ERR_PTR(-EBUSY);
}

ssize_t file_read_at(struct file *f, void *kbuf, size_t n, u64 pos)
{
    return f->ops->read ? f->ops->read(f, kbuf, n, &pos) : -EINVAL;
}
ssize_t file_write_at(struct file *f, const void *kbuf, size_t n, u64 pos)
{
    return f->ops->write ? f->ops->write(f, kbuf, n, &pos) : -EINVAL;
}
