/* Filesystem types and the mount tree. */
#define LOG_CHANNEL "vfs"
#include "internal.h"

#include <kernel/blk.h>
#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>

#define MS_SUPPORTED (MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC)

struct path vfs_root;
static struct fs_type *fs_types;
static list_t mounts = LIST_INIT(mounts);
static struct mutex mount_lock = MUTEX_INIT(mount_lock);        /* tree changes */
static u32 next_id = 1;

int fs_register(struct fs_type *type)
{
    for (struct fs_type *t = fs_types; t; t = t->next)
        if (!strcmp(t->name, type->name)) return -EEXIST;
    type->next = fs_types;
    fs_types = type;
    return 0;
}
struct mount *vfs_mount_next(struct mount *prev)
{
    struct list_node *n = prev ? prev->node.next : mounts.next;
    return n == &mounts ? NULL : list_entry(n, struct mount, node);
}
struct mount *mount_at(struct mount *mnt, struct dentry *d)
{
    struct mount *m;
    if (!d->mounted) return NULL;
    /* Through a bind mount the same dentry is visible below several mounts. */
    list_for_each(m, &mounts, node)
        if (m->mountpoint == d && m->parent == mnt) return m;
    return NULL;
}

void path_get(const struct path *p)
{
    if (!p->dentry) return;
    MI(p->mnt)->refs++;
    dget(p->dentry);
}
void path_put(struct path *p)
{
    if (!p->dentry) return;
    /* dput() may sleep; the count must cover it or umount could overtake. */
    struct mount *mnt = p->mnt;
    struct dentry *d = p->dentry;
    p->mnt = NULL;
    p->dentry = NULL;
    dput(d);
    MI(mnt)->refs--;
}

static struct mount *fs_of(const struct path *p) { return p->dentry->vnode->mnt; }
int mnt_want_write(const struct path *p)
{
    if ((p->mnt->flags | fs_of(p)->flags) & MS_RDONLY) return -EROFS;
    MI(p->mnt)->writers++;
    MI(fs_of(p))->writers++;
    return 0;
}
void mnt_drop_write(const struct path *p)
{
    MI(p->mnt)->writers--;
    MI(fs_of(p))->writers--;
}

/* --- Attach and detach ------------------------------------------------------ */
static struct mount *mount_alloc(const char *source, u32 flags)
{
    struct mount_int *mi = kzalloc(sizeof(*mi));
    if (!mi) return NULL;
    mi->m.flags = flags & MS_SUPPORTED;
    mi->m.id = next_id++;
    strlcpy(mi->m.source, source && *source ? source : "none", sizeof(mi->m.source));
    list_init(&mi->m.node);
    return &mi->m;
}
/* `at` is consumed; NULL for the root filesystem. */
static void attach(struct mount *mnt, struct path *at)
{
    if (at) {
        mnt->parent = at->mnt;
        mnt->mountpoint = at->dentry;
        at->dentry->mounted = mnt;
        at->dentry = NULL;
    }
    list_push_back(&mounts, &mnt->node);
}
static void detach(struct mount *mnt)
{
    struct path at = {mnt->parent, mnt->mountpoint};
    struct mount *m;
    list_remove(&mnt->node);
    if (!at.dentry) return;     /* the root filesystem */
    mnt->mountpoint->mounted = NULL;
    list_for_each(m, &mounts, node)
        if (m->mountpoint == at.dentry) at.dentry->mounted = m;
    path_put(&at);
}

static int new_mount(const char *source, const char *fstype, u32 flags,
                     const char *options, struct mount **out)
{
    struct fs_type *type = fs_types;
    struct block_device *bdev = NULL;
    struct vnode *root = NULL;
    while (type && strcmp(type->name, fstype ? fstype : "")) type = type->next;
    if (!type) return -ENODEV;
    if (type->needs_device) {
        bdev = source ? blk_find(source) : NULL;
        if (!bdev) return -ENOENT;
        struct mount *m;
        list_for_each(m, &mounts, node)
            if (m->bdev == bdev) return -EBUSY;
    }
    struct mount *mnt = mount_alloc(source, flags);
    if (!mnt) return -ENOMEM;
    mnt->type = type;
    mnt->bdev = bdev;
    int err = type->mount(mnt, options ? options : "", &root);
    if (err) {
        kfree(MI(mnt));
        return err;
    }
    mnt->root = d_alloc_root(root);
    if (!mnt->root) {
        vnode_put(root);
        if (type->unmount) type->unmount(mnt);
        kfree(MI(mnt));
        return -ENOMEM;
    }
    if (bdev) bdev->open_count++;
    *out = mnt;
    return 0;
}

