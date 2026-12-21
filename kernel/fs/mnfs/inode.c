/* Inodes: loading, storing, deletion, the orphan table. */
#define LOG_CHANNEL "mnfs"
#include "mnfs.h"

#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/time.h>

static bool ino_valid(const struct mnfs *fs, u64 ino)
{
    return ino >= 1 && ino <= (u64)fs->sb.group_count * fs->sb.inodes_per_group;
}
static u64 ino_block(const struct mnfs *fs, u32 ino, u32 *index)
{
    u32 g = (ino - 1) / fs->sb.inodes_per_group, i = (ino - 1) % fs->sb.inodes_per_group;
    *index = i % INODES_PER_BLOCK;
    return group_bitmap(fs, g) + 2 + i / INODES_PER_BLOCK;
}
static u32 inode_crc(const struct mnfs *fs, u32 ino, const struct mnfs_inode *di)
{
    static const u32 zero;
    u32 crc = crc32c(crc32c(fs->seed, &ino, 4), &zero, 4);
    return crc32c(crc, (const u8 *)di + 4, sizeof(*di) - 4);
}

static bool inode_valid(const struct mnfs *fs, const struct mnfs_inode *di)
{
    u32 type = di->mode & S_IFMT;
    if ((di->mode & ~(u32)(S_IFMT | 07777)) || (di->flags & ~(u32)MNFS_INLINE)) return false;
    if (di->size > MNFS_MAX_SIZE || di->blocks >= fs->sb.total_blocks) return false;
    if (di->flags & MNFS_INLINE)
        return (type == S_IFREG || type == S_IFLNK) && di->size <= MNFS_PAYLOAD && !di->count &&
               !di->depth && !di->blocks;
    if (di->count > MNFS_INODE_ENTRIES || di->depth > MNFS_MAX_DEPTH || (di->depth && !di->count))
        return false;
    if (!extents_valid(fs, di->extents, di->count, !di->depth)) return false;
    switch (type) {
    case S_IFREG: return true;
    case S_IFLNK: return di->size > 0 && di->size < MNFS_BLOCK;
    case S_IFDIR: return di->size && di->size % MNFS_BLOCK == 0 && di->size >> 32 == 0;
    case S_IFCHR: case S_IFBLK: case S_IFIFO: case S_IFSOCK: return !di->count && !di->size;
    default: return false;
    }
}

void inode_mirror(struct vnode *vn)
{
    const struct mnfs_inode *di = &mnode(vn)->di;
    vn->mode = di->mode;
    vn->nlink = di->nlink;
    vn->uid = di->uid;
    vn->gid = di->gid;
    vn->size = di->size;
    vn->blocks = di->blocks * (MNFS_BLOCK / 512);
    vn->rdev = di->rdev;
    vn->atime = di->atime;
    vn->mtime = di->mtime;
    vn->ctime = di->ctime;
    vn->btime = di->btime;
}
void inode_init_vnode(struct vnode *vn)
{
    inode_mirror(vn);
    vn->ops = S_ISDIR(vn->mode) ? &mnfs_dir_ops
            : S_ISREG(vn->mode) ? &mnfs_file_ops
            : S_ISLNK(vn->mode) ? &mnfs_symlink_ops : &mnfs_special_ops;
}

static struct vnode *iget(struct mnfs *fs, u32 ino, bool orphan)
{
    bool is_new;
    if (!ino_valid(fs, ino)) {
        mnfs_complain(fs, "inode number %u", ino);
        return ERR_PTR(-EUCLEAN);
    }
    struct vnode *vn = vnode_get_or_new(fs->mnt, ino, &is_new);
    if (!vn) return ERR_PTR(-ENOMEM);
    if (IS_ERR(vn) || !is_new) return vn;
    struct mnode *mi = kzalloc(sizeof(*mi));
    int error = mi ? 0 : -ENOMEM;
    if (!error) {
        u32 index;
        struct buf *b = meta_read(fs, ino_block(fs, ino, &index), META_INODES, 0);
        if (IS_ERR(b)) {
            error = PTR_ERR(b);
        } else {
            memcpy(&mi->di, b->data + index * sizeof(mi->di), sizeof(mi->di));
            /* Changed before it was evicted: fsync() still has to commit. */
            if (b->owner) mi->tid = fs->tid;
            brelse(b);
            if (inode_crc(fs, ino, &mi->di) != mi->di.crc || !inode_valid(fs, &mi->di) ||
                (!mi->di.nlink && !orphan)) {
                mnfs_complain(fs, "inode %u", ino);
                error = -EUCLEAN;
            }
        }
    }
    if (error) {
        kfree(mi);
        vnode_abort(vn);
        return ERR_PTR(error);
    }
    mi->orphan_slot = -1;
    vn->priv = mi;
    inode_init_vnode(vn);
    vnode_ready(vn);
    return vn;
}
struct vnode *mnfs_iget(struct mnfs *fs, u32 ino) { return iget(fs, ino, false); }

