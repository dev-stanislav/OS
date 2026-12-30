/* tmpfs: files in memory.
 *
 * A tnode is the permanent object; while a vnode exists the vnode's fields
 * are authoritative and evict() copies them back.  File pages hang off a
 * 64-way radix tree, so sparse files cost only what was written. */
#include "internal.h"

#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/string.h>

#define FANOUT_BITS 6
#define FANOUT (1u << FANOUT_BITS)
#define NAME_BUCKETS 512

struct tnode {
    u64 ino;
    u32 mode, nlink, uid, gid;
    u64 size, rdev, pages;
    s64 atime, mtime, ctime, btime;
    void *tree;                 /* regular: page or radix node */
    unsigned height;
    char *target;               /* symlink */
    list_t entries;             /* directory: in cookie order */
    u64 next_cookie;
};
struct tentry {
    struct list_node order, hash_node;
    struct tnode *dir, *node;
    u64 cookie;
    u32 hash, len;
    char name[];
};
struct tmpfs {
    struct tnode *root;
    u64 next_ino;
    u64 max_pages, pages;
    u64 max_entries, entries;
    list_t names[NAME_BUCKETS];
};
static const struct vnode_ops tmpfs_ops;
static struct tmpfs *fs_of(const struct vnode *vn) { return vn->mnt->priv; }

/* --- Page tree ------------------------------------------------------------------ */
static struct page **page_slot(struct tnode *t, u64 index, bool create)
{
    while (t->height < 10 && index >> (FANOUT_BITS * t->height)) {
        if (!create) return NULL;
        void **node = kcalloc(FANOUT, sizeof(void *));
        if (!node) return NULL;
        node[0] = t->tree;
        t->tree = node;
        t->height++;
    }
    void **slot = &t->tree;
    for (unsigned h = t->height; h; h--) {
        if (!*slot && (!create || !(*slot = kcalloc(FANOUT, sizeof(void *))))) return NULL;
        void **node = *slot;
        slot = &node[(index >> (FANOUT_BITS * (h - 1))) % FANOUT];
    }
    return (struct page **)slot;
}
/* Frees pages with index >= first (relative to the subtree); true if empty. */
static bool prune(struct tmpfs *fs, struct tnode *t, void **slot, unsigned height, u64 first)
{
    if (!*slot) return true;
    if (!height) {
        if (first) return false;
        page_put(*slot);
        *slot = NULL;
        t->pages--;
        fs->pages--;
        return true;
    }
    void **node = *slot;
    u64 span = 1ull << (FANOUT_BITS * (height - 1));
    bool empty = true;
    for (unsigned i = 0; i < FANOUT; i++) {
        u64 start = i * span, rel = first > start ? first - start : 0;
        if (rel >= span) empty &= !node[i];
        else empty &= prune(fs, t, &node[i], height - 1, rel);
    }
    if (empty) {
        kfree(node);
        *slot = NULL;
    }
    return empty;
}
static void set_size(struct tmpfs *fs, struct tnode *t, u64 old, u64 size)
{
    if (size >= old) return;
    if (prune(fs, t, &t->tree, t->height, DIV_ROUND_UP(size, PAGE_SIZE))) t->height = 0;
    struct page **slot = size % PAGE_SIZE ? page_slot(t, size / PAGE_SIZE, false) : NULL;
    /* Growing again must expose zeroes, not the old contents. */
    if (slot && *slot)
        memset((char *)page_address(*slot) + size % PAGE_SIZE, 0, PAGE_SIZE - size % PAGE_SIZE);
}

