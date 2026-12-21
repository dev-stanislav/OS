/* Vnodes on directory entries, and everything done with them. */
#define LOG_CHANNEL "fat"
#include "fat.h"

#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/time.h>

#define READ_AHEAD (128 * 1024u)

/* --- Nodes ------------------------------------------------------------------------ */
static u32 first_cluster(const struct fatfs *fs, const struct fat_dirent *de)
{
    return de->cluster_lo | (fs->wide ? (u32)de->cluster_hi << 16 : 0);
}
static list_t *bucket(list_t *table, u64 key) { return &table[(u32)key % FAT_BUCKETS]; }
static struct fnode *find_node(struct fatfs *fs, u64 pos)
{
    struct fnode *fn;
    list_for_each(fn, bucket(fs->by_pos, pos / 32), pos_node)
        if (!fn->deleted && !fn->root && fn->pos == pos) return fn;
    return NULL;
}
/* A number that no living file has: files keep theirs when they are renamed. */
static u64 number_for(struct fatfs *fs, u64 pos)
{
    for (u64 ino = pos / 32;; ino += 1ull << 48) {
        bool used = false;
        struct fnode *fn;
        list_for_each(fn, bucket(fs->by_ino, ino), ino_node) used |= fn->ino == ino;
        if (!used) return ino;
    }
}
static void add_node(struct fatfs *fs, struct fnode *fn)
{
    list_push_back(bucket(fs->by_pos, fn->pos / 32), &fn->pos_node);
    list_push_back(bucket(fs->by_ino, fn->ino), &fn->ino_node);
}
static void move_node(struct fatfs *fs, struct fnode *fn, u64 pos, u32 slot, u32 slots)
{
    list_remove(&fn->pos_node);
    fn->pos = pos;
    fn->slot = slot;
    fn->slots = slots;
    list_push_back(bucket(fs->by_pos, pos / 32), &fn->pos_node);
}
/* The pinned node for an entry; fs->lock held. */
static struct fnode *pin_node(struct fatfs *fs, struct fnode *dir, const struct found *f)
{
    struct fnode *fn = find_node(fs, f->pos);
    if (!fn) {
        fn = kzalloc(sizeof(*fn));
        if (!fn) return ERR_PTR(-ENOMEM);
        fn->ino = number_for(fs, f->pos);
        fn->pos = f->pos;
        fn->dir_first = dir->first;
        fn->slot = f->slot;
        fn->slots = f->index - f->slot + 1;
        fn->de = f->de;
        fn->first = first_cluster(fs, &f->de);
        fat_node_forget_chain(fn);
        bool dir_entry = fn->de.attr & FAT_ATTR_DIR;
        if ((fn->first || dir_entry) &&
            (!cluster_valid(fs, fn->first) || (fs->wide && fn->first == fs->root_cluster))) {
            u32 first = fn->first;
            kfree(fn);
            return ERR_PTR(fat_damaged(fs, "\"%s\" starts at cluster %u", f->name, first));
        }
        add_node(fs, fn);
    }
    fn->pins++;
    return fn;
}
static void unpin_node(struct fnode *fn)
{
    if (--fn->pins || fn->attached) return;
    list_remove(&fn->pos_node);
    list_remove(&fn->ino_node);
    kfree(fn);
}

static void mirror(struct fatfs *fs, struct vnode *vn)
{
    const struct fnode *fn = fnode(vn);
    bool dir = fn->root || (fn->de.attr & FAT_ATTR_DIR);
    u32 mode = 0777 & ~fs->umask;
    if (fn->de.attr & FAT_ATTR_RO && !dir) mode &= ~0222u;
    vn->mode = (dir ? S_IFDIR : S_IFREG) | mode;
    vn->nlink = fn->deleted ? 0 : 1;    /* 1 for a directory: number unknown */
    vn->uid = fs->uid;
    vn->gid = fs->gid;
    if (!fn->root) {
        vn->mtime = vn->ctime = fat_to_unix(fn->de.mdate, fn->de.mtime, 0);
        vn->atime = fat_to_unix(fn->de.adate, 0, 0);
        vn->btime = fat_to_unix(fn->de.cdate, fn->de.ctime, fn->de.ctime_cs);
    }
    if (dir) return;
    vn->size = fn->de.size;
    vn->blocks = ALIGN_UP((u64)fn->de.size, fs->cluster_size) / 512;
}
/* Length of a directory from its chain. */
static int measure(struct fatfs *fs, struct vnode *vn)
{
    struct fnode *fn = fnode(vn);
    u32 cluster, limit = FAT_DIR_MAX / (fs->cluster_size / 32);
    if (!fs->wide && fn->root) {
        vn->size = fs->root_entries * 32ull;
    } else {
        int error = fat_node_cluster(fs, fn, limit ? limit - 1 : 0, &cluster);
        if (error) return error;
        vn->size = (fn->last_index + 1ull) * fs->cluster_size;
    }
    vn->blocks = vn->size / 512;
    return 0;
}

