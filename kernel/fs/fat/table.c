/* The file allocation table and cluster chains. */
#define LOG_CHANNEL "fat"
#include "fat.h"

#include <kernel/string.h>

#define FAT32_MASK 0x0fffffffu
#define FAT32_END 0x0ffffff8u

static struct buf *fat_block(struct fatfs *fs, u32 which, u32 cluster, u32 *offset)
{
    u64 pos = fs->fat_start + which * fs->fat_bytes + (u64)cluster * (fs->wide ? 4 : 2);
    *offset = (u32)(pos % BLOCK_SIZE);
    return bread(fs->bd, pos / BLOCK_SIZE);
}
static int fat_get(struct fatfs *fs, u32 cluster, u32 *value)
{
    u32 at;
    struct buf *b = fat_block(fs, fs->active, cluster, &at);
    if (IS_ERR(b)) return (int)PTR_ERR(b);
    if (fs->wide) {
        *value = *(const u32 *)(b->data + at) & FAT32_MASK;
    } else {
        u32 v = *(const u16 *)(b->data + at);
        *value = v >= 0xfff7 ? v | 0x0fff0000 : v;      /* the FAT32 meaning */
    }
    brelse(b);
    return 0;
}
/* All copies change or none (FAT32 only). */
static int fat_set(struct fatfs *fs, u32 cluster, u32 value)
{
    struct buf *bufs[4];
    u32 at = 0, count = fs->all_fats ? fs->fats : 1;
    for (u32 i = 0; i < count; i++) {
        bufs[i] = fat_block(fs, fs->all_fats ? i : fs->active, cluster, &at);
        if (!IS_ERR(bufs[i])) continue;
        int error = (int)PTR_ERR(bufs[i]);
        while (i) brelse(bufs[--i]);
        return error;
    }
    for (u32 i = 0; i < count; i++) {
        u64 pos = fs->fat_start + (fs->all_fats ? i : fs->active) * fs->fat_bytes + cluster * 4ull;
        u32 *entry = (u32 *)(bufs[i]->data + pos % BLOCK_SIZE);
        *entry = (*entry & ~FAT32_MASK) | value;        /* the top bits are reserved */
        bdirty(bufs[i]);
        brelse(bufs[i]);
    }
    return 0;
}

int fat_next(struct fatfs *fs, u32 cluster, u32 *next)
{
    int error = fat_get(fs, cluster, next);
    if (error) return error;
    if (*next >= FAT32_END) *next = 0;
    else if (!cluster_valid(fs, *next))
        return fat_damaged(fs, "cluster %u is followed by %u", cluster, *next);
    return 0;
}

int fat_count_free(struct fatfs *fs)
{
    u32 free = 0, size = fs->wide ? 4 : 2, at;
    for (u32 c = 2; c < fs->end;) {
        u64 block = (fs->fat_start + fs->active * fs->fat_bytes + (u64)c * size) / BLOCK_SIZE;
        if (c == 2 || block % 32 == 0) breadahead(fs->bd, block, 32);
        struct buf *b = fat_block(fs, fs->active, c, &at);
        if (IS_ERR(b)) return (int)PTR_ERR(b);
        for (; at < BLOCK_SIZE && c < fs->end; at += size, c++)
            free += fs->wide ? !(*(const u32 *)(b->data + at) & FAT32_MASK)
                             : !*(const u16 *)(b->data + at);
        brelse(b);
    }
    fs->free = free;
    fs->free_known = true;
    return 0;
}

/* Freed clusters are added to a wrong count at worst: it is only a hint. */
int fat_free_chain(struct fatfs *fs, u32 first)
{
    for (u32 cluster = first, next; cluster; cluster = next) {
        int error = fat_get(fs, cluster, &next);
        if (error) return error;
        if (next < FAT32_END && !cluster_valid(fs, next))
            return fat_damaged(fs, "cluster %u is followed by %u", cluster, next);
        error = fat_set(fs, cluster, 0);
        if (error) return error;
        if (fs->free < fs->end - 2) fs->free++;
        if (cluster < fs->next) fs->next = cluster;
        if (next >= FAT32_END) break;
    }
    return 0;
}