/* Is a number that the bitmap calls free really free? */
int inode_check_free(struct mnfs *fs, u32 ino)
{
    u32 index;
    struct buf *b = meta_read(fs, ino_block(fs, ino, &index), META_INODES, 0);
    if (IS_ERR(b)) return PTR_ERR(b);
    const struct mnfs_inode *di = (const struct mnfs_inode *)b->data + index;
    bool used = di->mode && inode_crc(fs, ino, di) == di->crc;
    brelse(b);
    if (!used) return 0;
    mnfs_complain(fs, "inode %u is in use but marked free", ino);
    return -EUCLEAN;
}

int inode_store(struct mnfs *fs, struct vnode *vn)
{
    struct mnode *mi = mnode(vn);
    u32 index;
    struct buf *b = op_read(fs, ino_block(fs, (u32)vn->ino, &index), META_INODES, 0);
    if (IS_ERR(b)) return PTR_ERR(b);
    mi->di.crc = inode_crc(fs, (u32)vn->ino, &mi->di);
    memcpy(b->data + index * sizeof(mi->di), &mi->di, sizeof(mi->di));
    mi->tid = fs->tid;
    inode_mirror(vn);
    return 0;
}

/* --- Orphan table ---------------------------------------------------------------------- */
int orphan_add(struct mnfs *fs, struct vnode *vn)
{
    struct mnode *mi = mnode(vn);
    if (mi->orphan_slot >= 0) return 0;
    for (u32 i = 0; i < fs->sb.orphan_blocks; i++) {
        struct buf *b = meta_read(fs, fs->sb.orphan_start + i, META_ORPHANS, 0);
        if (IS_ERR(b)) return PTR_ERR(b);
        struct mnfs_orphans *o = (struct mnfs_orphans *)b->data;
        for (u32 k = 0; k < MNFS_ORPHANS; k++) {
            if (o->ino[k]) continue;
            int error = op_write(fs, b, META_ORPHANS);
            brelse(b);
            if (error) return error;
            o->ino[k] = (u32)vn->ino;
            mi->orphan_slot = (s32)(i * MNFS_ORPHANS + k);
            return 0;
        }
        brelse(b);
    }
    return -ENOSPC;                     /* thousands of deleted files still open */
}
static int clear_slot(struct mnfs *fs, u32 slot)
{
    struct buf *b = op_read(fs, fs->sb.orphan_start + slot / MNFS_ORPHANS, META_ORPHANS, 0);
    if (IS_ERR(b)) return PTR_ERR(b);
    ((struct mnfs_orphans *)b->data)->ino[slot % MNFS_ORPHANS] = 0;
    return 0;
}
int orphan_remove(struct mnfs *fs, struct vnode *vn)
{
    struct mnode *mi = mnode(vn);
    if (mi->orphan_slot < 0) return 0;
    int error = clear_slot(fs, (u32)mi->orphan_slot);
    if (!error) mi->orphan_slot = -1;
    return error;
}

/* Free the blocks after the end of the file, then leave the orphan table. */
int inode_trim(struct mnfs *fs, struct vnode *vn)
{
    int error;
    bool more;
    do {
        do {
            error = op_begin(fs, vn, NULL, NULL, NULL);
            u32 from = (u32)((mnode(vn)->di.size + MNFS_BLOCK - 1) / MNFS_BLOCK);
            if (!error) error = extent_cut(fs, vn, from, &more);
            if (!error && !more) error = orphan_remove(fs, vn);
            if (!error) error = inode_store(fs, vn);
        } while (op_end(fs, &error));
    } while (!error && more);
    return error;
}

