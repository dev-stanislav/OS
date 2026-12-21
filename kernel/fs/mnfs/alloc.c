/* Block and inode allocation in the group bitmaps. */
#define LOG_CHANNEL "mnfs"
#include "mnfs.h"

#include <kernel/log.h>
#include <kernel/string.h>

static inline bool test_bit(const u8 *map, u32 bit) { return map[bit / 8] >> (bit % 8) & 1; }
static inline void set_bit(u8 *map, u32 bit) { map[bit / 8] |= (u8)(1u << (bit % 8)); }
static inline void clear_bit(u8 *map, u32 bit) { map[bit / 8] &= (u8)~(1u << (bit % 8)); }

/* First clear bit in [from, end), or end. */
static u32 next_clear(const u8 *map, u32 from, u32 end)
{
    while (from < end) {
        if (from % 64 == 0) {
            const u64 *w = (const u64 *)map + from / 64;
            while (from + 64 <= end && *w == UINT64_MAX) from += 64, w++;
            if (from >= end) break;
        }
        if (!test_bit(map, from)) return from;
        from++;
    }
    return end;
}
/* Length of the run of clear bits at `from`, at most max. */
static u32 clear_run(const u8 *map, u32 from, u32 end, u32 max)
{
    u32 n = 0;
    if (max > end - from) max = end - from;
    while (n < max && !test_bit(map, from + n)) n++;
    return n;
}

static struct buf *group_table_op(struct mnfs *fs, u32 g, struct mnfs_group **gd)
{
    struct buf *b = op_read(fs, fs->sb.group_table + g / GROUPS_PER_BLOCK, META_GROUPS, 0);
    if (!IS_ERR(b)) *gd = (struct mnfs_group *)b->data + g % GROUPS_PER_BLOCK;
    return b;
}

/* Best run for `want` blocks in one group: the goal itself, a run that is long
 * enough, or the longest one. */
static u32 search_group(const u8 *map, u32 first, u32 end, u32 goal, u32 want, u32 *found)
{
    u32 best = 0;
    if (goal >= first && goal < end) {
        best = clear_run(map, goal, end, want);
        *found = goal;
        if (best) return best;          /* contiguity beats length */
    } else {
        goal = first;
    }
    u32 start = goal, stop = end;
    for (int pass = 0; pass < 2; pass++) {
        for (u32 at = start; (at = next_clear(map, at, stop)) < stop;) {
            u32 n = clear_run(map, at, stop, want);
            if (n > best) best = n, *found = at;
            if (best == want) return best;
            at += n;
        }
        start = first;
        stop = goal;
    }
    return best;
}

int blocks_alloc(struct mnfs *fs, u64 goal, u32 want, u64 *start, u32 *got)
{
    if (goal >= fs->sb.total_blocks) goal = 0;
    u32 g = (u32)(goal / MNFS_GROUP_BLOCKS), groups = fs->sb.group_count;
    bool damaged = false;
    for (u32 i = 0; i < groups; i++, g = g + 1 == groups ? 0 : g + 1) {
        if (!fs->groups[g].free_blocks) continue;
        struct buf *b = meta_read(fs, group_bitmap(fs, g), META_BLOCK_BITMAP, 0);
        if (IS_ERR(b)) {                /* do without this group */
            if (PTR_ERR(b) != -EUCLEAN) return PTR_ERR(b);
            damaged = true;
            continue;
        }
        u32 found = 0, first = (u32)(group_data(fs, g) - group_start(g));
        u32 end = (u32)(group_end(fs, g) - group_start(g));
        u32 n = search_group(b->data, first, end, i ? 0 : (u32)(goal % MNFS_GROUP_BLOCKS), want,
                             &found);
        if (!n) {
            brelse(b);
            mnfs_complain(fs, "group %u has no free blocks, %u expected", g,
                          fs->groups[g].free_blocks);
            damaged = true;
            continue;
        }
        n = MIN(n, fs->groups[g].free_blocks);
        int error = op_write(fs, b, META_BLOCK_BITMAP);
        brelse(b);
        if (error) return error;
        struct mnfs_group *gd;
        struct buf *table = group_table_op(fs, g, &gd);
        if (IS_ERR(table)) return PTR_ERR(table);
        for (u32 k = 0; k < n; k++) set_bit(b->data, found + k);
        gd->free_blocks -= n;
        fs->groups[g].free_blocks -= n;
        fs->free_blocks -= n;
        *start = group_start(g) + found;
        *got = n;
        return 0;
    }
    return damaged ? -EUCLEAN : -ENOSPC;
}

/* Blocks stay marked until the transaction commits (rule 1 in MNFS.md). */
int blocks_free(struct mnfs *fs, u64 start, u32 count, bool meta)
{
    u32 g = (u32)(start / MNFS_GROUP_BLOCKS), bit = (u32)(start % MNFS_GROUP_BLOCKS);
    if (!count || start < group_data(fs, g) || count > group_end(fs, g) - start) goto bad;
    struct mnfs_group *gd;
    struct buf *table = group_table_op(fs, g, &gd);
    if (IS_ERR(table)) return PTR_ERR(table);
    struct buf *b = op_read(fs, group_bitmap(fs, g), META_BLOCK_BITMAP, 0);
    if (IS_ERR(b)) return PTR_ERR(b);
    for (u32 i = 0; i < count; i++)
        if (!test_bit(b->data, bit + i)) goto bad;
    if (fs->freed.count) {
        const struct run *last = &fs->freed.v[fs->freed.count - 1];
        if (start < last->start + last->count && last->start < start + count) goto bad;
    }
    int error = run_add(&fs->freed, start, count, meta);
    if (error) return error;
    fs->freed_blocks += count;
    if (meta) fs->revokes += count;
    return 0;
bad:
    mnfs_complain(fs, "freeing blocks %llu+%u that are not in use", (unsigned long long)start,
                  count);
    return -EUCLEAN;
}