/* --- Nodes and names ---------------------------------------------------------------- */
static struct tnode *tnode_new(struct tmpfs *fs, u32 mode, u32 uid, u32 gid)
{
    struct tnode *t = kzalloc(sizeof(*t));
    if (!t) return NULL;
    t->ino = fs->next_ino++;
    t->mode = mode;
    t->nlink = S_ISDIR(mode) ? 2 : 1;
    t->uid = uid;
    t->gid = gid;
    t->atime = t->mtime = t->ctime = t->btime = realtime_ns();
    t->next_cookie = 1;
    list_init(&t->entries);
    return t;
}
static void tnode_free(struct tmpfs *fs, struct tnode *t)
{
    prune(fs, t, &t->tree, t->height, 0);
    kfree(t->target);
    kfree(t);
}
static struct vnode *tnode_vnode(struct mount *mnt, struct tnode *t)
{
    bool is_new;
    struct vnode *vn = vnode_get_or_new(mnt, t->ino, &is_new);
    if (IS_ERR(vn)) return NULL;
    if (!is_new) return vn;
    vn->mode = t->mode;
    vn->nlink = t->nlink;
    vn->uid = t->uid;
    vn->gid = t->gid;
    vn->size = t->size;
    vn->blocks = t->pages * (PAGE_SIZE / 512);
    vn->rdev = t->rdev;
    vn->atime = t->atime;
    vn->mtime = t->mtime;
    vn->ctime = t->ctime;
    vn->btime = t->btime;
    vn->ops = &tmpfs_ops;
    vn->priv = t;
    vnode_ready(vn);
    return vn;
}
static void tmpfs_evict(struct vnode *vn)
{
    struct tnode *t = vn->priv;
    if (!vn->nlink) {
        tnode_free(fs_of(vn), t);
        return;
    }
    t->mode = vn->mode;
    t->nlink = vn->nlink;
    t->uid = vn->uid;
    t->gid = vn->gid;
    t->size = vn->size;
    t->atime = vn->atime;
    t->mtime = vn->mtime;
    t->ctime = vn->ctime;
}

static list_t *names(struct tmpfs *fs, const struct tnode *dir, u32 hash)
{
    u32 h = hash ^ (u32)dir->ino * 0x9e3779b1u;
    return &fs->names[(h ^ h >> 16) % NAME_BUCKETS];
}
static struct tentry *find_entry(struct tmpfs *fs, struct tnode *dir, const char *name, size_t len)
{
    u32 hash = name_hash(name, len);
    struct tentry *e;
    list_for_each(e, names(fs, dir, hash), hash_node)
        if (e->dir == dir && e->hash == hash && e->len == len && !memcmp(e->name, name, len))
            return e;
    return NULL;
}
static struct tentry *entry_new(struct tmpfs *fs, const char *name, size_t len)
{
    if (fs->entries >= fs->max_entries) return ERR_PTR(-ENOSPC);
    struct tentry *e = kmalloc(sizeof(*e) + len);
    if (!e) return ERR_PTR(-ENOMEM);
    e->hash = name_hash(name, len);
    e->len = (u32)len;
    memcpy(e->name, name, len);
    return e;
}
static void touch_dir(struct vnode *dir) { dir->mtime = dir->ctime = realtime_ns(); }
static void entry_add(struct tmpfs *fs, struct vnode *dirvn, struct tentry *e, struct tnode *t)
{
    struct tnode *dir = dirvn->priv;
    e->dir = dir;
    e->node = t;
    e->cookie = dir->next_cookie++;
    list_push_back(&dir->entries, &e->order);
    list_push_front(names(fs, dir, e->hash), &e->hash_node);
    fs->entries++;
    dirvn->size += e->len;
    touch_dir(dirvn);
}
static void entry_remove(struct tmpfs *fs, struct vnode *dirvn, struct tentry *e)
{
    list_remove(&e->order);
    list_remove(&e->hash_node);
    fs->entries--;
    dirvn->size -= e->len;
    touch_dir(dirvn);
    kfree(e);
}

