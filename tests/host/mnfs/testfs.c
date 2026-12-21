#include "../kshim.h"
#include "testfs.h"

#include <kernel/ktest.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>
#include <kernel/time.h>

u32 t_seed = 12345;
u32 t_random(void)
{
    t_seed = t_seed * 1664525u + 1013904223u;
    return t_seed >> 7 ^ t_seed << 13;
}

/* --- Parts of the kernel that the drivers do not test ------------------------------------ */
int devfs_register(const char *name, u32 mode, const struct file_ops *fops, void *priv) { return 0; }
void devfs_unregister(const char *name) {}
int sysinfo_register(int what, sysinfo_fn fn) { return 0; }
int fs_register(struct fs_type *type) { return 0; }

/* --- Disk ----------------------------------------------------------------------------------- */
static int disk_read(struct block_device *bd, u64 lba, u32 count, void *buf)
{
    struct disk *d = bd->priv;
    if (d->bad_lba - lba < count) return -EIO;
    memcpy(buf, d->data + lba * 512, count * 512ul);
    schedule();                         /* other threads run during I/O */
    return 0;
}
static struct disk_event *add_event(struct disk *d)
{
    if (d->event_count == d->event_capacity) {
        d->event_capacity = d->event_capacity * 2 + 256;
        struct disk_event *v = host_malloc(d->event_capacity * sizeof(*v), 16);
        memcpy(v, d->events, d->event_count * sizeof(*v));
        host_free(d->events);
        d->events = v;
    }
    return &d->events[d->event_count++];
}
static int disk_write(struct block_device *bd, u64 lba, u32 count, const void *buf)
{
    struct disk *d = bd->priv;
    if (d->fail_after && --d->fail_after == 0) d->failing = true;
    if (d->failing) return -EIO;
    ASSERT(lba * 512 + count * 512ul <= d->size);
    memcpy(d->data + lba * 512, buf, count * 512ul);
    if (d->recording) {
        struct disk_event *e = add_event(d);
        *e = (struct disk_event){(u32)lba, count, host_malloc(count * 512ul, 16)};
        memcpy(e->data, buf, count * 512ul);
    }
    schedule();
    return 0;
}
static int disk_flush(struct block_device *bd)
{
    struct disk *d = bd->priv;
    if (d->failing) return -EIO;
    if (d->recording) *add_event(d) = (struct disk_event){0};
    return 0;
}
static const struct block_ops disk_ops = {disk_read, disk_write, disk_flush};

void disk_reset_events(struct disk *d)
{
    for (u32 i = 0; i < d->event_count; i++) host_free(d->events[i].data);
    d->event_count = 0;
}
void disk_record(struct disk *d)
{
    disk_reset_events(d);
    d->recording = true;
}
struct disk *disk_open(int slot, const void *image, size_t size)
{
    static struct disk disks[4];
    struct disk *d = &disks[slot];
    if (!d->bd.ops) {
        snprintf(d->bd.name, sizeof(d->bd.name), "tst%c", 'a' + slot);
        d->bd.driver = "test";
        d->bd.sector_size = 512;
        d->bd.ops = &disk_ops;
        d->bd.priv = d;
        ASSERT(!blk_register(&d->bd));
    }
    binvalidate(&d->bd);
    disk_reset_events(d);
    if (d->size != size) {
        host_free(d->data);
        d->data = host_malloc(size, 4096);
        d->size = size;
        d->bd.sectors = size / 512;
    }
    memcpy(d->data, image, size);
    d->recording = d->failing = false;
    d->fail_after = 0;
    d->bad_lba = UINT64_MAX;
    d->bd.flags = 0;
    return d;
}

/* --- Vnodes -------------------------------------------------------------------------------------- */
struct tvnode {
    struct vnode vn;                    /* first */
    bool ready, evicting;
};
static list_t vnodes = LIST_INIT(vnodes);
u32 live_vnodes;