/* The vnode for a pinned node.  fs->lock is not held; drops the pin. */
static int node_vnode(struct fatfs *fs, struct fnode *fn, struct vnode **out)
{
    bool is_new = false;
    struct vnode *vn = vnode_get_or_new(fs->mnt, fn->ino, &is_new);
    int error = !vn ? -ENOMEM : IS_ERR(vn) ? (int)PTR_ERR(vn) : 0;
    mutex_lock(&fs->lock);
    if (!error && is_new) {
        vn->priv = fn;
        mirror(fs, vn);
        if (S_ISDIR(vn->mode)) error = measure(fs, vn);
        vn->ops = S_ISDIR(vn->mode) ? &fat_dir_ops : &fat_file_ops;
        if (error) vn->priv = NULL;
        else fn->attached = true;
    }
    unpin_node(fn);
    mutex_unlock(&fs->lock);
    if (error) {
        if (vn && !IS_ERR(vn)) vnode_abort(vn);
        return error;
    }
    if (is_new) vnode_ready(vn);
    *out = vn;
    return 0;
}
struct vnode *fat_root(struct fatfs *fs)
{
    struct fnode *fn = kzalloc(sizeof(*fn));
    struct vnode *vn;
    if (!fn) return ERR_PTR(-ENOMEM);
    fat_node_for_dir(fs, fn, fs->root_cluster);
    fn->root = true;
    fn->ino = 1;                        /* the boot sector: never an entry */
    fn->pins = 1;
    mutex_lock(&fs->lock);
    add_node(fs, fn);
    mutex_unlock(&fs->lock);
    int error = node_vnode(fs, fn, &vn);
    return error ? ERR_PTR(error) : vn;
}

static void fat_evict(struct vnode *vn)
{
    struct fatfs *fs = fatfs_of(vn);
    struct fnode *fn = fnode(vn);
    if (!fn) return;
    mutex_lock(&fs->lock);
    if (fn->deleted && fn->first && !fs->readonly) {
        int error = fat_free_chain(fs, fn->first);
        if (error) kwarn("%s: clusters of a deleted file are lost (%d)", fs->bd->name, error);
        fn->first = 0;
    }
    vn->priv = NULL;
    fn->attached = false;
    fn->pins++;
    unpin_node(fn);
    mutex_unlock(&fs->lock);
}

/* --- Names ---------------------------------------------------------------------------- */
static int fat_lookup(struct vnode *dir, const char *name, size_t len, struct vnode **out)
{
    struct fatfs *fs = fatfs_of(dir);
    struct found f;
    struct fnode *fn = NULL;
    mutex_lock(&fs->lock);
    int error = fnode(dir)->deleted ? -ENOENT : fat_dir_find(fs, fnode(dir), name, len, &f);
    if (!error) {
        fn = pin_node(fs, fnode(dir), &f);
        if (IS_ERR(fn)) error = (int)PTR_ERR(fn);
    }
    mutex_unlock(&fs->lock);
    return error ? error : node_vnode(fs, fn, out);
}