static int tmpfs_lookup(struct vnode *dir, const char *name, size_t len, struct vnode **out)
{
    struct tentry *e = find_entry(fs_of(dir), dir->priv, name, len);
    if (!e) return -ENOENT;
    *out = tnode_vnode(dir->mnt, e->node);
    return *out ? 0 : -ENOMEM;
}
/* `target` for symlinks only. */
static int make(struct vnode *dir, const char *name, size_t len, u32 mode, u32 uid, u32 gid,
                u64 rdev, const char *target, struct vnode **out)
{
    struct tmpfs *fs = fs_of(dir);
    struct tentry *e = entry_new(fs, name, len);
    if (IS_ERR(e)) return (int)PTR_ERR(e);
    struct tnode *t = tnode_new(fs, mode, uid, gid);
    if (t) {
        t->rdev = rdev;
        if (target) {
            t->target = kstrdup(target);
            t->size = strlen(target);
        }
        *out = !target || t->target ? tnode_vnode(dir->mnt, t) : NULL;
        if (*out) {
            entry_add(fs, dir, e, t);
            if (S_ISDIR(mode)) dir->nlink++;
            return 0;
        }
        tnode_free(fs, t);
    }
    kfree(e);
    return -ENOMEM;
}
static int tmpfs_create(struct vnode *dir, const char *name, size_t len, u32 mode,
                        u32 uid, u32 gid, u64 rdev, struct vnode **out)
{
    return make(dir, name, len, mode, uid, gid, rdev, NULL, out);
}
static int tmpfs_mkdir(struct vnode *dir, const char *name, size_t len, u32 mode,
                       u32 uid, u32 gid, struct vnode **out)
{
    return make(dir, name, len, S_IFDIR | (mode & 07777), uid, gid, 0, NULL, out);
}
static int tmpfs_symlink(struct vnode *dir, const char *name, size_t len,
                         const char *target, u32 uid, u32 gid, struct vnode **out)
{
    return make(dir, name, len, S_IFLNK | 0777, uid, gid, 0, target, out);
}
static int tmpfs_link(struct vnode *dir, const char *name, size_t len, struct vnode *vn)
{
    struct tmpfs *fs = fs_of(dir);
    struct tentry *e = entry_new(fs, name, len);
    if (IS_ERR(e)) return (int)PTR_ERR(e);
    entry_add(fs, dir, e, vn->priv);
    vn->nlink++;
    vn->ctime = dir->ctime;
    return 0;
}
static int tmpfs_unlink(struct vnode *dir, const char *name, size_t len, struct vnode *vn)
{
    struct tentry *e = find_entry(fs_of(dir), dir->priv, name, len);
    if (!e || e->node != vn->priv) return -ENOENT;
    entry_remove(fs_of(dir), dir, e);
    vn->nlink--;
    vn->ctime = dir->ctime;
    return 0;
}
static int tmpfs_rmdir(struct vnode *dir, const char *name, size_t len, struct vnode *vn)
{
    struct tnode *t = vn->priv;
    if (!list_empty(&t->entries)) return -ENOTEMPTY;
    int err = tmpfs_unlink(dir, name, len, vn);
    if (err) return err;
    vn->nlink = 0;
    dir->nlink--;
    return 0;
}
static int tmpfs_rename(struct vnode *odir, const char *oname, size_t olen, struct vnode *vn,
                        struct vnode *ndir, const char *nname, size_t nlen, struct vnode *target)
{
    struct tmpfs *fs = fs_of(odir);
    struct tentry *old = find_entry(fs, odir->priv, oname, olen);
    if (!old || old->node != vn->priv) return -ENOENT;
    struct tentry *e = kmalloc(sizeof(*e) + nlen);
    if (!e) return -ENOMEM;
    e->hash = name_hash(nname, nlen);
    e->len = (u32)nlen;
    memcpy(e->name, nname, nlen);
    if (target) {
        int err = S_ISDIR(target->mode) ? tmpfs_rmdir(ndir, nname, nlen, target)
                                        : tmpfs_unlink(ndir, nname, nlen, target);
        if (err) {
            kfree(e);
            return err;
        }
    }
    entry_remove(fs, odir, old);
    entry_add(fs, ndir, e, vn->priv);
    if (S_ISDIR(vn->mode) && odir != ndir) {
        odir->nlink--;
        ndir->nlink++;
    }
    vn->ctime = ndir->ctime;
    return 0;
}
static int tmpfs_readdir(struct vnode *dir, u64 cookie, dir_emit_t emit, void *ctx)
{
    struct tnode *t = dir->priv;
    struct tentry *e;
    dir->atime = realtime_ns();
    list_for_each(e, &t->entries, order)
        if (e->cookie > cookie &&
            !emit(ctx, e->name, e->len, e->node->ino, (u8)IFTODT(e->node->mode), e->cookie))
            break;
    return 0;
}
static ssize_t tmpfs_readlink(struct vnode *vn, char *buf, size_t size)
{
    struct tnode *t = vn->priv;
    size_t n = MIN((size_t)vn->size, size);
    memcpy(buf, t->target, n);
    return (ssize_t)n;
}

