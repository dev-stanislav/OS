/* Block cache.
 *
 * Every buffer is on the hash table.  Unreferenced clean buffers are also on
 * the LRU list (the only ones that may be evicted), dirty ones on the dirty
 * list in the order they became dirty.  Buffers with an owner belong to a
 * running journal transaction and are never written or dropped here.
 *
 * Write-back copies buffer contents before the first blocking call, so a
 * buffer may be modified while it is being written; it is then dirty again. */
#define LOG_CHANNEL "bcache"
#include "blk_internal.h"

#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/sched.h>
#include <kernel/string.h>

#define RUN_BLOCKS 32                   /* largest merged request: 128 KiB */
#define BATCH 256
#define WRITEBACK_AGE (5 * NSEC_PER_SEC)

static list_t *table;
static u32 table_mask;
static list_t lru = LIST_INIT(lru), dirty_list = LIST_INIT(dirty_list);
static u32 count, dirty_count, limit, dirty_limit;
static u64 next_seq = 1;

static size_t shrink(size_t want_pages);
static void writeback_thread(void *arg);

void bcache_start(void)
{
    static list_t small_table[16];
    if (table) return;
    struct mm_stats mm;
    mm_get_stats(&mm);
    limit = (u32)MIN(MAX(mm.total_pages / 4, 64ull), 1ull << 22);
    dirty_limit = limit / 2;
    u32 buckets = 16;
    while (buckets < limit / 2 && buckets < 65536) buckets *= 2;
    table = kmalloc(buckets * sizeof(*table));
    if (!table) table = small_table, buckets = ARRAY_SIZE(small_table);
    for (u32 i = 0; i < buckets; i++) list_init(&table[i]);
    table_mask = buckets - 1;
    mm_register_shrinker(shrink);
    kthread_create("bflush", writeback_thread, NULL);
}

static list_t *bucket(const struct block_device *bd, u64 block)
{
    u32 h = (u32)block ^ (u32)(block >> 32) ^ (u32)((uintptr_t)bd >> 5) * 31;
    return &table[(h * 2654435761u >> 12 ^ h) & table_mask];
}
static u64 device_blocks(const struct block_device *bd)
{
    return (bd->sectors + SECTORS_PER_BLOCK - 1) / SECTORS_PER_BLOCK;
}

/* The last block of a device may be shorter than BLOCK_SIZE. */
static int transfer(struct block_device *bd, u64 block, u32 blocks, void *data, bool write)
{
    u64 lba = block * SECTORS_PER_BLOCK;
    if (lba >= bd->sectors) return -EIO;
    u32 sectors = blocks * SECTORS_PER_BLOCK;
    if (sectors > bd->sectors - lba) sectors = (u32)(bd->sectors - lba);
    if (write) return blk_write(bd, lba, sectors, data);
    size_t bytes = (size_t)sectors << SECTOR_SHIFT;
    memset((u8 *)data + bytes, 0, (size_t)blocks * BLOCK_SIZE - bytes);
    return blk_read(bd, lba, sectors, data);
}

/* --- Buffer life cycle ------------------------------------------------------ */
static void destroy(struct buf *b)
{
    list_remove(&b->hash_node);
    list_remove(&b->lru_node);
    if (b->dirty) dirty_count--;
    list_remove(&b->dirty_node);
    page_free(b->page, 0);
    kfree(b);
    count--;
}
static bool evict_one(void)
{
    if (list_empty(&lru)) return false;
    destroy(list_first(&lru, struct buf, lru_node));
    return true;
}
static size_t shrink(size_t want_pages)
{
    size_t n = 0;
    while (n < want_pages && evict_one()) n++;
    return n;
}
u64 bcache_bytes(void) { return (u64)count * BLOCK_SIZE; }

static struct buf *lookup(struct block_device *bd, u64 block)
{
    struct buf *b;
    list_t *head = bucket(bd, block);
    list_for_each(b, head, hash_node) {
        if (b->block != block || b->bd != bd) continue;
        list_remove(&b->lru_node);
        b->refcount++;
        return b;
    }
    return NULL;
}
struct buf *bfind(struct block_device *bd, u64 block) { return lookup(bd, block); }

static int writeback(struct block_device *bd, u64 dirtied_before, u32 max);

static struct buf *get(struct block_device *bd, u64 block)
{
    if (block >= device_blocks(bd)) return ERR_PTR(-EIO);
    struct buf *b = lookup(bd, block);
    if (b) return b;