static void stamp(struct fat_dirent *de, bool created)
{
    u16 date, time;
    u8 cs;
    fat_from_unix(realtime_ns(), &date, &time, &cs);
    de->mdate = de->adate = date;
    de->mtime = time;
    if (!created) return;
    de->cdate = date;
    de->ctime = time;
    de->ctime_cs = cs;
}
static void set_first(struct fat_dirent *de, u32 cluster)
{
    de->cluster_lo = (u16)cluster;
    de->cluster_hi = (u16)(cluster >> 16);
}
/* Directories have no size field to maintain, only a time. */
static void touch_dir(struct fatfs *fs, struct vnode *dir)
{
    struct fnode *fn = fnode(dir);
    if (!fn->root) {
        stamp(&fn->de, false);
        fat_entry_store(fs, fn);            /* the time is not worth failing for */
        mirror(fs, dir);
    }
    dir->size = MAX(dir->size, (fn->last_index + 1ull) * fs->cluster_size);
    dir->blocks = dir->size / 512;
}

/* "." and ".." of a new or moved directory. */
static int write_dots(struct fatfs *fs, const struct fat_dirent *de, u32 parent)
{
    struct fat_dirent dot = *de;
    u32 self = first_cluster(fs, de);
    memset(dot.name, ' ', 11);
    dot.name[0] = '.';
    dot.attr = FAT_ATTR_DIR;
    dot.lcase = 0;
    dot.size = 0;
    int error = fat_entry_write(fs, cluster_pos(fs, self), &dot);
    dot.name[1] = '.';
    set_first(&dot, parent == fs->root_cluster ? 0 : parent);
    return error ? error : fat_entry_write(fs, cluster_pos(fs, self) + 32, &dot);
}

static int make(struct vnode *dir, const char *name, size_t len, u32 mode, struct vnode **out)
{
    struct fatfs *fs = fatfs_of(dir);
    struct fnode *fn = NULL;
    struct found f;
    struct fat_dirent de = {.attr = FAT_ATTR_ARCHIVE};
    u32 cluster = 0;
    mutex_lock(&fs->lock);
    int error = fnode(dir)->deleted ? -ENOENT : fat_begin(fs);
    if (error) goto out;
    stamp(&de, true);
    if (!(mode & 0222)) de.attr |= FAT_ATTR_RO;
    if (S_ISDIR(mode)) {
        de.attr = FAT_ATTR_DIR;
        error = fat_append(fs, 0, true, &cluster);
        if (error) goto out;
        set_first(&de, cluster);
        error = write_dots(fs, &de, fnode(dir)->first);
    }
    if (!error) error = fat_dir_add(fs, fnode(dir), name, len, 0, &de, &f);
    if (error) {
        if (cluster) fat_free_chain(fs, cluster);
        goto out;
    }
    touch_dir(fs, dir);
    fn = pin_node(fs, fnode(dir), &f);
    if (IS_ERR(fn)) error = (int)PTR_ERR(fn);
out:
    mutex_unlock(&fs->lock);
    return error ? error : node_vnode(fs, fn, out);
}
static int fat_create(struct vnode *dir, const char *name, size_t len, u32 mode, u32 uid, u32 gid,
                      u64 rdev, struct vnode **out)
{
    (void)uid, (void)gid, (void)rdev;
    if ((mode & S_IFMT) && !S_ISREG(mode)) return -EPERM;       /* no devices, sockets... */
    return make(dir, name, len, S_IFREG | (mode & 0777), out);
}
static int fat_mkdir(struct vnode *dir, const char *name, size_t len, u32 mode, u32 uid, u32 gid,
                     struct vnode **out)
{
    (void)uid, (void)gid;
    return make(dir, name, len, S_IFDIR | (mode & 0777), out);
}

/* The entry is gone; the clusters follow when the vnode is evicted. */
static void mark_deleted(struct fatfs *fs, struct vnode *vn)
{
    fnode(vn)->deleted = true;
    mirror(fs, vn);
}
static int drop(struct vnode *dir, struct vnode *vn, bool directory)
{
    struct fatfs *fs = fatfs_of(dir);
    struct fnode *fn = fnode(vn);
    if (S_ISDIR(vn->mode) != directory) return directory ? -ENOTDIR : -EISDIR;
    mutex_lock(&fs->lock);
    int error = fn->root ? -EBUSY : fn->deleted ? -ENOENT : fat_begin(fs);
    if (!error && directory) error = fat_dir_empty(fs, fn);
    if (!error) error = fat_dir_erase(fs, fnode(dir), fn->slot, fn->slots);
    if (!error) {
        mark_deleted(fs, vn);
        touch_dir(fs, dir);
    }
    mutex_unlock(&fs->lock);
    return error;
}
static int fat_unlink(struct vnode *dir, const char *name, size_t len, struct vnode *vn)
{
    (void)name, (void)len;
    return drop(dir, vn, false);
}
static int fat_rmdir(struct vnode *dir, const char *name, size_t len, struct vnode *vn)
{
    (void)name, (void)len;
    return drop(dir, vn, true);
}

