/* Operations, transactions and the metadata journal.  docs/MNFS.md states the
 * rules that make a crash at any write harmless. */
#define LOG_CHANNEL "mnfs"
#include "mnfs.h"

#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/sched.h>

#define SECTORS (MNFS_BLOCK / 512)
#define MAX_REVOKES (4 * MNFS_JTAGS)
/* Room one transaction may need in the log: descriptors and the commit block. */
#define TX_OVERHEAD (MAX_REVOKES / MNFS_JTAGS + 6)

static void give_up(struct mnfs *fs, const char *what, int error)
{
    if (!fs->failed)
        kerr("%s: %s failed (%d); the filesystem is now read-only", fs->bd->name, what, error);
    fs->failed = fs->readonly = true;
    journal_discard(fs);
}

int run_add(struct run_list *list, u64 start, u32 count, bool meta)
{
    if (list->count) {
        struct run *last = &list->v[list->count - 1];
        if (last->meta == meta && last->start + last->count == start &&
            last->count + count > count) {
            last->count += count;
            return 0;
        }
        /* The same block again, typical for appending in small pieces. */
        if (start >= last->start && start + count <= last->start + last->count) return 0;
    }
    if (list->count == list->capacity) {
        u32 capacity = list->capacity ? list->capacity * 2 : 32;
        struct run *v = krealloc(list->v, capacity * sizeof(*v));
        if (!v) return -ENOMEM;
        list->v = v;
        list->capacity = capacity;
    }
    list->v[list->count++] = (struct run){start, count, meta};
    return 0;
}

/* --- Operations --------------------------------------------------------------- */
void op_track(struct mnfs *fs, struct vnode *vn)
{
    for (u32 i = 0; i < fs->saved_count; i++)
        if (fs->saved[i].vn == vn) return;
    ASSERT(fs->saved_count < OP_MAX_VNODES);
    fs->saved[fs->saved_count].vn = vn;
    fs->saved[fs->saved_count++].node = *mnode(vn);
}

/* Always returns with fs->lock held, also on failure: op_end() releases it. */
int op_begin(struct mnfs *fs, struct vnode *a, struct vnode *b, struct vnode *c, struct vnode *d)
{
    struct vnode *vnodes[] = {a, b, c, d};
    mutex_lock(&fs->lock);
    fs->op++;
    fs->undo_count = fs->saved_count = 0;
    int error = fs->readonly ? -EROFS : 0;
    if (!error && (fs->tx_count >= fs->tx_limit || fs->revokes >= MAX_REVOKES - OP_MAX_BUFS))
        error = journal_commit(fs);
    fs->saved_freed = fs->freed.count;
    fs->saved_freed_last = fs->freed.count ? fs->freed.v[fs->freed.count - 1].count : 0;
    fs->saved_freed_blocks = fs->freed_blocks;
    fs->saved_revokes = fs->revokes;
    for (u32 i = 0; i < ARRAY_SIZE(vnodes) && !error; i++)
        if (vnodes[i]) op_track(fs, vnodes[i]);
    return error;
}

/* Takes the buffer out of the transaction without touching its contents. */
void tx_forget(struct mnfs *fs, struct buf *b)
{
    struct txbuf *tx = b->owner;
    list_remove(&tx->node);
    fs->tx_count--;
    b->owner = NULL;
    kfree(tx);
    brelse(b);
}

int op_write(struct mnfs *fs, struct buf *b, enum meta_kind kind)
{
    struct txbuf *tx = b->owner;
    if (tx && tx->op == fs->op) return 0;
    if (fs->undo_count == OP_MAX_BUFS) {
        kerr("%s: operation too large", fs->bd->name);
        return -EIO;
    }
    u8 *copy = fs->spare_count ? fs->spare[--fs->spare_count] : kmalloc(MNFS_BLOCK);
    if (!copy) return -ENOMEM;
    bool joined = !tx;
    if (!tx) {
        tx = kzalloc(sizeof(*tx));
        if (!tx) {
            kfree(copy);
            return -ENOMEM;
        }
        tx->b = b;
        if (!fs->tx_count) fs->tx_started = ktime_ns();
        list_push_back(&fs->tx_bufs, &tx->node);
        fs->tx_count++;
        b->refcount++;
        b->owner = tx;
    }
    tx->kind = kind;
    tx->op = fs->op;
    memcpy(copy, b->data, MNFS_BLOCK);
    fs->undo[fs->undo_count].b = b;
    fs->undo[fs->undo_count].copy = copy;
    fs->undo[fs->undo_count++].joined = joined;
    return 0;
}
struct buf *op_read(struct mnfs *fs, u64 block, enum meta_kind kind, u32 owner)
{
    struct buf *b = meta_read(fs, block, kind, owner);
    if (IS_ERR(b)) return b;
    int error = op_write(fs, b, kind);
    brelse(b);                          /* the transaction has its own reference */
    return error ? ERR_PTR(error) : b;
}
struct buf *op_new(struct mnfs *fs, u64 block, enum meta_kind kind)
{
    struct buf *b = bget(fs->bd, block);
    if (IS_ERR(b)) return b;
    bforget(b);                         /* data of the previous owner */
    b->valid = true;
    int error = op_write(fs, b, kind);
    if (!error) {
        memset(b->data, 0, MNFS_BLOCK);
        b->checked = kind + 1;
    }
    brelse(b);
    return error ? ERR_PTR(error) : b;
}
void op_data(struct mnfs *fs, struct buf *b)
{
    if (run_add(&fs->data, b->block, 1, false)) bwrite(b);      /* or right now */
    else bdirty(b);
}