int orphan_process(struct mnfs *fs)
{
    u32 count = 0;
    for (u32 slot = 0; slot < fs->sb.orphan_blocks * MNFS_ORPHANS; slot++) {
        struct buf *b = meta_read(fs, fs->sb.orphan_start + slot / MNFS_ORPHANS, META_ORPHANS, 0);
        if (IS_ERR(b)) return PTR_ERR(b);
        u32 ino = ((struct mnfs_orphans *)b->data)->ino[slot % MNFS_ORPHANS];
        brelse(b);
        if (!ino) continue;
        struct vnode *vn = iget(fs, ino, true);
        if (IS_ERR(vn)) {
            if (PTR_ERR(vn) != -EUCLEAN) return PTR_ERR(vn);
            continue;                   /* logged; left for fsck */
        }
        mnode(vn)->orphan_slot = (s32)slot;
        if (vn->nlink) inode_trim(fs, vn);
        vnode_put(vn);                  /* deletes it when nlink is 0 */
        count++;
    }
    if (count) kinfo("%s: cleaned up %u deleted or truncated files", fs->bd->name, count);
    return 0;
}

/* --- Deletion -------------------------------------------------------------------------------- */
static int delete_step(struct mnfs *fs, struct vnode *vn, bool *more)
{
    struct mnfs_inode *di = &mnode(vn)->di;
    if (!(di->flags & MNFS_INLINE)) {
        int error = extent_cut(fs, vn, 0, more);
        if (error || *more) return error ? error : inode_store(fs, vn);
        if (di->blocks) return -EUCLEAN;
    }
    u32 index;
    struct buf *b = op_read(fs, ino_block(fs, (u32)vn->ino, &index), META_INODES, 0);
    if (IS_ERR(b)) return PTR_ERR(b);
    /* No valid checksum: a stray reference to the number will be noticed. */
    memset(b->data + index * sizeof(*di), 0, sizeof(*di));
    int error = orphan_remove(fs, vn);
    return error ? error : inode_free(fs, (u32)vn->ino, S_ISDIR(vn->mode));
}
void mnfs_evict(struct vnode *vn)
{
    struct mnfs *fs = mnfs_of(vn);
    if (!vn->priv) return;
    if (!vn->nlink && !fs->readonly) {
        int error;
        bool more;
        do {
            do {
                more = false;
                error = op_begin(fs, vn, NULL, NULL, NULL);
                if (!error) error = delete_step(fs, vn, &more);
            } while (op_end(fs, &error));
        } while (!error && more);
        /* It stays in the orphan table and the next mount tries again. */
        if (error) kwarn("%s: cannot delete inode %llu (%d)", fs->bd->name,
                         (unsigned long long)vn->ino, error);
    }
    kfree(vn->priv);
    vn->priv = NULL;
}

/* --- Attributes ------------------------------------------------------------------------------- */
int mnfs_setattr(struct vnode *vn, const struct vattr *attr)
{
    struct mnfs *fs = mnfs_of(vn);
    int error;
    do {
        error = op_begin(fs, vn, NULL, NULL, NULL);
        if (error) continue;
        struct mnfs_inode *di = &mnode(vn)->di;
        if (attr->mask & ATTR_MODE) di->mode = (di->mode & S_IFMT) | (attr->mode & 07777);
        if (attr->mask & ATTR_UID) di->uid = attr->uid;
        if (attr->mask & ATTR_GID) di->gid = attr->gid;
        if (attr->mask & ATTR_ATIME) di->atime = attr->atime;
        if (attr->mask & ATTR_MTIME) di->mtime = attr->mtime;
        di->ctime = realtime_ns();
        error = inode_store(fs, vn);
    } while (op_end(fs, &error));
    return error;
}

int mnfs_fsync(struct vnode *vn)
{
    struct mnfs *fs = mnfs_of(vn);
    mutex_lock(&fs->lock);
    int error = 0;
    if (fs->failed) error = -EIO;
    else if (mnode(vn)->tid == fs->tid) error = journal_commit(fs);
    mutex_unlock(&fs->lock);
    return error;
}