static int rename_locked(struct fatfs *fs, struct vnode *odir, struct vnode *vn, struct vnode *ndir,
                         const char *name, size_t len, struct vnode *target)
{
    struct fnode *fn = fnode(vn), *to = target ? fnode(target) : NULL;
    u32 slot = fn->slot, slots = fn->slots;
    bool directory = S_ISDIR(vn->mode);
    int error = fn->deleted || fnode(ndir)->deleted ? -ENOENT : fat_begin(fs);
    if (!error && target && directory) error = fat_dir_empty(fs, to);
    if (error) return error;
    if (target) {
        /* The existing entry takes over the contents, in one sector. */
        struct fat_dirent de = fn->de;
        memcpy(de.name, to->de.name, sizeof(de.name));
        de.lcase = to->de.lcase;
        error = fat_entry_write(fs, to->pos, &de);
        if (error) return error;
        fn->de = de;
        move_node(fs, fn, to->pos, to->slot, to->slots);
        mark_deleted(fs, target);
    } else {
        struct found f;
        error = fat_dir_add(fs, fnode(ndir), name, len, fn->pos, &fn->de, &f);
        if (error) return error;
        fn->de = f.de;
        move_node(fs, fn, f.pos, f.slot, f.index - f.slot + 1);
    }
    error = fat_dir_erase(fs, fnode(odir), slot, slots);
    if (!error && directory && fnode(ndir)->first != fn->dir_first)
        error = write_dots(fs, &fn->de, fnode(ndir)->first);
    fn->dir_first = fnode(ndir)->first;
    touch_dir(fs, odir);
    if (ndir != odir) touch_dir(fs, ndir);
    return error;
}
static int fat_rename(struct vnode *odir, const char *oname, size_t olen, struct vnode *vn,
                      struct vnode *ndir, const char *nname, size_t nlen, struct vnode *target)
{
    struct fatfs *fs = fatfs_of(odir);
    (void)oname, (void)olen;
    if (vn == target) return 0;
    if (target && S_ISDIR(vn->mode) != S_ISDIR(target->mode))
        return S_ISDIR(target->mode) ? -EISDIR : -ENOTDIR;
    mutex_lock(&fs->lock);
    int error = rename_locked(fs, odir, vn, ndir, nname, nlen, target);
    mutex_unlock(&fs->lock);
    return error;
}

static int fat_readdir(struct vnode *dir, u64 cookie, dir_emit_t emit, void *ctx)
{
    struct fatfs *fs = fatfs_of(dir);
    struct found f;
    if (cookie >= FAT_DIR_MAX || fnode(dir)->deleted) return 0;
    u32 index = (u32)cookie;
    for (;;) {
        mutex_lock(&fs->lock);
        int result = fat_dir_next(fs, fnode(dir), &index, &f);
        struct fnode *fn = result == 1 ? find_node(fs, f.pos) : NULL;
        u64 ino = fn ? fn->ino : f.pos / 32;
        mutex_unlock(&fs->lock);
        if (result != 1) return result;
        /* emit() may fault in user memory: no lock. */
        if (!emit(ctx, f.name, f.len, ino, f.de.attr & FAT_ATTR_DIR ? DT_DIR : DT_REG, index))
            return 0;
    }
}