static int find_free(struct fatfs *fs, u32 goal, u32 *cluster)
{
    if (fs->free_known && !fs->free) return -ENOSPC;
    u32 value;
    if (cluster_valid(fs, goal)) {
        int error = fat_get(fs, goal, &value);
        if (error) return error;
        if (!value) return *cluster = goal, 0;
    }
    u32 c = cluster_valid(fs, fs->next) ? fs->next : 2, left = fs->end - 2;
    while (left) {
        u32 at;
        struct buf *b = fat_block(fs, fs->active, c, &at);
        if (IS_ERR(b)) return (int)PTR_ERR(b);
        for (; at < BLOCK_SIZE && left && c < fs->end; at += 4, c++, left--) {
            if (*(const u32 *)(b->data + at) & FAT32_MASK) continue;
            brelse(b);
            fs->next = c;
            *cluster = c;
            return 0;
        }
        brelse(b);
        if (c >= fs->end) c = 2;
    }
    fs->free = 0;
    fs->free_known = true;
    return -ENOSPC;
}
int fat_append(struct fatfs *fs, u32 after, bool zero, u32 *cluster)
{
    static const u8 zeros[512];
    int error = find_free(fs, after + 1, cluster);
    for (u32 done = 0; !error && zero && done < fs->cluster_size; done += sizeof(zeros))
        if (blk_pwrite(fs->bd, zeros, sizeof(zeros), cluster_pos(fs, *cluster) + done) !=
            (ssize_t)sizeof(zeros))
            error = -EIO;
    if (!error) error = fat_set(fs, *cluster, FAT32_MASK);
    if (!error && after) {
        error = fat_set(fs, after, *cluster);
        if (error) fat_set(fs, *cluster, 0);
    }
    if (error) return error;
    if (fs->free) fs->free--;
    fs->next = *cluster + 1;
    return 0;
}

/* --- Chains of files ------------------------------------------------------------------ */
void fat_node_forget_chain(struct fnode *fn)
{
    memset(fn->marks, 0, sizeof(fn->marks));
    fn->stride = 1;
    fn->last_index = fn->last_cluster = 0;
}
static void remember(struct fnode *fn, u32 index, u32 cluster)
{
    while (index / fn->stride >= NODE_MARKS) {
        for (u32 i = 0; i < NODE_MARKS; i++)
            fn->marks[i] = i < NODE_MARKS / 2 ? fn->marks[2 * i] : 0;
        fn->stride *= 2;
    }
    if (index % fn->stride == 0) fn->marks[index / fn->stride] = cluster;
    fn->last_index = index;
    fn->last_cluster = cluster;
}
int fat_node_cluster(struct fatfs *fs, struct fnode *fn, u32 index, u32 *cluster)
{
    *cluster = 0;
    if (!fn->first) return 0;
    u32 i = 0, c = fn->first;
    for (u32 k = MIN(index / fn->stride, NODE_MARKS - 1u); k; k--)
        if (fn->marks[k]) {
            i = k * fn->stride;
            c = fn->marks[k];
            break;
        }
    if (fn->last_cluster && fn->last_index <= index && fn->last_index >= i) {
        i = fn->last_index;
        c = fn->last_cluster;
    }
    for (;;) {
        remember(fn, i, c);
        if (i == index) return *cluster = c, 0;
        u32 next;
        int error = fat_next(fs, c, &next);
        if (error) return error;
        if (!next) return 0;
        if (++i >= fs->end) return fat_damaged(fs, "the chain at cluster %u is a loop", fn->first);
        c = next;
    }
}
int fat_node_extend(struct fatfs *fs, struct fnode *fn, u32 index, bool zero, u32 *cluster)
{
    for (;;) {
        int error = fat_node_cluster(fs, fn, index, cluster);
        if (error || *cluster) return error;
        error = fat_append(fs, fn->first ? fn->last_cluster : 0, zero, cluster);
        if (error) return error;
        if (!fn->first) {
            fn->first = *cluster;
            remember(fn, 0, *cluster);
        } else {
            remember(fn, fn->last_index + 1, *cluster);
        }
    }
}
int fat_node_cut(struct fatfs *fs, struct fnode *fn, u32 clusters)
{
    u32 rest = fn->first, last;
    int error;
    if (!rest) return 0;
    if (clusters) {
        error = fat_node_cluster(fs, fn, clusters - 1, &last);
        if (error || !last) return error;
        error = fat_next(fs, last, &rest);
        if (error || !rest) return error;
        error = fat_set(fs, last, FAT32_MASK);
        if (error) return error;
    } else {
        fn->first = 0;
    }
    fat_node_forget_chain(fn);
    return fat_free_chain(fs, rest);
}