struct vnode *vnode_get_or_new(struct mount *mnt, u64 ino, bool *is_new)
{
    struct vnode *vn;
again:
    list_for_each(vn, &vnodes, hash_node) {
        if (vn->mnt != mnt || vn->ino != ino) continue;
        struct tvnode *t = (struct tvnode *)vn;
        if (!t->ready || t->evicting) {
            thread_sleep_ns(NSEC_PER_MSEC);     /* the vnode may disappear */
            goto again;
        }
        vn->refcount++;
        *is_new = false;
        return vn;
    }
    struct tvnode *t = kzalloc(sizeof(*t));
    if (!t) return NULL;
    t->vn.refcount = 1;
    t->vn.mnt = mnt;
    t->vn.ino = ino;
    mutex_init(&t->vn.lock);
    list_init(&t->vn.watches);
    list_push_back(&vnodes, &t->vn.hash_node);
    live_vnodes++;
    *is_new = true;
    return &t->vn;
}
void vnode_ready(struct vnode *vn)
{
    ((struct tvnode *)vn)->ready = true;
}
static void vnode_free(struct vnode *vn)
{
    list_remove(&vn->hash_node);
    live_vnodes--;
    kfree(vn);
}
void vnode_abort(struct vnode *vn)
{
    ASSERT(!vn->priv);
    vnode_free(vn);
}
void vnode_get(struct vnode *vn) { vn->refcount++; }
void vnode_put(struct vnode *vn)
{
    ASSERT(vn->refcount > 0);
    if (--vn->refcount) return;
    ((struct tvnode *)vn)->evicting = true;     /* lookups wait for the end */
    vn->ops->evict(vn);
    ASSERT(!vn->priv);
    vnode_free(vn);
}

/* --- Mounting -------------------------------------------------------------------------------------- */
static struct dentry roots[4];
struct mount *t_mount(struct fs_type *type, struct disk *d, u32 flags, int *error)
{
    struct mount *mnt = kzalloc(sizeof(*mnt));
    struct vnode *root = NULL;
    *error = -ENOMEM;
    if (!mnt) return NULL;
    mnt->type = type;
    mnt->bdev = &d->bd;
    mnt->flags = flags;
    u32 before = live_vnodes;
    *error = type->mount(mnt, NULL, &root);
    if (*error) {
        ASSERT(live_vnodes == before);
        kfree(mnt);
        return NULL;
    }
    struct dentry *dentry = NULL;
    for (unsigned i = 0; i < ARRAY_SIZE(roots); i++)
        if (!roots[i].vnode) dentry = &roots[i];
    ASSERT(dentry && S_ISDIR(root->mode));
    dentry->vnode = root;
    mnt->root = dentry;
    d->bd.open_count++;
    return mnt;
}
int t_umount(struct mount *mnt)
{
    vnode_put(mnt->root->vnode);
    mnt->root->vnode = NULL;
    mnt->bdev->open_count--;
    int error = mnt->type->unmount(mnt);
    ASSERT(!mnt->priv);
    kfree(mnt);
    return error;
}

/* --- Paths ------------------------------------------------------------------------------------------- */
static int lookup_in(struct vnode *dir, const char *name, size_t len, struct vnode **out)
{
    if (!S_ISDIR(dir->mode)) return -ENOTDIR;
    mutex_lock(&dir->lock);
    int error = dir->ops->lookup(dir, name, len, out);
    mutex_unlock(&dir->lock);
    return error;
}
/* The directory of the last component; *name points into path. */
static int parent_of(struct mount *mnt, const char *path, struct vnode **dir, const char **name)
{
    struct vnode *vn = mnt->root->vnode;
    vnode_get(vn);
    while (*path == '/') path++;
    for (const char *slash; (slash = strchr(path, '/')); path = slash + 1) {
        struct vnode *next;
        int error = lookup_in(vn, path, (size_t)(slash - path), &next);
        vnode_put(vn);
        if (error) return error;
        vn = next;
    }
    *dir = vn;
    *name = path;
    if (S_ISDIR(vn->mode)) return 0;
    vnode_put(vn);
    return -ENOTDIR;
}
int t_lookup(struct mount *mnt, const char *path, struct vnode **out)
{
    struct vnode *dir;
    const char *name;
    int error = parent_of(mnt, path, &dir, &name);
    if (error) return error;
    if (!*name) {
        *out = dir;
        return 0;
    }
    error = lookup_in(dir, name, strlen(name), out);
    vnode_put(dir);
    return error;
}