/* --- Contents ------------------------------------------------------------------------- */
static ssize_t tmpfs_read(struct vnode *vn, void *buf, size_t n, u64 pos)
{
    struct tnode *t = vn->priv;
    if (pos >= vn->size) return 0;
    n = (size_t)MIN((u64)n, vn->size - pos);
    for (size_t done = 0; done < n;) {
        size_t at = pos % PAGE_SIZE, part = MIN(n - done, (size_t)PAGE_SIZE - at);
        struct page **slot = page_slot(t, pos / PAGE_SIZE, false);
        if (slot && *slot) memcpy((char *)buf + done, (char *)page_address(*slot) + at, part);
        else memset((char *)buf + done, 0, part);
        done += part;
        pos += part;
    }
    vn->atime = realtime_ns();
    return (ssize_t)n;
}
static ssize_t tmpfs_write(struct vnode *vn, const void *buf, size_t n, u64 pos)
{
    struct tmpfs *fs = fs_of(vn);
    struct tnode *t = vn->priv;
    size_t done = 0;
    int err = 0;
    while (done < n) {
        size_t at = pos % PAGE_SIZE, part = MIN(n - done, (size_t)PAGE_SIZE - at);
        struct page **slot = page_slot(t, pos / PAGE_SIZE, true);
        if (!slot) err = -ENOMEM;
        else if (!*slot) {
            if (fs->pages >= fs->max_pages) err = -ENOSPC;
            else if (!(*slot = page_alloc(0, part < PAGE_SIZE ? GFP_ZERO : 0))) err = -ENOMEM;
            else fs->pages++, t->pages++;
        }
        if (err) break;
        memcpy((char *)page_address(*slot) + at, (const char *)buf + done, part);
        done += part;
        pos += part;
    }
    if (!done) return err;
    vn->size = MAX(vn->size, pos);
    vn->blocks = t->pages * (PAGE_SIZE / 512);
    vn->mtime = vn->ctime = realtime_ns();
    return (ssize_t)done;
}
/* The radix tree owns the backing reference. A mapping takes another, so
 * the physical page remains valid across unlink, truncate and munmap. */
static int tmpfs_shared_page(struct vnode *vn, u64 offset, struct page **page)
{
    if (offset >= vn->size) return -EIO;
    struct tmpfs *fs = fs_of(vn);
    struct tnode *t = vn->priv;
    struct page **slot = page_slot(t, offset / PAGE_SIZE, true);
    if (!slot) return -ENOMEM;
    if (!*slot) {
        if (fs->pages >= fs->max_pages) return -ENOSPC;
        *slot = page_alloc(0, GFP_ZERO);
        if (!*slot) return -ENOMEM;
        fs->pages++;
        t->pages++;
        vn->blocks = t->pages * (PAGE_SIZE / 512);
    }
    page_get(*slot);
    *page = *slot;
    return 0;
}

static int tmpfs_truncate(struct vnode *vn, u64 size)
{
    struct tnode *t = vn->priv;
    set_size(fs_of(vn), t, vn->size, size);
    vn->size = size;
    vn->blocks = t->pages * (PAGE_SIZE / 512);
    vn->mtime = vn->ctime = realtime_ns();
    return 0;
}
static int tmpfs_setattr(struct vnode *vn, const struct vattr *attr)
{
    if (attr->mask & ATTR_MODE) vn->mode = (vn->mode & S_IFMT) | (attr->mode & 07777);
    if (attr->mask & ATTR_UID) vn->uid = attr->uid;
    if (attr->mask & ATTR_GID) vn->gid = attr->gid;
    if (attr->mask & ATTR_ATIME) vn->atime = attr->atime;
    if (attr->mask & ATTR_MTIME) vn->mtime = attr->mtime;
    vn->ctime = realtime_ns();
    return 0;
}
static const struct vnode_ops tmpfs_ops = {
    .lookup = tmpfs_lookup,
    .create = tmpfs_create,
    .mkdir = tmpfs_mkdir,
    .symlink = tmpfs_symlink,
    .link = tmpfs_link,
    .unlink = tmpfs_unlink,
    .rmdir = tmpfs_rmdir,
    .rename = tmpfs_rename,
    .readdir = tmpfs_readdir,
    .readlink = tmpfs_readlink,
    .read = tmpfs_read,
    .write = tmpfs_write,
    .truncate = tmpfs_truncate,
    .shared_page = tmpfs_shared_page,
    .setattr = tmpfs_setattr,
    .evict = tmpfs_evict,
};