int vfs_mount_root(const char *source, const char *fstype, u32 flags, const char *options)
{
    struct mount *mnt;
    mutex_lock(&mount_lock);
    int err = vfs_root.dentry ? -EBUSY : new_mount(source, fstype, flags, options, &mnt);
    if (!err) {
        attach(mnt, NULL);
        vfs_root = (struct path){mnt, mnt->root};
        path_get(&vfs_root);
        if (!current_proc->cwd.dentry) {
            current_proc->cwd = vfs_root;
            path_get(&current_proc->cwd);
        }
        kinfo("root filesystem: %s on %s%s", fstype, mnt->source,
              mnt->flags & MS_RDONLY ? " (read-only)" : "");
    }
    mutex_unlock(&mount_lock);
    return err;
}

static int bind_mount(const char *source, u32 flags, struct path *at)
{
    struct path from;
    int err = path_lookup(source ? source : "", LOOKUP_FOLLOW, &from);
    if (err) return err;
    struct mount *mnt = NULL;
    if (S_ISDIR(from.dentry->vnode->mode) != S_ISDIR(at->dentry->vnode->mode)) err = -ENOTDIR;
    else if (!(mnt = mount_alloc(source, flags))) err = -ENOMEM;
    if (!err) {
        /* Restrictions of the source mount cannot be shed by binding it. */
        mnt->flags |= from.mnt->flags & MS_SUPPORTED;
        mnt->type = from.mnt->type;
        mnt->root = dget(from.dentry);
        strlcpy(mnt->label, from.mnt->label, sizeof(mnt->label));
        attach(mnt, at);
    }
    path_put(&from);
    return err;
}

static int remount(struct path *at, u32 flags)
{
    struct mount *mnt = at->mnt;
    if (at->dentry != mnt->root) return -EINVAL;
    flags &= MS_SUPPORTED;
    if ((flags & MS_RDONLY) && !(mnt->flags & MS_RDONLY)) {
        if (MI(mnt)->writers) return -EBUSY;
        if (!mount_is_bind(mnt) && mnt->type->sync) {
            u32 old = mnt->flags;
            mnt->flags |= MS_RDONLY;            /* no new writers meanwhile */
            int err = mnt->type->sync(mnt);
            mnt->flags = old;
            if (err) return err;
        }
    }
    if (!mount_is_bind(mnt) && mnt->type->remount) {
        int err = mnt->type->remount(mnt, flags);
        if (err) return err;
    }
    mnt->flags = flags;
    return 0;
}

int vfs_mount(const char *source, const char *target, const char *fstype,
              u32 flags, const char *options)
{
    struct path at;
    struct mount *mnt;
    if (flags & ~(MS_SUPPORTED | MS_REMOUNT | MS_BIND)) return -EINVAL;
    mutex_lock(&mount_lock);
    int err = path_lookup(target, LOOKUP_FOLLOW, &at);
    if (err) goto out;
    if (flags & MS_REMOUNT) {
        err = remount(&at, flags);
    } else if (flags & MS_BIND) {
        err = bind_mount(source, flags, &at);
    } else if (!S_ISDIR(at.dentry->vnode->mode)) {
        err = -ENOTDIR;
    } else if (!(err = new_mount(source, fstype, flags, options, &mnt))) {
        attach(mnt, &at);
        kinfo("mounted %s (%s) on %s", mnt->source, fstype, target);
    }
    path_put(&at);
out:
    mutex_unlock(&mount_lock);
    return err;
}

/* Drops caches of the mount and reports whether nothing else uses it. */
static bool settle(struct mount *mnt)
{
    for (int attempt = 0; attempt < 3; attempt++) {
        if (MI(mnt)->refs) return false;
        if (mount_is_bind(mnt)) return true;
        d_prune_mount(mnt);
        vnode_reap();
        if (vnode_mount_idle(mnt) && !MI(mnt)->refs && mnt->root->refcount == 1) return true;
    }
    return false;
}
/* The kernel itself may give the root filesystem up again while it is looking
 * for the right volume (root=auto): nobody but its own working directory and
 * vfs_root use it then. */
