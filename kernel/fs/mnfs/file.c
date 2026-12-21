/* Contents of regular files and symbolic links. */
#define LOG_CHANNEL "mnfs"
#include "mnfs.h"

#include <kernel/log.h>
#include <kernel/sched.h>
#include <kernel/string.h>

#define CHUNK_BLOCKS 64                 /* per operation */
#define CHUNK_EXTENTS 8
#define READ_WINDOW 32
#define ATIME_AGE (24 * 3600 * (s64)NSEC_PER_SEC)

/* --- Reading ----------------------------------------------------------------------- */
static ssize_t read_blocks(struct mnfs *fs, struct vnode *vn, u8 *buf, size_t n, u64 pos)
{
    struct mnode *mi = mnode(vn);
    struct mnfs_extent ext = {0};
    size_t done = 0;
    bool sequential = mi->next_read == (u32)(pos / MNFS_BLOCK);
    while (done < n) {
        u32 logical = (u32)(pos / MNFS_BLOCK), offset = (u32)(pos % MNFS_BLOCK);
        size_t part = MIN(n - done, (size_t)(MNFS_BLOCK - offset));
        if (!ext.count) {
            int error = extent_find(fs, vn, logical, &ext);
            if (error) return done ? (ssize_t)done : error;
        }
        if (!ext.start) {
            memset(buf + done, 0, part);
        } else {
            struct buf *b = bfind(fs->bd, ext.start);
            if (!b || !b->valid) {
                if (b) brelse(b);
                u64 want = (offset + (n - done) + MNFS_BLOCK - 1) / MNFS_BLOCK;
                if (sequential) want = MAX(want, (u64)READ_WINDOW);
                u64 left = (vn->size - (pos - offset) + MNFS_BLOCK - 1) / MNFS_BLOCK;
                want = MIN(MIN(want, left), MIN((u64)ext.count, (u64)READ_WINDOW));
                if (want > 1) breadahead(fs->bd, ext.start, (u32)want);
                b = bread(fs->bd, ext.start);
                if (IS_ERR(b)) return done ? (ssize_t)done : PTR_ERR(b);
            }
            memcpy(buf + done, b->data + offset, part);
            brelse(b);
            ext.start++;
        }
        ext.logical++;
        ext.count--;
        done += part;
        pos += part;
    }
    mi->next_read = (u32)(pos / MNFS_BLOCK);
    return (ssize_t)done;
}

/* "relatime": reading rarely causes writes, yet "was it read since it was
 * modified" stays answerable. */
static void touch(struct mnfs *fs, struct vnode *vn)
{
    struct mnode *mi = mnode(vn);
    s64 now = realtime_ns();
    if (fs->readonly || (mi->di.atime > mi->di.mtime && now - mi->di.atime < ATIME_AGE)) return;
    int error;
    do {
        error = op_begin(fs, vn, NULL, NULL, NULL);
        if (error) continue;
        mi->di.atime = MAX(now, mi->di.mtime + 1);
        error = inode_store(fs, vn);
    } while (op_end(fs, &error));
}

ssize_t mnfs_read(struct vnode *vn, void *buf, size_t n, u64 pos)
{
    struct mnfs *fs = mnfs_of(vn);
    struct mnode *mi = mnode(vn);
    if (pos >= vn->size || !n) return 0;
    if (n > vn->size - pos) n = (size_t)(vn->size - pos);
    if (n > INTPTR_MAX) n = INTPTR_MAX;
    ssize_t done = (ssize_t)n;
    if (mi->di.flags & MNFS_INLINE) memcpy(buf, mi->di.data + pos, n);
    else done = read_blocks(fs, vn, buf, n, pos);
    if (done > 0) touch(fs, vn);
    return done;
}

ssize_t mnfs_readlink(struct vnode *vn, char *buf, size_t size)
{
    size_t n = (size_t)MIN((u64)size, vn->size);
    if (!(mnode(vn)->di.flags & MNFS_INLINE)) return read_blocks(mnfs_of(vn), vn, (u8 *)buf, n, 0);
    memcpy(buf, mnode(vn)->di.data, n);
    return (ssize_t)n;
}

/* --- Writing (inside an operation) ---------------------------------------------------- */
static int alloc_extent(struct mnfs *fs, struct vnode *vn, u32 logical, u32 want,
                        struct mnfs_extent *ext)
{
    u32 g = (u32)((vn->ino - 1) / fs->sb.inodes_per_group);
    u64 goal = 0;
    if (logical) {                      /* continue where the file ends */
        struct mnfs_extent before;
        int error = extent_find(fs, vn, logical - 1, &before);
        if (error) return error;
        if (before.start) goal = before.start + 1;
    }
    if (!goal) {
        goal = fs->next_alloc;
        if (goal / MNFS_GROUP_BLOCKS != g) goal = group_data(fs, g);
    }
    int error = blocks_alloc(fs, goal, want, &ext->start, &ext->count);
    if (error) return error;
    ext->logical = logical;
    fs->next_alloc = ext->start + ext->count;
    mnode(vn)->di.blocks += ext->count;
    return 0;
}

/* The contents move from the inode to a block of their own. */
static int leave_inline(struct mnfs *fs, struct vnode *vn)
{
    struct mnfs_inode *di = &mnode(vn)->di;
    u8 data[MNFS_PAYLOAD];
    memcpy(data, di->data, sizeof(data));
    memset(di->data, 0, sizeof(di->data));
    di->flags &= ~(u32)MNFS_INLINE;
    if (!di->size) return 0;
    struct mnfs_extent ext;
    int error = alloc_extent(fs, vn, 0, 1, &ext);
    if (!error) error = extent_insert(fs, vn, &ext);
    if (error) return error;
    struct buf *b = bget(fs->bd, ext.start);
    if (IS_ERR(b)) return PTR_ERR(b);
    memset(b->data, 0, MNFS_BLOCK);
    memcpy(b->data, data, sizeof(data));
    op_data(fs, b);
    brelse(b);
    return 0;
}

