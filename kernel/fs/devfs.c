/* devfs: /dev.  One global tree of nodes that drivers fill at any time, even
 * before it is mounted; mounts only show it. */
#include "internal.h"

#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/string.h>

struct devnode {
    u32 refcount;               /* tree + vnodes */
    char *name;
    size_t len;
    struct devnode *parent;
    list_t children;            /* by ascending ino, which is the cookie */
    struct list_node sibling;
    u64 ino, rdev;
    u32 mode, uid, gid;
    s64 mtime;
    const struct file_ops *fops;
    void *priv;
};
static struct devnode root = {.refcount = 1, .name = "", .children = LIST_INIT(root.children),
                              .sibling = LIST_INIT(root.sibling), .ino = 1, .mode = S_IFDIR | 0755};
static u64 next_ino = 2;
static const struct vnode_ops devfs_ops;

static void node_put(struct devnode *n)
{
    if (--n->refcount) return;
    kfree(n->name);
    kfree(n);
}
static struct devnode *child(struct devnode *dir, const char *name, size_t len)
{
    struct devnode *n;
    list_for_each(n, &dir->children, sibling)
        if (n->len == len && !memcmp(n->name, name, len)) return n;
    return NULL;
}
static struct devnode *find(const char *path)
{
    struct devnode *n = &root;
    while (n && *path) {
        size_t len = 0;
        while (path[len] && path[len] != '/') len++;
        n = child(n, path, len);
        path += len + (path[len] == '/');
    }
    return n == &root ? NULL : n;
}
static struct devnode *find_rdev(struct devnode *dir, u64 rdev)
{
    struct devnode *n, *found;
    list_for_each(n, &dir->children, sibling) {
        if (S_ISDIR(n->mode) && (found = find_rdev(n, rdev))) return found;
        if (!S_ISDIR(n->mode) && n->rdev == rdev) return n;
    }
    return NULL;
}
/* Device nodes on other filesystems refer to drivers by number. */
const struct file_ops *devfs_find_rdev(u64 rdev, void **priv)
{
    struct devnode *n = find_rdev(&root, rdev);
    if (!n) return NULL;
    *priv = n->priv;
    return n->fops;
}

/* Forget cached "no such file" answers for a name that now exists. */
static bool is_stale_negative(struct dentry *d, void *arg)
{
    struct devnode *n = arg;
    struct vnode *dir = d->parent->vnode;
    return !d->vnode && dir->ops == &devfs_ops && dir->priv == n->parent &&
           d->len == n->len && !memcmp(d->name, n->name, n->len);
}
static bool shows_node(struct dentry *d, void *arg)
{
    return d->vnode && d->vnode->ops == &devfs_ops && d->vnode->priv == arg;
}
static int add(struct devnode *dir, const char *name, size_t len, u32 mode, struct devnode **out)
{
    if (!len || len > MINIOS_NAME_MAX || (name[0] == '.' && (len == 1 || (len == 2 && name[1] == '.'))))
        return -EINVAL;
    struct devnode *n = kzalloc(sizeof(*n));
    if (n) n->name = kmalloc(len + 1);
    if (!n || !n->name) {
        kfree(n);
        return -ENOMEM;
    }
    memcpy(n->name, name, len);
    n->name[len] = 0;
    n->len = len;
    n->refcount = 1;
    n->parent = dir;
    n->ino = next_ino++;
    n->mode = mode;
    n->mtime = dir->mtime = realtime_ns();
    list_init(&n->children);
    list_push_back(&dir->children, &n->sibling);
    d_drop_if(is_stale_negative, n);
    *out = n;
    return 0;
}

int devfs_register(const char *path, u32 mode, const struct file_ops *fops, void *priv)
{
    struct devnode *dir = &root, *n;
    if (!(mode & S_IFMT)) mode |= S_IFCHR;
    if (!S_ISCHR(mode) && !S_ISBLK(mode)) return -EINVAL;
    const char *name = path;
    for (;;) {
        size_t len = 0;
        while (name[len] && name[len] != '/') len++;
        n = child(dir, name, len);
        if (!name[len]) {
            if (n) return -EEXIST;
            int err = add(dir, name, len, mode, &n);
            if (err) return err;
            break;
        }
        if (n && !S_ISDIR(n->mode)) return -ENOTDIR;
        if (!n) {
            int err = add(dir, name, len, S_IFDIR | 0755, &n);
            if (err) return err;
        }
        dir = n;
        name += len + 1;
    }
    /* A number derived from the name is the same after every boot, so nodes
     * created with mknod on a disk stay valid. */
    n->rdev = crc32(0, path, strlen(path)) | 1;
    list_remove(&n->sibling);
    while (find_rdev(&root, n->rdev)) n->rdev += 2;
    list_push_back(&dir->children, &n->sibling);
    n->fops = fops;
    n->priv = priv;
    return 0;
}