static void drop_undo_copy(struct mnfs *fs, u8 *copy)
{
    if (fs->spare_count < ARRAY_SIZE(fs->spare)) fs->spare[fs->spare_count++] = copy;
    else kfree(copy);
}
static void undo(struct mnfs *fs)
{
    while (fs->undo_count) {
        struct buf *b = fs->undo[--fs->undo_count].b;
        u8 *copy = fs->undo[fs->undo_count].copy;
        memcpy(b->data, copy, MNFS_BLOCK);
        if (b->block >= fs->sb.group_table && b->block < fs->sb.orphan_start)
            group_reload(fs, b->block, b);
        if (fs->undo[fs->undo_count].joined) {
            /* A new block had arbitrary contents before. */
            if (((struct txbuf *)b->owner)->kind >= META_EXTENTS) b->checked = 0;
            tx_forget(fs, b);
        }
        drop_undo_copy(fs, copy);
    }
    for (u32 i = 0; i < fs->saved_count; i++) {
        *mnode(fs->saved[i].vn) = fs->saved[i].node;
        inode_mirror(fs->saved[i].vn);
    }
    fs->freed.count = fs->saved_freed;
    if (fs->freed.count) fs->freed.v[fs->freed.count - 1].count = fs->saved_freed_last;
    fs->freed_blocks = fs->saved_freed_blocks;
    fs->revokes = fs->saved_revokes;
}

bool op_end(struct mnfs *fs, int *error)
{
    bool again = false;
    if (*error) {
        if (!fs->failed) undo(fs);
        if (*error == -EUCLEAN && !fs->readonly) {
            kerr("%s: damaged metadata, no more changes are allowed; run fsck", fs->bd->name);
            fs->readonly = true;
            fs->mnt->flags |= MS_RDONLY;
        }
        if (*error == -ENOSPC && fs->freed.count && !fs->readonly)
            again = journal_commit(fs) == 0;
    }
    while (fs->undo_count) drop_undo_copy(fs, fs->undo[--fs->undo_count].copy);
    mutex_unlock(&fs->lock);
    return again;
}

/* --- Commit --------------------------------------------------------------------- */
struct log_writer {
    struct mnfs *fs;
    u32 pos, fill, crc, blocks;
    int error;
};
static void log_flush(struct log_writer *w)
{
    struct mnfs *fs = w->fs;
    if (w->fill && !w->error)
        w->error = blk_write(fs->bd, (fs->sb.journal_start + w->pos) * SECTORS,
                             w->fill * SECTORS, fs->staging);
    w->pos += w->fill;
    w->fill = 0;
}
/* Space for the next log block; finish it with log_seal(). */
static void *log_next(struct log_writer *w)
{
    if (w->fill == w->fs->staging_blocks) log_flush(w);
    return w->fs->staging + (size_t)w->fill++ * MNFS_BLOCK;
}
static void log_seal(struct log_writer *w, const void *block)
{
    w->crc = crc32c(w->crc, block, MNFS_BLOCK);
    w->blocks++;
}

/* The next revoked block: freed runs expand to single blocks. */
struct revoke_iter { u32 run, offset; };
static bool next_revoke(const struct mnfs *fs, struct revoke_iter *it, u64 *block)
{
    for (; it->run < fs->freed.count; it->run++, it->offset = 0) {
        const struct run *r = &fs->freed.v[it->run];
        if (!r->meta || it->offset >= r->count) continue;
        *block = r->start + it->offset++;
        return true;
    }
    return false;
}