    while (count >= limit && evict_one()) {}
    if (count >= limit) {               /* everything is dirty or in use */
        writeback(bd, UINT64_MAX, BATCH);
        while (count >= limit && evict_one()) {}
    }
    b = kzalloc(sizeof(*b));
    struct page *page = b ? page_alloc(0, 0) : NULL;
    if (!page && evict_one()) {
        if (!b) b = kzalloc(sizeof(*b));
        page = b ? page_alloc(0, 0) : NULL;
    }
    if (!page) {
        kfree(b);
        return ERR_PTR(-ENOMEM);
    }
    struct buf *other = lookup(bd, block);      /* write-back above may block */
    if (other) {
        page_free(page, 0);
        kfree(b);
        return other;
    }
    b->bd = bd;
    b->block = block;
    b->page = page;
    b->data = page_address(page);
    b->refcount = 1;
    mutex_init(&b->lock);
    list_init(&b->lru_node);
    list_init(&b->dirty_node);
    list_push_front(bucket(bd, block), &b->hash_node);
    count++;
    return b;
}
struct buf *bget(struct block_device *bd, u64 block)
{
    struct buf *b = get(bd, block);
    if (!IS_ERR(b) && !b->valid && b->lock.owner) {
        /* The caller may fill the buffer without reading it: let a read that is
         * under way finish first, or it would overwrite the new contents. */
        mutex_lock(&b->lock);
        mutex_unlock(&b->lock);
    }
    return b;
}

struct buf *bread(struct block_device *bd, u64 block)
{
    struct buf *b = get(bd, block);
    if (IS_ERR(b) || b->valid) return b;
    int error = 0;
    mutex_lock(&b->lock);
    if (!b->valid) {
        error = transfer(bd, block, 1, b->data, false);
        b->checked = 0;
        if (!error) b->valid = true;
    }
    mutex_unlock(&b->lock);
    if (error) {
        brelse(b);
        return ERR_PTR(error);
    }
    return b;
}

void brelse(struct buf *b)
{
    ASSERT(b->refcount > 0);
    if (--b->refcount) return;
    if (!b->valid) destroy(b);
    else if (!b->dirty) list_push_back(&lru, &b->lru_node);
}

static void mark_dirty(struct buf *b)
{
    b->valid = true;
    if (b->dirty) return;
    b->dirty = true;
    b->dirtied_ns = ktime_ns();
    b->dirty_seq = next_seq++;
    list_push_back(&dirty_list, &b->dirty_node);
    dirty_count++;
}
static void mark_clean(struct buf *b)
{
    if (!b->dirty) return;
    b->dirty = false;
    list_remove(&b->dirty_node);
    dirty_count--;
}
void bdirty(struct buf *b)
{
    mark_dirty(b);
    /* Whoever produces dirty data faster than the disk takes it pays. */
    if (dirty_count > dirty_limit) writeback(b->bd, UINT64_MAX, dirty_limit / 4);
}
void bforget(struct buf *b) { mark_clean(b); }

/* --- Writing ------------------------------------------------------------------ */
/* Heap sort: no recursion and no worst case. */
static bool before(const struct buf *a, const struct buf *b) { return a->block < b->block; }
static void sort_bufs(struct buf **v, u32 n)
{
    for (u32 end = n, start = n / 2; end > 1;) {
        if (start) start--;
        else {
            struct buf *t = v[--end];
            v[end] = v[0];
            v[0] = t;
        }
        for (u32 root = start, child; (child = 2 * root + 1) < end; root = child) {
            if (child + 1 < end && before(v[child], v[child + 1])) child++;
            if (!before(v[root], v[child])) break;
            struct buf *t = v[root];
            v[root] = v[child];
            v[child] = t;
        }
    }
}

/* Write n buffers of consecutive blocks; `bounce` holds them all (or is NULL
 * when n is 1). */
static int write_run(struct buf **v, u32 n, u8 *bounce)
{
    for (u32 i = 0; i < n; i++) {
        mark_clean(v[i]);
        if (bounce) memcpy(bounce + (size_t)i * BLOCK_SIZE, v[i]->data, BLOCK_SIZE);
    }
    int error = transfer(v[0]->bd, v[0]->block, n, bounce ? bounce : v[0]->data, true);
    for (u32 i = 0; i < n; i++) {
        v[i]->error = error;
        if (error) mark_dirty(v[i]);
    }
    return error;
}

/* Sorted, referenced buffers of one device; wb_lock held.  Takes over nothing:
 * the caller releases the references. */