/* --- Contents ------------------------------------------------------------------------------ */
/* Contiguous clusters starting at *cluster, at most `want` bytes from there. */
static int run_length(struct fatfs *fs, struct fnode *fn, u32 index, u32 cluster, u64 want,
                      u64 *bytes)
{
    u32 next = cluster;
    for (*bytes = fs->cluster_size; *bytes < want; *bytes += fs->cluster_size) {
        u32 previous = next;
        int error = fat_node_cluster(fs, fn, ++index, &next);
        if (error) return error;
        if (next != previous + 1) break;
    }
    return 0;
}
static ssize_t fat_read(struct vnode *vn, void *buf, size_t n, u64 pos)
{
    struct fatfs *fs = fatfs_of(vn);
    struct fnode *fn = fnode(vn);
    size_t done = 0;
    int error = 0;
    if (pos >= vn->size) return 0;
    n = (size_t)MIN((u64)n, vn->size - pos);
    mutex_lock(&fs->lock);
    bool sequential = pos == fn->next_read;
    while (done < n && !error) {
        u32 index = (u32)(pos / fs->cluster_size), offset = (u32)(pos % fs->cluster_size), cluster;
        u64 run, want = offset + (n - done);
        if (sequential) want = MAX(want, (u64)READ_AHEAD);
        error = fat_node_cluster(fs, fn, index, &cluster);
        if (!error && !cluster)
            error = fat_damaged(fs, "a file of %llu bytes ends at cluster %u",
                                (unsigned long long)vn->size, index);
        if (!error) error = run_length(fs, fn, index, cluster, MIN(want, vn->size - pos + offset),
                                       &run);
        if (error) break;
        u64 at = cluster_pos(fs, cluster) + offset;
        size_t part = (size_t)MIN((u64)(n - done), run - offset);
        struct buf *b = bfind(fs->bd, at / BLOCK_SIZE);
        if (!b || !b->valid)
            breadahead(fs->bd, at / BLOCK_SIZE,
                       (u32)MIN((run - offset) / BLOCK_SIZE + 1, (u64)READ_AHEAD / BLOCK_SIZE));
        if (b) brelse(b);
        ssize_t got = blk_pread(fs->bd, (u8 *)buf + done, part, at);
        if (got <= 0) {
            error = got ? (int)got : -EIO;
            break;
        }
        done += (size_t)got;
        pos += (u64)got;
    }
    fn->next_read = pos;
    mutex_unlock(&fs->lock);
    return done ? (ssize_t)done : error;
}

/* Write `n` bytes (zeros without `buf`) at pos, extending the chain. */
static ssize_t put_bytes(struct fatfs *fs, struct fnode *fn, const void *buf, size_t n, u64 pos)
{
    static const u8 zeros[4096];
    size_t done = 0;
    int error = 0;
    while (done < n) {
        u32 cluster, offset = (u32)(pos % fs->cluster_size);
        error = fat_node_extend(fs, fn, (u32)(pos / fs->cluster_size), false, &cluster);
        if (error) break;
        size_t part = MIN(n - done, (size_t)(fs->cluster_size - offset));
        if (!buf) part = MIN(part, sizeof(zeros));
        ssize_t put = blk_pwrite(fs->bd, buf ? (const u8 *)buf + done : zeros, part,
                                 cluster_pos(fs, cluster) + offset);
        if (put <= 0) {
            error = put ? (int)put : -EIO;
            break;
        }
        done += (size_t)put;
        pos += (u64)put;
    }
    return done ? (ssize_t)done : error;
}
/* Entry and vnode after a change of the contents. */
static int finish_write(struct fatfs *fs, struct vnode *vn, u32 size)
{
    struct fnode *fn = fnode(vn);
    fn->de.size = size;
    set_first(&fn->de, fn->first);
    fn->de.attr |= FAT_ATTR_ARCHIVE;
    stamp(&fn->de, false);
    mirror(fs, vn);
    return fat_entry_store(fs, fn);
}
/* Give back what a failed extension allocated. */
static void cut_back(struct fatfs *fs, struct fnode *fn, u64 size)
{
    fat_node_cut(fs, fn, (u32)DIV_ROUND_UP(size, (u64)fs->cluster_size));
}
/* What lies between the old end and `to` must read as zeros. */
static int fill_gap(struct fatfs *fs, struct vnode *vn, u64 to)
{
    for (u64 at = vn->size; at < to;) {
        size_t part = (size_t)MIN(to - at, (u64)1 << 20);
        ssize_t put = put_bytes(fs, fnode(vn), NULL, part, at);
        if (put < 0) return (int)put;
        at += (u64)put;
    }
    return 0;
}
static bool room_for(struct fatfs *fs, struct vnode *vn, u64 size)
{
    u64 have = DIV_ROUND_UP(vn->size, (u64)fs->cluster_size);
    u64 need = DIV_ROUND_UP(size, (u64)fs->cluster_size);
    if (!fs->free_known && fat_count_free(fs)) return true;     /* the attempt will tell */
    return need <= have || need - have <= fs->free;
}
static ssize_t fat_write(struct vnode *vn, const void *buf, size_t n, u64 pos)
{
    struct fatfs *fs = fatfs_of(vn);
    if (!n) return 0;
    if (pos >= FAT_FILE_MAX) return -EFBIG;
    n = (size_t)MIN((u64)n, FAT_FILE_MAX - pos);
    mutex_lock(&fs->lock);
    u64 before = vn->size;
    int error = fat_begin(fs);
    if (!error && pos > before) {
        error = room_for(fs, vn, pos + 1) ? fill_gap(fs, vn, pos) : -ENOSPC;
        if (error) cut_back(fs, fnode(vn), before);
    }
    ssize_t done = error ? error : put_bytes(fs, fnode(vn), buf, n, pos);
    if (done > 0) {
        error = finish_write(fs, vn, (u32)MAX(before, pos + (u64)done));
        if (error) done = error;
    } else if (!error) {
        cut_back(fs, fnode(vn), before);
    }
    mutex_unlock(&fs->lock);
    return done;
}
static int fat_truncate(struct vnode *vn, u64 size)
{
    struct fatfs *fs = fatfs_of(vn);
    struct fnode *fn = fnode(vn);
    if (size > FAT_FILE_MAX) return -EFBIG;
    mutex_lock(&fs->lock);
    int error = fat_begin(fs);
    if (!error && size > vn->size) {
        u64 before = vn->size;
        error = room_for(fs, vn, size) ? fill_gap(fs, vn, size) : -ENOSPC;
        if (error) cut_back(fs, fn, before);
        else error = finish_write(fs, vn, (u32)size);
    } else if (!error) {
        /* The entry first: after a crash it must not point to free clusters. */
        u32 first = fn->first;
        if (!size) fn->first = 0;
        error = finish_write(fs, vn, (u32)size);
        fn->first = first;
        if (!error) error = fat_node_cut(fs, fn, (u32)DIV_ROUND_UP(size, (u64)fs->cluster_size));
    }
    mutex_unlock(&fs->lock);
    return error;
}