static void forget_cached(struct mnfs *fs, u64 block)
{
    struct buf *b = bfind(fs->bd, block);
    if (!b) return;
    struct txbuf *tx = b->owner;
    bforget(b);
    if (tx) tx->op = UINT64_MAX;        /* marks it for removal below */
    brelse(b);
}
void blocks_release_freed(struct mnfs *fs)
{
    for (u32 i = 0; i < fs->freed.count; i++) {
        const struct run *r = &fs->freed.v[i];
        u32 g = (u32)(r->start / MNFS_GROUP_BLOCKS), bit = (u32)(r->start % MNFS_GROUP_BLOCKS);
        /* blocks_free() has put both blocks into the transaction. */
        struct buf *map = bfind(fs->bd, group_bitmap(fs, g));
        struct buf *table = bfind(fs->bd, fs->sb.group_table + g / GROUPS_PER_BLOCK);
        ASSERT(map && map->owner && table && table->owner);
        struct mnfs_group *gd = (struct mnfs_group *)table->data + g % GROUPS_PER_BLOCK;
        u32 cleared = 0;
        for (u32 k = 0; k < r->count; k++) {
            if (!test_bit(map->data, bit + k)) continue;
            clear_bit(map->data, bit + k);
            cleared++;
            forget_cached(fs, r->start + k);
        }
        if (cleared != r->count)
            mnfs_complain(fs, "blocks %llu+%u were freed twice", (unsigned long long)r->start,
                          r->count);
        gd->free_blocks += cleared;
        fs->groups[g].free_blocks += cleared;
        fs->free_blocks += cleared;
        brelse(map);
        brelse(table);
    }
    struct txbuf *tx, *tmp;
    list_for_each_safe(tx, tmp, &fs->tx_bufs, node)
        if (tx->op == UINT64_MAX) tx_forget(fs, tx->b);
}

/* --- Inodes ----------------------------------------------------------------------------- */
/* Files stay near their directory, new directories go to the emptiest group. */
static u32 choose_group(const struct mnfs *fs, u32 parent, bool dir)
{
    u32 g = parent ? (parent - 1) / fs->sb.inodes_per_group : 0;
    if (!dir) return g;
    u32 best = g;
    for (u32 i = 0; i < fs->sb.group_count; i++) {
        const struct group_info *a = &fs->groups[i], *b = &fs->groups[best];
        if (a->free_inodes && a->free_blocks / 2 > b->free_blocks) best = i;
    }
    return best;
}

int inode_alloc(struct mnfs *fs, u32 parent, bool dir, u32 *ino)
{
    u32 g = choose_group(fs, parent, dir), per_group = fs->sb.inodes_per_group;
    bool damaged = false;
    for (u32 i = 0; i < fs->sb.group_count; i++, g = g + 1 == fs->sb.group_count ? 0 : g + 1) {
        if (!fs->groups[g].free_inodes) continue;
        struct buf *b = meta_read(fs, group_bitmap(fs, g) + 1, META_INODE_BITMAP, 0);
        if (IS_ERR(b)) {
            if (PTR_ERR(b) != -EUCLEAN) return PTR_ERR(b);
            damaged = true;
            continue;
        }
        u32 bit = next_clear(b->data, 0, per_group);
        int error = bit < per_group ? op_write(fs, b, META_INODE_BITMAP) : -EUCLEAN;
        brelse(b);
        if (error) return error;
        struct mnfs_group *gd;
        struct buf *table = group_table_op(fs, g, &gd);
        if (IS_ERR(table)) return PTR_ERR(table);
        set_bit(b->data, bit);
        gd->free_inodes--;
        gd->directories += dir;
        group_reload(fs, table->block, table);
        *ino = g * per_group + bit + 1;
        return 0;
    }
    return damaged ? -EUCLEAN : -ENOSPC;
}

int inode_free(struct mnfs *fs, u32 ino, bool dir)
{
    u32 g = (ino - 1) / fs->sb.inodes_per_group, bit = (ino - 1) % fs->sb.inodes_per_group;
    struct mnfs_group *gd;
    struct buf *table = group_table_op(fs, g, &gd);
    if (IS_ERR(table)) return PTR_ERR(table);
    struct buf *b = op_read(fs, group_bitmap(fs, g) + 1, META_INODE_BITMAP, 0);
    if (IS_ERR(b)) return PTR_ERR(b);
    if (!test_bit(b->data, bit) || (dir && !gd->directories)) {
        mnfs_complain(fs, "freeing inode %u that is not in use", ino);
        return -EUCLEAN;
    }
    clear_bit(b->data, bit);
    gd->free_inodes++;
    gd->directories -= dir;
    group_reload(fs, table->block, table);
    return 0;
}