static int write_sorted(struct buf **v, u32 n)
{
    int result = 0;
    u8 *bounce = n > 1 ? kmalloc(RUN_BLOCKS * BLOCK_SIZE) : NULL;
    for (u32 i = 0, run; i < n; i += run) {
        run = 1;
        if (v[i]->owner || !v[i]->dirty) continue;
        while (bounce && i + run < n && run < RUN_BLOCKS && !v[i + run]->owner &&
               v[i + run]->dirty && v[i + run]->block == v[i]->block + run)
            run++;
        int error = write_run(&v[i], run, run > 1 ? bounce : NULL);
        if (error && !result) result = error;
    }
    kfree(bounce);
    return result;
}

/* Write up to `max` buffers that became dirty before the given time.  Holding
 * wb_lock also waits for a batch that somebody else is writing. */
static int writeback(struct block_device *bd, u64 dirtied_before, u32 max)
{
    struct buf *small[8], **batch, *b;
    u32 capacity = BATCH;
    u64 last_seq = next_seq;            /* what is dirtied from now on can wait */
    int result = 0;
    batch = kmalloc(BATCH * sizeof(*batch));
    if (!batch) batch = small, capacity = ARRAY_SIZE(small);
    mutex_lock(&bd->wb_lock);
    for (u32 done = 0, n = capacity; n == capacity && done < max; done += n) {
        n = 0;
        list_for_each(b, &dirty_list, dirty_node) {
            if (b->dirty_seq >= last_seq || b->dirtied_ns > dirtied_before) break;
            if (b->bd != bd || b->owner) continue;
            b->refcount++;
            batch[n++] = b;
            if (n == capacity) break;
        }
        sort_bufs(batch, n);
        int error = write_sorted(batch, n);
        if (error && !result) result = error;
        for (u32 i = 0; i < n; i++) brelse(batch[i]);
    }
    mutex_unlock(&bd->wb_lock);
    if (batch != small) kfree(batch);
    return result;
}

int bwrite(struct buf *b)
{
    mutex_lock(&b->bd->wb_lock);
    mark_dirty(b);
    int error = write_run(&b, 1, NULL);
    mutex_unlock(&b->bd->wb_lock);
    return error;
}
int bwrite_many(struct buf **bufs, u32 n)
{
    if (!n) return 0;
    struct block_device *bd = bufs[0]->bd;
    sort_bufs(bufs, n);
    mutex_lock(&bd->wb_lock);
    int error = write_sorted(bufs, n);
    mutex_unlock(&bd->wb_lock);
    return error;
}

int bsync(struct block_device *bd)
{
    int result = 0;
    if (!table) return 0;
    if (bd) {
        result = writeback(bd, UINT64_MAX, UINT32_MAX);
        int error = blk_flush(bd);
        return result ? result : error;
    }
    mutex_lock(&blk_list_lock);
    while ((bd = blk_next(bd))) {
        int error = bsync(bd);
        if (error && !result) result = error;
    }
    mutex_unlock(&blk_list_lock);
    return result;
}

int bcache_throttle(struct block_device *bd)
{
    if (dirty_count <= dirty_limit) return 0;
    return writeback(bd, UINT64_MAX, dirty_limit / 4);
}

static u32 drop(struct block_device *bd, bool complain, u32 *lost)
{
    u32 used = 0;
    if (!table) return 0;
    mutex_lock(&bd->wb_lock);           /* let a running batch finish */
    for (u32 i = 0; i <= table_mask; i++) {
        struct buf *b, *tmp;
        list_for_each_safe(b, tmp, &table[i], hash_node) {
            if (b->bd != bd) continue;
            if (b->refcount) {
                used++;
                if (complain) kwarn("%s: block %llu is still in use", bd->name,
                                    (unsigned long long)b->block);
            } else {
                if (b->dirty) ++*lost;
                destroy(b);
            }
        }
    }
    mutex_unlock(&bd->wb_lock);
    return used;
}
void binvalidate(struct block_device *bd)
{
    u32 lost = 0;
    drop(bd, true, &lost);
}
u32 bcache_forget(struct block_device *bd, u32 *lost) { return drop(bd, false, lost); }

static void writeback_thread(void *arg)
{
    (void)arg;
    for (;;) {
        thread_sleep_ns(NSEC_PER_SEC);
        blk_reap();
        u64 now = ktime_ns();
        if (list_empty(&dirty_list) || now < WRITEBACK_AGE) continue;
        struct block_device *bd = NULL;
        mutex_lock(&blk_list_lock);
        while ((bd = blk_next(bd))) {
            int error = writeback(bd, now - WRITEBACK_AGE, UINT32_MAX);
            if (error) kerr("%s: writing back cached data failed (%d)", bd->name, error);
        }
        mutex_unlock(&blk_list_lock);
    }
}