static int fat_setattr(struct vnode *vn, const struct vattr *attr)
{
    struct fatfs *fs = fatfs_of(vn);
    struct fnode *fn = fnode(vn);
    if (((attr->mask & ATTR_UID) && attr->uid != fs->uid) ||
        ((attr->mask & ATTR_GID) && attr->gid != fs->gid))
        return -EPERM;                  /* owners come from the mount options */
    if (fn->root) return 0;
    mutex_lock(&fs->lock);
    int error = fat_begin(fs);
    if (!error) {
        /* Of the permissions only "nobody may write" can be stored. */
        if ((attr->mask & ATTR_MODE) && !S_ISDIR(vn->mode))
            fn->de.attr = (u8)((fn->de.attr & ~FAT_ATTR_RO) |
                               (attr->mode & 0222 ? 0 : FAT_ATTR_RO));
        if (attr->mask & ATTR_MTIME) fat_from_unix(attr->mtime, &fn->de.mdate, &fn->de.mtime, NULL);
        u16 ignored;
        if (attr->mask & ATTR_ATIME) fat_from_unix(attr->atime, &fn->de.adate, &ignored, NULL);
        mirror(fs, vn);
        error = fat_entry_store(fs, fn);
    }
    mutex_unlock(&fs->lock);
    return error;
}
static int fat_fsync(struct vnode *vn)
{
    struct fatfs *fs = fatfs_of(vn);
    return fs->mnt->type->sync(fs->mnt);
}

const struct vnode_ops fat_dir_ops = {
    .lookup = fat_lookup,
    .create = fat_create,
    .mkdir = fat_mkdir,
    .unlink = fat_unlink,
    .rmdir = fat_rmdir,
    .rename = fat_rename,
    .readdir = fat_readdir,
    .setattr = fat_setattr,
    .fsync = fat_fsync,
    .evict = fat_evict,
};
const struct vnode_ops fat_file_ops = {
    .read = fat_read,
    .write = fat_write,
    .truncate = fat_truncate,
    .setattr = fat_setattr,
    .fsync = fat_fsync,
    .evict = fat_evict,
};
