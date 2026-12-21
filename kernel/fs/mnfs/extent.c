/* Extent trees: which disk blocks hold which part of a file. */
#define LOG_CHANNEL "mnfs"
#include "mnfs.h"

#include <kernel/log.h>
#include <kernel/string.h>

/* One level of a tree: the payload of an inode or an extent node. */
struct level {
    struct buf *b;                      /* NULL: the inode */
    struct mnfs_extent *e;              /* struct mnfs_index has the same key */
    u16 *count;
    u32 max;
};
static struct mnfs_index *index_of(const struct level *l) { return (struct mnfs_index *)l->e; }

static struct level root_level(struct vnode *vn)
{
    struct mnfs_inode *di = &mnode(vn)->di;
    return (struct level){NULL, di->extents, &di->count, MNFS_INODE_ENTRIES};
}
static struct level node_level(struct buf *b)
{
    struct mnfs_node *n = (struct mnfs_node *)b->data;
    return (struct level){b, n->extents, &n->count, MNFS_NODE_ENTRIES};
}

/* Blocks that files may own: inside one group, behind its metadata. */
static bool range_valid(const struct mnfs *fs, u64 start, u32 count)
{
    if (!count || start >= fs->sb.total_blocks - 1) return false;
    u32 g = (u32)(start / MNFS_GROUP_BLOCKS);
    u64 end = MIN(group_end(fs, g), fs->sb.total_blocks - 1);   /* backup superblock */
    return start >= group_data(fs, g) && count <= end - start;
}
bool extents_valid(const struct mnfs *fs, const struct mnfs_extent *e, u32 count, bool leaf)
{
    u64 next = 0;
    for (u32 i = 0; i < count; i++) {
        if (e[i].logical < next) return false;
        if (leaf) {
            next = (u64)e[i].logical + e[i].count;
            if (next > MNFS_MAX_BLOCKS || !range_valid(fs, e[i].start, e[i].count)) return false;
        } else {
            next = (u64)e[i].logical + 1;
            if (e[i].count || !range_valid(fs, e[i].start, 1)) return false;
        }
    }
    return true;
}

/* Last entry with logical <= key, or -1. */
static s32 search(const struct level *l, u32 key)
{
    s32 lo = 0, hi = *l->count;
    while (lo < hi) {
        s32 mid = (lo + hi) / 2;
        if (l->e[mid].logical <= key) lo = mid + 1;
        else hi = mid;
    }
    return lo - 1;
}

/* Read a child and check its place in the tree. */
static struct buf *read_child(struct mnfs *fs, struct vnode *vn, const struct level *parent,
                              u32 index, u32 level, bool write)
{
    u64 block = index_of(parent)[index].block;
    struct buf *b = write ? op_read(fs, block, META_EXTENTS, (u32)vn->ino)
                          : meta_read(fs, block, META_EXTENTS, (u32)vn->ino);
    if (IS_ERR(b)) return b;
    const struct mnfs_node *n = (const struct mnfs_node *)b->data;
    if (n->level == level && n->extents[0].logical >= parent->e[index].logical) return b;
    mnfs_complain(fs, "extent tree of inode %llu", (unsigned long long)vn->ino);
    if (!write) brelse(b);
    return ERR_PTR(-EUCLEAN);
}

int extent_find(struct mnfs *fs, struct vnode *vn, u32 logical, struct mnfs_extent *out)
{
    struct level l = root_level(vn);
    struct buf *held = NULL;
    u64 end = MNFS_MAX_BLOCKS;          /* where a hole at `logical` ends at most */
    s32 i;
    for (u32 depth = mnode(vn)->di.depth;; depth--) {
        i = search(&l, logical);
        if (i + 1 < *l.count) end = MIN(end, (u64)l.e[i + 1].logical);
        if (!depth || i < 0) break;
        struct buf *b = read_child(fs, vn, &l, (u32)i, depth - 1, false);
        if (held) brelse(held);
        if (IS_ERR(b)) return PTR_ERR(b);
        held = b;
        l = node_level(b);
    }
    *out = (struct mnfs_extent){logical, (u32)(end - logical), 0};
    if (i >= 0) {
        u32 offset = logical - l.e[i].logical;
        if (offset < l.e[i].count) {
            out->start = l.e[i].start + offset;
            out->count = l.e[i].count - offset;
        }
    }
    if (held) brelse(held);
    return 0;
}

static void insert_entry(struct level *l, u32 at, struct mnfs_extent entry)
{
    memmove(&l->e[at + 1], &l->e[at], (*l->count - at) * sizeof(entry));
    l->e[at] = entry;
    ++*l->count;
}

static struct buf *new_node(struct mnfs *fs, struct vnode *vn, u32 level)
{
    u64 block;
    u32 got;
    /* Away from the data, which likes to stay contiguous. */
    u32 g = (u32)((vn->ino - 1) / fs->sb.inodes_per_group);
    int error = blocks_alloc(fs, group_data(fs, g), 1, &block, &got);
    if (error) return ERR_PTR(error);
    struct buf *b = op_new(fs, block, META_EXTENTS);
    if (IS_ERR(b)) return b;
    struct mnfs_node *n = (struct mnfs_node *)b->data;
    n->h.magic = MNFS_EXTENT_MAGIC;
    n->h.block = block;
    n->ino = (u32)vn->ino;
    n->level = (u16)level;
    mnode(vn)->di.blocks++;
    return b;
}