enum { CREATE, MKDIR, SYMLINK };
static int make(struct mount *mnt, const char *path, int what, u32 mode, const char *target)
{
    struct vnode *dir, *vn = NULL;
    const char *name;
    int error = parent_of(mnt, path, &dir, &name);
    if (error) return error;
    size_t len = strlen(name);
    mutex_lock(&dir->lock);
    if (what == CREATE) error = dir->ops->create(dir, name, len, mode, 5, 6, 0, &vn);
    else if (what == MKDIR) error = dir->ops->mkdir(dir, name, len, mode, 5, 6, &vn);
    else error = dir->ops->symlink ? dir->ops->symlink(dir, name, len, target, 5, 6, &vn) : -EPERM;
    mutex_unlock(&dir->lock);
    if (!error) vnode_put(vn);
    vnode_put(dir);
    return error;
}
int t_create(struct mount *mnt, const char *path, u32 mode) { return make(mnt, path, CREATE, mode, NULL); }
int t_mkdir(struct mount *mnt, const char *path, u32 mode) { return make(mnt, path, MKDIR, mode, NULL); }
int t_symlink(struct mount *mnt, const char *path, const char *target)
{
    return make(mnt, path, SYMLINK, 0, target);
}
int t_link(struct mount *mnt, const char *from, const char *to)
{
    struct vnode *vn, *dir;
    const char *name;
    int error = t_lookup(mnt, from, &vn);
    if (error) return error;
    error = parent_of(mnt, to, &dir, &name);
    if (!error) {
        mutex_lock(&dir->lock);
        error = dir->ops->link ? dir->ops->link(dir, name, strlen(name), vn) : -EPERM;
        mutex_unlock(&dir->lock);
        vnode_put(dir);
    }
    vnode_put(vn);
    return error;
}
static int drop(struct mount *mnt, const char *path, bool directory)
{
    struct vnode *vn, *dir;
    const char *name;
    int error = parent_of(mnt, path, &dir, &name);
    if (error) return error;
    error = lookup_in(dir, name, strlen(name), &vn);
    if (!error) {
        mutex_lock(&dir->lock);
        error = directory ? dir->ops->rmdir(dir, name, strlen(name), vn)
                          : dir->ops->unlink(dir, name, strlen(name), vn);
        mutex_unlock(&dir->lock);
        vnode_put(vn);
    }
    vnode_put(dir);
    return error;
}
int t_unlink(struct mount *mnt, const char *path) { return drop(mnt, path, false); }
int t_rmdir(struct mount *mnt, const char *path) { return drop(mnt, path, true); }
int t_rename(struct mount *mnt, const char *from, const char *to)
{
    struct vnode *odir, *ndir = NULL, *vn = NULL, *target = NULL;
    const char *oname, *nname;
    int error = parent_of(mnt, from, &odir, &oname);
    if (error) return error;
    error = parent_of(mnt, to, &ndir, &nname);
    if (error) ndir = NULL;
    if (!error) error = lookup_in(odir, oname, strlen(oname), &vn);
    if (!error) {
        error = lookup_in(ndir, nname, strlen(nname), &target);
        if (error == -ENOENT) error = 0;
    }
    if (!error) {
        mutex_lock(&odir->lock);
        if (ndir != odir) mutex_lock(&ndir->lock);
        error = odir->ops->rename(odir, oname, strlen(oname), vn, ndir, nname, strlen(nname), target);
        if (ndir != odir) mutex_unlock(&ndir->lock);
        mutex_unlock(&odir->lock);
    }
    if (target) vnode_put(target);
    if (vn) vnode_put(vn);
    if (ndir) vnode_put(ndir);
    vnode_put(odir);
    return error;
}

#define ON_VNODE(op, call)                                                     \
    struct vnode *vn;                                                          \
    int error = t_lookup(mnt, path, &vn);                                      \
    if (error) return error;                                                   \
    if (!vn->ops->op) {                                                        \
        vnode_put(vn);                                                         \
        return -EISDIR;                                                        \
    }                                                                          \
    mutex_lock(&vn->lock);                                                     \
    __typeof__(call) result = call;                                            \
    mutex_unlock(&vn->lock);                                                   \
    vnode_put(vn);                                                             \
    return result