static int write_log(struct mnfs *fs)
{
    struct log_writer w = {.fs = fs, .pos = fs->log_pos, .crc = fs->seed};
    struct list_node *tagged = fs->tx_bufs.next, *copied = tagged;
    struct revoke_iter revoke = {0};
    u32 left = fs->tx_count, revokes = fs->revokes;
    if (fs->log_pos + left + (left + revokes) / MNFS_JTAGS + 2 > fs->sb.journal_blocks)
        return -ENOSPC;                 /* excluded by tx_limit and checkpoints */
    while (left || revokes) {
        struct mnfs_jdesc *d = log_next(&w);
        memset(d, 0, sizeof(*d));
        d->magic = MNFS_JDESC_MAGIC;
        d->seq = fs->tid;
        d->count = MIN(left, (u32)MNFS_JTAGS);
        for (u32 i = 0; i < d->count; i++, tagged = tagged->next)
            d->tags[i] = list_entry(tagged, struct txbuf, node)->b->block;
        while (d->count + d->revokes < MNFS_JTAGS &&
               next_revoke(fs, &revoke, &d->tags[d->count + d->revokes]))
            d->revokes++;
        left -= d->count;
        revokes -= MIN(d->revokes, revokes);
        u32 count = d->count;
        d->crc = crc32c(fs->seed, d, sizeof(*d));
        log_seal(&w, d);
        for (u32 i = 0; i < count; i++, copied = copied->next) {
            u8 *block = log_next(&w);
            memcpy(block, list_entry(copied, struct txbuf, node)->b->data, MNFS_BLOCK);
            log_seal(&w, block);
        }
    }
    struct mnfs_jcommit *c = log_next(&w);
    memset(c, 0, MNFS_BLOCK);
    c->magic = MNFS_JCOMMIT_MAGIC;
    c->seq = fs->tid;
    c->blocks = w.blocks;
    c->data_crc = w.crc;
    c->time = realtime_ns();
    c->crc = crc32c(fs->seed, c, sizeof(*c));
    log_flush(&w);
    fs->log_pos = w.pos;
    return w.error ? w.error : blk_flush(fs->bd);
}

/* File contents must be on the disk before metadata that refers to them. */
static int write_data(struct mnfs *fs)
{
    struct buf *batch[32];
    u32 n = 0;
    int error = 0;
    bool written = false;
    for (u32 i = 0; i < fs->data.count && !error; i++) {
        const struct run *r = &fs->data.v[i];
        for (u32 k = 0; k < r->count && !error; k++) {
            struct buf *b = bfind(fs->bd, r->start + k);
            if (!b) continue;           /* evicted, so it was written */
            batch[n++] = b;
            written = true;
            if (n < ARRAY_SIZE(batch)) continue;
            error = bwrite_many(batch, n);
            while (n) brelse(batch[--n]);
        }
    }
    if (n && !error) error = bwrite_many(batch, n);
    while (n) brelse(batch[--n]);
    if (error) return error;
    /* Blocks written earlier by the write-back thread need the flush too. */
    return written || fs->data.count ? blk_flush(fs->bd) : 0;
}

static void seal_metadata(struct mnfs *fs)
{
    struct txbuf *tx;
    list_for_each(tx, &fs->tx_bufs, node) {
        if (tx->kind != META_BLOCK_BITMAP && tx->kind != META_INODE_BITMAP) continue;
        u32 g = (u32)(tx->b->block / MNFS_GROUP_BLOCKS);
        /* Bitmap and descriptor always change together, so this one is ours. */
        struct buf *b = bfind(fs->bd, fs->sb.group_table + g / GROUPS_PER_BLOCK);
        ASSERT(b && b->owner);
        struct mnfs_group *gd = (struct mnfs_group *)b->data + g % GROUPS_PER_BLOCK;
        u32 crc = crc32c(fs->seed, tx->b->data, MNFS_BLOCK);
        if (tx->kind == META_BLOCK_BITMAP) gd->block_bitmap_crc = crc;
        else gd->inode_bitmap_crc = crc;
        brelse(b);
    }
    list_for_each(tx, &fs->tx_bufs, node) {
        if (tx->kind == META_GROUPS) {
            u32 g = (u32)(tx->b->block - fs->sb.group_table) * GROUPS_PER_BLOCK;
            struct mnfs_group *gd = (struct mnfs_group *)tx->b->data;
            for (u32 i = 0; i < GROUPS_PER_BLOCK && g + i < fs->sb.group_count; i++)
                gd[i].crc = mnfs_group_crc(fs, g + i, &gd[i]);
        } else if (tx->kind >= META_EXTENTS) {
            ((struct mnfs_header *)tx->b->data)->crc = mnfs_node_crc(fs, tx->b->data);
        }
    }
}