/* --- Mounting ----------------------------------------------------------------------------- */
struct options {
    u64 size;                   /* bytes, 0 = default */
    u32 mode, uid, gid;
};
/* "size=64m,mode=1777,uid=0,gid=0"; size takes k, m, g or % of memory. */
static int parse_options(const char *text, struct options *o)
{
    while (*text) {
        char item[48], *value;
        size_t n = 0;
        while (text[n] && text[n] != ',') n++;
        if (n >= sizeof(item)) return -EINVAL;
        memcpy(item, text, n);
        item[n] = 0;
        text += n + (text[n] == ',');
        if (!n) continue;
        if (!(value = strchr(item, '='))) return -EINVAL;
        *value++ = 0;
        size_t len = strlen(value);
        int err;
        if (!strcmp(item, "size")) {
            unsigned shift = 0;
            char unit = len ? value[len - 1] : 0;
            if ((unit | 32) == 'k') shift = 10;
            if ((unit | 32) == 'm') shift = 20;
            if ((unit | 32) == 'g') shift = 30;
            if (shift || unit == '%') value[len - 1] = 0;
            err = kstrtou64(value, 10, &o->size);
            if (!err && unit == '%') {
                struct mm_stats mm;
                mm_get_stats(&mm);
                if (o->size > 100) return -EINVAL;
                o->size = mm.total_pages * PAGE_SIZE / 100 * o->size;
            }
            if (!err && (!o->size || o->size > (u64)INT64_MAX >> shift)) return -EINVAL;
            o->size <<= shift;
        } else if (!strcmp(item, "mode")) {
            err = kstrtou32(value, 8, &o->mode);
            if (!err && o->mode > 07777) return -EINVAL;
        } else if (!strcmp(item, "uid")) {
            err = kstrtou32(value, 10, &o->uid);
        } else if (!strcmp(item, "gid")) {
            err = kstrtou32(value, 10, &o->gid);
        } else {
            return -EINVAL;
        }
        if (err) return err;
    }
    return 0;
}
static int tmpfs_mount(struct mount *mnt, const char *text, struct vnode **root)
{
    struct options o = {.mode = 0755};
    int err = parse_options(text, &o);
    if (err) return err;
    struct tmpfs *fs = kzalloc(sizeof(*fs));
    if (!fs) return -ENOMEM;
    for (unsigned i = 0; i < NAME_BUCKETS; i++) list_init(&fs->names[i]);
    if (o.size) {
        fs->max_pages = DIV_ROUND_UP(o.size, PAGE_SIZE);
    } else {
        struct mm_stats mm;     /* half of the memory, so that programs can run */
        mm_get_stats(&mm);
        fs->max_pages = MAX(mm.total_pages / 2, (u64)16);
    }
    fs->max_entries = MAX(fs->max_pages, (u64)1024);
    fs->next_ino = 1;
    fs->root = tnode_new(fs, S_IFDIR | o.mode, o.uid, o.gid);
    mnt->priv = fs;
    *root = fs->root ? tnode_vnode(mnt, fs->root) : NULL;
    if (*root) return 0;
    kfree(fs->root);
    kfree(fs);
    return -ENOMEM;
}
static int tmpfs_unmount(struct mount *mnt)
{
    struct tmpfs *fs = mnt->priv;
    for (unsigned i = 0; i < NAME_BUCKETS; i++)
        while (!list_empty(&fs->names[i])) {
            struct tentry *e = list_entry(list_pop_front(&fs->names[i]), struct tentry, hash_node);
            struct tnode *t = e->node;
            kfree(e);
            if (S_ISDIR(t->mode) || --t->nlink == 0) tnode_free(fs, t);
        }
    tnode_free(fs, fs->root);
    kfree(fs);
    return 0;
}
static int tmpfs_statfs(struct mount *mnt, struct statfs *out)
{
    struct tmpfs *fs = mnt->priv;
    out->f_bsize = PAGE_SIZE;
    out->f_blocks = fs->max_pages;
    out->f_bfree = out->f_bavail = fs->max_pages - fs->pages;
    out->f_files = fs->max_entries;
    out->f_ffree = fs->max_entries - fs->entries;
    return 0;
}
static struct fs_type tmpfs_type = {
    .name = "tmpfs",
    .mount = tmpfs_mount,
    .unmount = tmpfs_unmount,
    .statfs = tmpfs_statfs,
};
static int tmpfs_init(void) { return fs_register(&tmpfs_type); }
INITCALL_FS(tmpfs_init);