ssize_t t_write(struct mount *mnt, const char *path, const void *buf, size_t n, u64 pos)
{
    ON_VNODE(write, vn->ops->write(vn, buf, n, pos));
}
ssize_t t_read(struct mount *mnt, const char *path, void *buf, size_t n, u64 pos)
{
    ON_VNODE(read, vn->ops->read(vn, buf, n, pos));
}
int t_truncate(struct mount *mnt, const char *path, u64 size) { ON_VNODE(truncate, vn->ops->truncate(vn, size)); }
int t_fsync(struct mount *mnt, const char *path) { ON_VNODE(fsync, vn->ops->fsync(vn)); }

struct listing { t_entry_fn fn; void *ctx; u32 left, count; u64 next; bool stopped; };
static bool emit(void *opaque, const char *name, size_t len, u64 ino, u8 type, u64 next)
{
    struct listing *l = opaque;
    char text[256];
    ASSERT(len && len < sizeof(text) && ino && next && next < 1ull << 63);
    if (!l->left) {
        l->stopped = true;
        return false;
    }
    l->left--;
    l->count++;
    l->next = next;
    memcpy(text, name, len);
    text[len] = 0;
    if (l->fn) l->fn(l->ctx, text, type);
    return true;
}
int t_list(struct mount *mnt, const char *path, u32 batch, t_entry_fn fn, void *ctx)
{
    struct listing l = {.fn = fn, .ctx = ctx};
    struct vnode *dir;
    int error = t_lookup(mnt, path, &dir);
    if (error) return error;
    if (!S_ISDIR(dir->mode)) error = -ENOTDIR;
    do {
        l.stopped = false;
        l.left = batch;
        mutex_lock(&dir->lock);
        if (!error) error = dir->ops->readdir(dir, l.next, emit, &l);
        mutex_unlock(&dir->lock);
    } while (!error && l.stopped);
    vnode_put(dir);
    return error ? error : (int)l.count;
}

struct names { char (*v)[256]; u32 count, capacity; };
static void collect(void *opaque, const char *name, u8 type)
{
    struct names *n = opaque;
    if (n->count == n->capacity) {
        n->capacity = n->capacity * 2 + 16;
        n->v = krealloc(n->v, n->capacity * 256ul);
    }
    strlcpy(n->v[n->count++], name, 256);
}
static int visit(struct mount *mnt, const char *path, u32 *damaged, int depth)
{
    static u8 buf[8192];
    struct vnode *vn;
    int error = t_lookup(mnt, path, &vn), count = 1;
    if (error) goto out;
    u32 mode = vn->mode;
    if (S_ISREG(mode)) {
        u64 pos = 0, reads = 0;
        while (reads++ < 2000) {        /* sparse files can be enormous */
            mutex_lock(&vn->lock);
            ssize_t n = vn->ops->read(vn, buf, sizeof(buf), pos);
            mutex_unlock(&vn->lock);
            if (n < 0) error = (int)n;
            if (n <= 0) break;
            pos += (u64)n;
        }
    } else if (S_ISLNK(mode)) {
        ssize_t n = vn->ops->readlink(vn, (char *)buf, sizeof(buf));
        if (n < 0) error = (int)n;
    }
    vnode_put(vn);
    if (error || !S_ISDIR(mode) || depth > 20) goto out;
    struct names names = {0};
    int listed = t_list(mnt, path, 100, collect, &names);
    if (listed < 0) error = listed;
    for (u32 i = 0; i < names.count && count < 100000; i++) {
        char child[1024];
        if (snprintf(child, sizeof(child), "%s/%s", path, names.v[i]) >= (int)sizeof(child)) continue;
        int n = visit(mnt, child, damaged, depth + 1);
        if (n < 0) {
            if (!damaged) error = n;
        } else count += n;
    }
    kfree(names.v);
out:
    if (!error) return count;
    if (!damaged || (error != -EUCLEAN && error != -EIO)) return error;
    ++*damaged;
    return count;
}
int t_walk(struct mount *mnt, const char *path, u32 *damaged) { return visit(mnt, path, damaged, 0); }