int journal_commit(struct mnfs *fs)
{
    if (fs->failed) return -EROFS;
    if (!fs->tx_count) return 0;
    blocks_release_freed(fs);
    seal_metadata(fs);
    int error = write_data(fs);
    if (error) {
        give_up(fs, "writing file data", error);
        return error;
    }
    error = write_log(fs);
    if (error) {
        give_up(fs, "writing the journal", error);
        return error;
    }
    fs->tid++;
    fs->freed.count = fs->data.count = 0;
    fs->freed_blocks = fs->revokes = 0;
    while (!list_empty(&fs->tx_bufs)) {
        struct buf *b = list_first(&fs->tx_bufs, struct txbuf, node)->b;
        b->refcount++;
        tx_forget(fs, b);
        bdirty(b);                      /* from now on it may go to its place */
        brelse(b);
    }
    if (fs->sb.journal_blocks - fs->log_pos < fs->tx_limit + OP_MAX_BUFS + TX_OVERHEAD)
        return journal_checkpoint(fs);
    return 0;
}

void journal_discard(struct mnfs *fs)
{
    /* The buffers hold changes that never happened as far as the disk is
     * concerned; the committed versions are in the log. */
    while (!list_empty(&fs->tx_bufs)) {
        struct buf *b = list_first(&fs->tx_bufs, struct txbuf, node)->b;
        bforget(b);
        tx_forget(fs, b);
    }
    fs->freed.count = fs->data.count = 0;
    fs->freed_blocks = fs->revokes = 0;
    while (fs->undo_count) drop_undo_copy(fs, fs->undo[--fs->undo_count].copy);
}

static int write_header(struct mnfs *fs, u64 seq)
{
    struct mnfs_jheader *h = (struct mnfs_jheader *)fs->staging;
    memset(h, 0, MNFS_BLOCK);
    h->magic = MNFS_JHEADER_MAGIC;
    h->seq = seq;
    h->blocks = fs->sb.journal_blocks;
    h->crc = crc32c(fs->seed, h, sizeof(*h));
    int error = blk_write(fs->bd, fs->sb.journal_start * SECTORS, SECTORS, h);
    return error ? error : blk_flush(fs->bd);
}

int journal_checkpoint(struct mnfs *fs)
{
    if (fs->failed) return -EROFS;
    if (fs->log_pos == 1) return 0;
    int error = bsync(fs->bd);
    if (!error) error = write_header(fs, fs->tid);
    if (error) give_up(fs, "emptying the journal", error);
    else fs->log_pos = 1;
    return error;
}

/* --- Replay ------------------------------------------------------------------------ */
struct replay {
    struct { u64 target, seq; u32 pos; } *blocks;
    struct { u64 block, seq; } *revokes;
    u32 block_count, revoke_count, revoke_capacity;
};

static int read_log(struct mnfs *fs, u32 pos, void *buf)
{
    return blk_read(fs->bd, (fs->sb.journal_start + pos) * SECTORS, SECTORS, buf);
}
static bool target_valid(const struct mnfs *fs, u64 block)
{
    return block >= MNFS_GROUP_TABLE && block < fs->sb.total_blocks &&
           (block < fs->sb.journal_start || block >= fs->sb.journal_start + fs->sb.journal_blocks);
}

/* Read the transaction at *pos.  Returns 1 when it is complete (r extended and
 * *pos moved behind it), 0 when the log ends here, or -errno. */