/* The common case: the new blocks continue a neighbouring extent. */
static int try_merge(struct mnfs *fs, struct vnode *vn, const struct mnfs_extent *ext, bool *merged)
{
    struct level l = root_level(vn);
    struct buf *held = NULL;
    int error = 0;
    s32 i;
    for (u32 depth = mnode(vn)->di.depth;; depth--) {
        i = search(&l, ext->logical);
        if (!depth || i < 0) break;
        struct buf *b = read_child(fs, vn, &l, (u32)i, depth - 1, false);
        if (held) brelse(held);
        if (IS_ERR(b)) return PTR_ERR(b);
        held = b;
        l = node_level(b);
    }
    if (i >= 0 && l.e[i].count) {
        struct mnfs_extent *e = &l.e[i];
        if ((u64)e->logical + e->count > ext->logical) {
            error = -EUCLEAN;           /* the caller found a hole here before */
        } else if (e->logical + e->count == ext->logical && e->start + e->count == ext->start) {
            error = held ? op_write(fs, held, META_EXTENTS) : 0;
            if (!error) e->count += ext->count;
            *merged = !error;
        }
    }
    if (held) brelse(held);
    return error;
}

/* Insert with splits on the way down, so a parent always has room. */
int extent_insert(struct mnfs *fs, struct vnode *vn, const struct mnfs_extent *ext)
{
    struct mnfs_inode *di = &mnode(vn)->di;
    bool merged = false;
    int error = try_merge(fs, vn, ext, &merged);
    if (error || merged) return error;

    struct level l = root_level(vn);
    if (di->count == MNFS_INODE_ENTRIES) {
        if (di->depth == MNFS_MAX_DEPTH) return -EFBIG;
        struct buf *b = new_node(fs, vn, di->depth);
        if (IS_ERR(b)) return PTR_ERR(b);
        struct level child = node_level(b);
        memcpy(child.e, l.e, sizeof(di->extents));
        *child.count = di->count;
        memset(l.e, 0, sizeof(di->extents));
        di->index[0] = (struct mnfs_index){child.e[0].logical, 0, b->block};
        di->count = 1;
        di->depth++;
    }
    for (u32 depth = di->depth; depth; depth--) {
        s32 i = search(&l, ext->logical);
        if (i < 0) l.e[i = 0].logical = ext->logical;   /* before everything */
        struct buf *b = read_child(fs, vn, &l, (u32)i, depth - 1, true);
        if (IS_ERR(b)) return PTR_ERR(b);
        struct level child = node_level(b);
        if (*child.count == child.max) {
            /* Appending leaves full nodes behind, otherwise split in halves. */
            u32 keep = ext->logical > child.e[child.max - 1].logical ? child.max - 1
                                                                     : child.max / 2;
            struct buf *right = new_node(fs, vn, depth - 1);
            if (IS_ERR(right)) return PTR_ERR(right);
            struct level r = node_level(right);
            memcpy(r.e, &child.e[keep], (child.max - keep) * sizeof(*r.e));
            memset(&child.e[keep], 0, (child.max - keep) * sizeof(*r.e));
            *r.count = (u16)(child.max - keep);
            *child.count = (u16)keep;
            insert_entry(&l, (u32)i + 1, (struct mnfs_extent){r.e[0].logical, 0, right->block});
            if (ext->logical >= r.e[0].logical) child = r;
        }
        l = child;
    }
    s32 i = search(&l, ext->logical);
    insert_entry(&l, (u32)(i + 1), *ext);
    return 0;
}

#define CUT_EXTENTS 16                  /* per operation */
#define CUT_META_BLOCKS 64              /* directory blocks need a revoke each */

/* Free blocks from the end of the file down to `from`, a bounded amount per
 * call.  The caller stores the inode. */
int extent_cut(struct mnfs *fs, struct vnode *vn, u32 from, bool *more)
{
    struct mnfs_inode *di = &mnode(vn)->di;
    struct level path[MNFS_MAX_DEPTH + 1];
    u32 depth = di->depth;
    *more = false;
    path[depth] = root_level(vn);
    if (!di->count) return 0;
    for (u32 d = depth; d; d--) {
        struct buf *b = read_child(fs, vn, &path[d], *path[d].count - 1u, d - 1, true);
        if (IS_ERR(b)) return PTR_ERR(b);
        path[d - 1] = node_level(b);
    }
    bool meta = S_ISDIR(di->mode), done = false;
    for (u32 budget = CUT_EXTENTS; *path[0].count && !done; budget--) {
        struct mnfs_extent *e = &path[0].e[*path[0].count - 1];
        u64 end = (u64)e->logical + e->count;
        if (end <= from) break;
        if (!budget) {
            *more = true;
            return 0;
        }
        u32 n = e->logical >= from ? e->count : (u32)(end - from);
        if (meta && n > CUT_META_BLOCKS) {
            n = CUT_META_BLOCKS;
            *more = done = true;
        }
        if (di->blocks < n) return -EUCLEAN;
        int error = blocks_free(fs, e->start + e->count - n, n, meta);
        if (error) return error;
        di->blocks -= n;
        e->count -= n;
        if (!e->count) {
            memset(e, 0, sizeof(*e));
            --*path[0].count;
        } else if (!*more) {
            done = true;
        }
    }
    /* Remove empty nodes upwards; a tree without entries has depth 0. */
    u32 d = 0;
    for (; d < depth && !*path[d].count; d++) {
        if (!di->blocks) return -EUCLEAN;
        int error = blocks_free(fs, path[d].b->block, 1, true);
        if (error) return error;
        di->blocks--;
        memset(&path[d + 1].e[--*path[d + 1].count], 0, sizeof(struct mnfs_extent));
        *more = true;                   /* look at the previous leaf */
    }
    if (!di->count) {
        di->depth = 0;
        *more = false;
    }
    return 0;
}