struct owner {
    struct devnode *node;
    u32 uid, gid, mode;
};
static bool update_vnode(struct dentry *d, void *arg)
{
    struct owner *o = arg;
    if (shows_node(d, o->node)) {
        d->vnode->uid = o->uid;
        d->vnode->gid = o->gid;
        d->vnode->mode = o->mode;
    }
    return false;               /* keep the dentry */
}
int devfs_set_owner(const char *name, u32 uid, u32 gid, u32 mode)
{
    struct devnode *n = find(name);
    if (!n) return -ENOENT;
    n->uid = uid;
    n->gid = gid;
    n->mode = (n->mode & S_IFMT) | (mode & 07777);
    struct owner o = {n, uid, gid, n->mode};
    d_drop_if(update_vnode, &o);
    return 0;
}
void devfs_unregister(const char *name)
{
    struct devnode *n = find(name);
    if (!n || !list_empty(&n->children)) return;
    list_remove(&n->sibling);
    n->parent->mtime = realtime_ns();
    n->fops = NULL;
    d_drop_if(shows_node, n);
    node_put(n);
}

/* --- Vnodes ------------------------------------------------------------------------ */
static struct vnode *node_vnode(struct mount *mnt, struct devnode *n)
{
    bool is_new;
    struct vnode *vn = vnode_get_or_new(mnt, n->ino, &is_new);
    if (IS_ERR(vn)) return NULL;
    if (!is_new) return vn;
    vn->mode = n->mode;
    vn->nlink = S_ISDIR(n->mode) ? 2 : 1;
    vn->uid = n->uid;
    vn->gid = n->gid;
    vn->rdev = n->rdev;
    vn->atime = vn->mtime = vn->ctime = vn->btime = n->mtime;
    vn->ops = &devfs_ops;
    vn->fops = n->fops;
    vn->dev_priv = n->priv;
    vn->priv = n;
    n->refcount++;
    vnode_ready(vn);
    return vn;
}
static void devfs_evict(struct vnode *vn) { node_put(vn->priv); }
static int devfs_lookup(struct vnode *dir, const char *name, size_t len, struct vnode **out)
{
    struct devnode *n = child(dir->priv, name, len);
    if (!n) return -ENOENT;
    *out = node_vnode(dir->mnt, n);
    return *out ? 0 : -ENOMEM;
}
static int devfs_readdir(struct vnode *dir, u64 cookie, dir_emit_t emit, void *ctx)
{
    struct devnode *parent = dir->priv, *n;
    list_for_each(n, &parent->children, sibling)
        if (n->ino > cookie && !emit(ctx, n->name, n->len, n->ino, (u8)IFTODT(n->mode), n->ino))
            break;
    return 0;
}
static int devfs_setattr(struct vnode *vn, const struct vattr *attr)
{
    struct devnode *n = vn->priv;
    if (attr->mask & ATTR_MODE) n->mode = (n->mode & S_IFMT) | (attr->mode & 07777);
    if (attr->mask & ATTR_UID) n->uid = attr->uid;
    if (attr->mask & ATTR_GID) n->gid = attr->gid;
    if (attr->mask & ATTR_ATIME) vn->atime = attr->atime;
    if (attr->mask & ATTR_MTIME) vn->mtime = attr->mtime;
    vn->ctime = realtime_ns();
    struct owner o = {n, n->uid, n->gid, n->mode};
    d_drop_if(update_vnode, &o);        /* also in other mounts of devfs */
    vn->mode = n->mode;
    vn->uid = n->uid;
    vn->gid = n->gid;
    return 0;
}
static const struct vnode_ops devfs_ops = {
    .lookup = devfs_lookup,
    .readdir = devfs_readdir,
    .setattr = devfs_setattr,
    .evict = devfs_evict,
};
static int devfs_mount(struct mount *mnt, const char *options, struct vnode **out)
{
    if (*options) return -EINVAL;
    *out = node_vnode(mnt, &root);
    return *out ? 0 : -ENOMEM;
}
static struct fs_type devfs_type = {.name = "devfs", .mount = devfs_mount};
static int devfs_init(void) { return fs_register(&devfs_type); }
INITCALL_FS(devfs_init);