/* Before the file grows: what is behind its end in the last block is garbage. */
static int clear_tail(struct mnfs *fs, struct vnode *vn)
{
    u64 size = mnode(vn)->di.size;
    u32 offset = (u32)(size % MNFS_BLOCK);
    struct mnfs_extent ext;
    if (!offset) return 0;
    int error = extent_find(fs, vn, (u32)(size / MNFS_BLOCK), &ext);
    if (error || !ext.start) return error;
    struct buf *b = bread(fs->bd, ext.start);
    if (IS_ERR(b)) return PTR_ERR(b);
    memset(b->data + offset, 0, MNFS_BLOCK - offset);
    op_data(fs, b);
    brelse(b);
    return 0;
}

int file_write_op(struct mnfs *fs, struct vnode *vn, const void *buf, size_t n, u64 pos,
                  size_t *done)
{
    struct mnfs_inode *di = &mnode(vn)->di;
    int error = 0;
    *done = 0;
    if (di->flags & MNFS_INLINE) {
        if (pos + n <= MNFS_PAYLOAD) {
            memcpy(di->data + pos, buf, n);
            *done = n;
            goto finish;
        }
        error = leave_inline(fs, vn);
        if (error) return error;
    }
    if (pos > di->size) {
        error = clear_tail(fs, vn);
        if (error) return error;
    }
    n = MIN(n, (size_t)(CHUNK_BLOCKS * MNFS_BLOCK - pos % MNFS_BLOCK));
    for (u32 extents = 0; *done < n && extents < CHUNK_EXTENTS; extents++) {
        u32 logical = (u32)((pos + *done) / MNFS_BLOCK);
        struct mnfs_extent ext;
        error = extent_find(fs, vn, logical, &ext);
        if (error) return error;
        bool fresh = !ext.start;
        if (fresh) {
            u32 want = (u32)((pos + n - 1) / MNFS_BLOCK) - logical + 1;
            error = alloc_extent(fs, vn, logical, MIN(want, ext.count), &ext);
            if (error == -ENOSPC && *done) break;       /* keep what did fit */
            if (!error) error = extent_insert(fs, vn, &ext);
            if (error) return error;
        }
        for (; ext.count && *done < n; ext.count--, ext.start++) {
            u32 offset = (u32)((pos + *done) % MNFS_BLOCK);
            u32 part = (u32)MIN(n - *done, (size_t)(MNFS_BLOCK - offset));
            bool whole = part == MNFS_BLOCK;
            struct buf *b = fresh || whole ? bget(fs->bd, ext.start) : bread(fs->bd, ext.start);
            if (IS_ERR(b)) return PTR_ERR(b);
            if (fresh && !whole) memset(b->data, 0, MNFS_BLOCK);
            memcpy(b->data + offset, (const u8 *)buf + *done, part);
            op_data(fs, b);
            brelse(b);
            *done += part;
        }
    }
finish:
    di->size = MAX(di->size, pos + *done);
    di->mtime = di->ctime = realtime_ns();
    return inode_store(fs, vn);
}

ssize_t mnfs_write(struct vnode *vn, const void *buf, size_t n, u64 pos)
{
    struct mnfs *fs = mnfs_of(vn);
    size_t total = 0;
    if (pos >= MNFS_MAX_SIZE) return -EFBIG;
    if (n > MNFS_MAX_SIZE - pos) n = (size_t)(MNFS_MAX_SIZE - pos);
    if (n > INTPTR_MAX) n = INTPTR_MAX;
    while (total < n) {
        size_t done = 0;
        int error;
        do {
            error = op_begin(fs, vn, NULL, NULL, NULL);
            if (!error)
                error = file_write_op(fs, vn, (const u8 *)buf + total, n - total, pos + total, &done);
        } while (op_end(fs, &error));
        if (error) return total ? (ssize_t)total : error;
        total += done;
        cond_resched();
    }
    return (ssize_t)total;
}

static int truncate_op(struct mnfs *fs, struct vnode *vn, u64 size, bool *more)
{
    struct mnfs_inode *di = &mnode(vn)->di;
    int error;
    if ((di->flags & MNFS_INLINE) && size > MNFS_PAYLOAD) {
        error = leave_inline(fs, vn);
        if (error) return error;
    }
    if (di->flags & MNFS_INLINE) {
        if (size < di->size) memset(di->data + size, 0, (size_t)(di->size - size));
    } else if (size > di->size) {
        error = clear_tail(fs, vn);
        if (error) return error;
    } else {
        error = extent_cut(fs, vn, (u32)((size + MNFS_BLOCK - 1) / MNFS_BLOCK), more);
        if (error) return error;
        /* The rest is freed in further transactions, even after a crash. */
        if (*more) {
            error = orphan_add(fs, vn);
            if (error) return error;
        } else if (!size) {
            di->flags |= MNFS_INLINE;   /* a small file may follow */
        }
    }
    di->size = size;
    di->mtime = di->ctime = realtime_ns();
    return inode_store(fs, vn);
}
int mnfs_truncate(struct vnode *vn, u64 size)
{
    struct mnfs *fs = mnfs_of(vn);
    int error;
    bool more;
    if (size > MNFS_MAX_SIZE) return -EFBIG;
    do {
        more = false;
        error = op_begin(fs, vn, NULL, NULL, NULL);
        if (!error) error = truncate_op(fs, vn, size, &more);
    } while (op_end(fs, &error));
    return !error && more ? inode_trim(fs, vn) : error;
}