/* --- Read-ahead ------------------------------------------------------------------ */
/* Drivers are synchronous, so this simply reads the missing blocks with few
 * large requests.  Errors are left to the bread() of the block concerned. */
void breadahead(struct block_device *bd, u64 block, u32 blocks)
{
    struct buf *v[RUN_BLOCKS];
    u64 end = device_blocks(bd);
    if (block >= end) return;
    if (blocks > end - block) blocks = (u32)(end - block);
    if (blocks > limit / 4) blocks = limit / 4;
    u8 *bounce = kmalloc(RUN_BLOCKS * BLOCK_SIZE);
    if (!bounce) return;
    while (blocks) {
        u32 n = 0;
        while (n < blocks && n < RUN_BLOCKS) {
            struct buf *b = get(bd, block + n);
            if (IS_ERR(b)) break;
            if (b->valid || !mutex_trylock(&b->lock)) {
                brelse(b);
                break;
            }
            v[n++] = b;
        }
        if (n) {
            int error = transfer(bd, block, n, bounce, false);
            for (u32 i = 0; i < n; i++) {
                if (!error && !v[i]->valid) {
                    memcpy(v[i]->data, bounce + (size_t)i * BLOCK_SIZE, BLOCK_SIZE);
                    v[i]->checked = 0;
                    v[i]->valid = true;
                }
                mutex_unlock(&v[i]->lock);
                brelse(v[i]);
            }
            if (error) break;
        } else {
            n = 1;                      /* already cached: skip it */
        }
        block += n;
        blocks -= n;
    }
    kfree(bounce);
}

/* --- Byte ranges -------------------------------------------------------------------- */
ssize_t blk_pread(struct block_device *bd, void *buf, size_t n, u64 pos)
{
    u64 size = bd->sectors << SECTOR_SHIFT;
    if (bd->gone) return -EIO;          /* and not "end of file" */
    if (pos >= size) return 0;
    if (n > size - pos) n = (size_t)(size - pos);
    if (n > INTPTR_MAX) n = INTPTR_MAX & ~(size_t)(BLOCK_SIZE - 1);
    size_t done = 0;
    while (done < n) {
        u32 offset = (u32)(pos % BLOCK_SIZE);
        size_t chunk = MIN(n - done, (size_t)(BLOCK_SIZE - offset));
        if (done == 0 || (pos / BLOCK_SIZE) % RUN_BLOCKS == 0) {
            u64 span = (offset + (n - done) + BLOCK_SIZE - 1) / BLOCK_SIZE;
            if (span > 1) breadahead(bd, pos / BLOCK_SIZE, (u32)MIN(span, (u64)RUN_BLOCKS));
        }
        struct buf *b = bread(bd, pos / BLOCK_SIZE);
        if (IS_ERR(b)) return done ? (ssize_t)done : PTR_ERR(b);
        memcpy((u8 *)buf + done, b->data + offset, chunk);
        brelse(b);
        done += chunk;
        pos += chunk;
    }
    return (ssize_t)done;
}
ssize_t blk_pwrite(struct block_device *bd, const void *buf, size_t n, u64 pos)
{
    u64 size = bd->sectors << SECTOR_SHIFT;
    if (bd->gone) return -EIO;
    if (bd->flags & BLK_READONLY) return -EROFS;
    if (!n) return 0;
    if (pos >= size) return -ENOSPC;
    if (n > size - pos) n = (size_t)(size - pos);
    if (n > INTPTR_MAX) n = INTPTR_MAX & ~(size_t)(BLOCK_SIZE - 1);
    size_t done = 0;
    while (done < n) {
        u32 offset = (u32)(pos % BLOCK_SIZE);
        size_t chunk = MIN(n - done, (size_t)(BLOCK_SIZE - offset));
        int error = bcache_throttle(bd);
        struct buf *b = error ? ERR_PTR(error)
                      : chunk == BLOCK_SIZE ? bget(bd, pos / BLOCK_SIZE)
                                            : bread(bd, pos / BLOCK_SIZE);
        if (IS_ERR(b)) return done ? (ssize_t)done : PTR_ERR(b);
        memcpy(b->data + offset, (const u8 *)buf + done, chunk);
        b->checked = 0;
        bdirty(b);
        brelse(b);
        done += chunk;
        pos += chunk;
    }
    return (ssize_t)done;
}