static bool settle_root(struct mount *mnt)
{
    struct path root = {mnt, mnt->root}, *cwd = &current_proc->cwd;
    bool had_cwd = cwd->dentry == mnt->root;
    bool alone = mounts.next == &mnt->node && mounts.prev == &mnt->node;
    if (current_proc != &kernel_process || !alone) return false;
    if (had_cwd) path_put(cwd);
    path_put(&vfs_root);        /* clears it as well */
    if (settle(mnt)) return true;
    path_get(&root);
    vfs_root = root;
    if (had_cwd) {
        path_get(&root);
        *cwd = root;
    }
    return false;
}
int vfs_umount(const char *target, u32 flags)
{
    struct path at;
    if (flags) return -EINVAL;
    mutex_lock(&mount_lock);
    int err = path_lookup(target, LOOKUP_FOLLOW, &at);
    if (err) goto out;
    struct mount *mnt = at.mnt;
    bool is_root = at.dentry == mnt->root;
    path_put(&at);
    if (!is_root) err = -EINVAL;
    else if (!(mnt->parent ? settle(mnt) : settle_root(mnt))) err = -EBUSY;
    if (err) goto out;

    /* No sleeping between settle() and detach(): the mount is really idle. */
    bool bind = mount_is_bind(mnt);
    detach(mnt);
    if (!bind) {
        watch_detach_mount(mnt);
        if (mnt->type->sync) err = mnt->type->sync(mnt);
    }
    dput(mnt->root);
    if (!bind) {
        int err2 = mnt->type->unmount ? mnt->type->unmount(mnt) : 0;
        if (!err) err = err2;
        if (mnt->bdev) mnt->bdev->open_count--;
        if (err) kerr("%s: errors while unmounting: %d", mnt->source, err);
    }
    kfree(MI(mnt));
out:
    mutex_unlock(&mount_lock);
    return err;
}

void vfs_sync_all(void)
{
    struct mount *m;
    mutex_lock(&mount_lock);
    list_for_each(m, &mounts, node)
        if (!mount_is_bind(m) && m->type->sync) {
            int err = m->type->sync(m);
            if (err) kerr("%s: sync failed: %d", m->source, err);
        }
    mutex_unlock(&mount_lock);
}

/* --- Statistics ---------------------------------------------------------------- */
int vfs_statfs(struct vnode *vn, u32 mnt_flags, struct statfs *out)
{
    struct mount *mnt = vn->mnt;
    memset(out, 0, sizeof(*out));
    out->f_bsize = PAGE_SIZE;
    out->f_namelen = MINIOS_NAME_MAX;
    int err = mnt->type->statfs ? mnt->type->statfs(mnt, out) : 0;
    strlcpy(out->f_fstype, mnt->type->name, sizeof(out->f_fstype));
    strlcpy(out->f_label, mnt->label, sizeof(out->f_label));
    out->f_flags = mnt->flags | mnt_flags;
    out->f_fsid = mnt->id;
    return err;
}
static ssize_t mounts_info(void *buf, size_t size, uintptr_t arg)
{
    struct si_mount *rec = buf;
    size_t need = 0;
    struct mount *m;
    mutex_lock(&mount_lock);
    list_for_each(m, &mounts, node) {
        struct statfs fs;
        char *path = NULL;
        need += sizeof(*rec);
        if (need > size) continue;
        memset(rec, 0, sizeof(*rec));
        strlcpy(rec->source, m->source, sizeof(rec->source));
        struct path root = {m, m->root};
        char *text = kmalloc(MINIOS_PATH_MAX);
        if (text) path = path_to_string(&root, text, MINIOS_PATH_MAX);
        strlcpy(rec->target, path && !IS_ERR(path) ? path : "?", sizeof(rec->target));
        kfree(text);
        if (!vfs_statfs(m->root->vnode, m->flags, &fs)) {
            rec->block_size = fs.f_bsize;
            rec->blocks = fs.f_blocks;
            rec->blocks_free = fs.f_bfree;
            rec->files = fs.f_files;
            rec->files_free = fs.f_ffree;
        }
        strlcpy(rec->fstype, fs.f_fstype, sizeof(rec->fstype));
        strlcpy(rec->label, fs.f_label, sizeof(rec->label));
        rec->flags = fs.f_flags;
        rec++;
    }
    mutex_unlock(&mount_lock);
    return (ssize_t)need;
}
static int mount_init(void) { return sysinfo_register(SYSINFO_MOUNTS, mounts_info); }
INITCALL_FS(mount_init);