static int scan_transaction(struct mnfs *fs, struct replay *r, u32 *pos, u64 seq)
{
    struct mnfs_jdesc *d = (struct mnfs_jdesc *)fs->staging;
    u32 p = *pos, crc = fs->seed, blocks = r->block_count, revokes = r->revoke_count;
    u32 total = 0;
    for (; p < fs->sb.journal_blocks; ) {
        int error = read_log(fs, p, d);
        if (error) return error;
        if (d->seq != seq) return 0;
        if (d->magic == MNFS_JCOMMIT_MAGIC) {
            struct mnfs_jcommit *c = (struct mnfs_jcommit *)d;
            u32 stored = c->crc;
            c->crc = 0;
            if (crc32c(fs->seed, c, sizeof(*c)) != stored || c->data_crc != crc ||
                c->blocks != total || !total)
                return 0;
            /* From here on the contents are known to be what was written. */
            for (u32 i = r->block_count; i < blocks; i++)
                if (!target_valid(fs, r->blocks[i].target)) return -EUCLEAN;
            r->block_count = blocks;
            r->revoke_count = revokes;
            *pos = p + 1;
            return 1;
        }
        if (d->magic != MNFS_JDESC_MAGIC) return 0;
        crc = crc32c(crc, d, sizeof(*d));
        u32 stored = d->crc, count = d->count;
        d->crc = 0;
        if (crc32c(fs->seed, d, sizeof(*d)) != stored || count > MNFS_JTAGS ||
            d->revokes > MNFS_JTAGS - count || count >= fs->sb.journal_blocks - p)
            return 0;
        for (u32 i = 0; i < count; i++) {
            r->blocks[blocks].target = d->tags[i];
            r->blocks[blocks].seq = seq;
            r->blocks[blocks++].pos = p + 1 + i;
        }
        if (revokes + d->revokes > r->revoke_capacity) {
            u32 capacity = r->revoke_capacity * 2 + MNFS_JTAGS;
            void *v = krealloc(r->revokes, capacity * sizeof(*r->revokes));
            if (!v) return -ENOMEM;
            r->revokes = v;
            r->revoke_capacity = capacity;
        }
        for (u32 i = 0; i < d->revokes; i++) {
            r->revokes[revokes].block = d->tags[count + i];
            r->revokes[revokes++].seq = seq;
        }
        p++;
        for (u32 i = 0; i < count; i++, p++) {
            error = read_log(fs, p, d);
            if (error) return error;
            crc = crc32c(crc, d, MNFS_BLOCK);
        }
        total += count + 1;
    }
    return 0;
}

static int apply(struct mnfs *fs, const struct replay *r)
{
    for (u32 i = 0; i < r->block_count; i++) {
        bool skip = false;
        for (u32 k = 0; k < r->revoke_count && !skip; k++)
            skip = r->revokes[k].block == r->blocks[i].target &&
                   r->revokes[k].seq >= r->blocks[i].seq;
        if (skip) continue;
        int error = read_log(fs, r->blocks[i].pos, fs->staging);
        if (error) return error;
        struct buf *b = bget(fs->bd, r->blocks[i].target);
        if (IS_ERR(b)) return PTR_ERR(b);
        memcpy(b->data, fs->staging, MNFS_BLOCK);
        b->checked = 0;
        bdirty(b);
        brelse(b);
        cond_resched();
    }
    return 0;
}

int journal_load(struct mnfs *fs)
{
    struct mnfs_jheader h;
    int error = read_log(fs, 0, fs->staging);
    if (error) return error;
    memcpy(&h, fs->staging, sizeof(h));
    u32 stored = h.crc;
    h.crc = 0;
    if (h.magic != MNFS_JHEADER_MAGIC || crc32c(fs->seed, &h, sizeof(h)) != stored ||
        h.blocks != fs->sb.journal_blocks) {
        kerr("%s: the journal is damaged; run fsck", fs->bd->name);
        return -EUCLEAN;
    }
    struct replay r = {0};
    r.blocks = vmalloc(fs->sb.journal_blocks * sizeof(*r.blocks));
    if (!r.blocks) return -ENOMEM;
    u32 pos = 1;
    u64 seq = h.seq;
    while ((error = scan_transaction(fs, &r, &pos, seq)) == 1) seq++;
    if (!error && r.block_count + r.revoke_count && (fs->bd->flags & BLK_READONLY)) {
        kerr("%s: the journal must be replayed but the device is read-only", fs->bd->name);
        error = -EROFS;
    } else if (!error && seq != h.seq) {
        kinfo("%s: replaying %u blocks of %llu transactions", fs->bd->name, r.block_count,
              (unsigned long long)(seq - h.seq));
        error = apply(fs, &r);
        if (!error) error = bsync(fs->bd);
        if (!error) error = write_header(fs, ++seq);
    }
    kfree(r.revokes);
    vfree(r.blocks);
    fs->tid = seq;
    fs->log_pos = 1;
    list_init(&fs->tx_bufs);
    u32 reserve = OP_MAX_BUFS + TX_OVERHEAD + 1;
    fs->tx_limit = MIN(fs->sb.journal_blocks / 4, fs->sb.journal_blocks - reserve);
    return error;
}
