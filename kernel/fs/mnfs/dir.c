/* Directories: a search tree over name hashes with sorted leaves. */
#define LOG_CHANNEL "mnfs"
#include "mnfs.h"

#include <kernel/log.h>
#include <kernel/string.h>

#define HEADER 32u
#define HASH_END (1ull << 32)

static inline struct mnfs_dir_block *dir_of(struct buf *b) { return (struct mnfs_dir_block *)b->data; }
static inline struct mnfs_dirent *record(struct mnfs_dir_block *d, u32 at)
{
    return (struct mnfs_dirent *)((u8 *)d + at);
}

/* --- HalfSipHash-1-3: colliding names cannot be made up without the key ----------- */
#define ROTL(x, n) ((x) << (n) | (x) >> (32 - (n)))
static void sip_round(u32 v[4])
{
    v[0] += v[1], v[1] = ROTL(v[1], 5), v[1] ^= v[0], v[0] = ROTL(v[0], 16);
    v[2] += v[3], v[3] = ROTL(v[3], 8), v[3] ^= v[2];
    v[0] += v[3], v[3] = ROTL(v[3], 7), v[3] ^= v[0];
    v[2] += v[1], v[1] = ROTL(v[1], 13), v[1] ^= v[2], v[2] = ROTL(v[2], 16);
}
u32 mnfs_hash(const struct mnfs *fs, const char *name, size_t len)
{
    u32 k0 = fs->sb.hash_seed[0], k1 = fs->sb.hash_seed[1];
    u32 v[4] = {k0, k1, 0x6c796765 ^ k0, 0x74656462 ^ k1};
    for (size_t n = len;; name += 4, n -= 4) {
        u32 m = 0;
        memcpy(&m, name, MIN(n, (size_t)4));
        if (n < 4) m |= (u32)len << 24;
        v[3] ^= m;
        sip_round(v);
        v[0] ^= m;
        if (n < 4) break;
    }
    v[2] ^= 0xff;
    for (int i = 0; i < 3; i++) sip_round(v);
    return v[1] ^ v[3];
}

/* --- Validation -------------------------------------------------------------------- */
static bool leaf_valid(const struct mnfs_dir_block *d)
{
    u32 at = HEADER, hash = 0;
    for (u32 i = 0; i < d->count; i++) {
        const struct mnfs_dirent *r = record((struct mnfs_dir_block *)d, at);
        if (at + DIRENT_SIZE(1) > d->used || at + DIRENT_SIZE(r->len) > d->used) return false;
        if (!r->len || !r->ino || r->hash < hash || memchr(r->name, '/', r->len) ||
            memchr(r->name, 0, r->len))
            return false;
        hash = r->hash;
        at += DIRENT_SIZE(r->len);
    }
    return at == d->used;
}
bool dir_block_valid(const struct mnfs_dir_block *d)
{
    if (d->level >= MNFS_DIR_LEVELS || d->used < HEADER || d->used > MNFS_BLOCK) return false;
    if (!d->level) return leaf_valid(d);
    if (!d->count || d->count > MNFS_DIR_ENTRIES || d->used != HEADER + 8u * d->count) return false;
    for (u32 i = 0; i < d->count; i++) {
        if (i && d->index[i].hash <= d->index[i - 1].hash) return false;
        if (!d->index[i].block) return false;   /* block 0 is the root */
    }
    return true;
}

/* --- Walking ------------------------------------------------------------------------- */
static struct buf *read_dir_block(struct mnfs *fs, struct vnode *dir, u32 logical, bool write)
{
    struct mnfs_extent ext;
    u32 ino = (u32)dir->ino;
    int error = logical < mnode(dir)->di.size / MNFS_BLOCK ? extent_find(fs, dir, logical, &ext)
                                                           : -EUCLEAN;
    if (!error && !ext.start) error = -EUCLEAN;
    if (error) {
        if (error == -EUCLEAN) mnfs_complain(fs, "directory %u, block %u", ino, logical);
        return ERR_PTR(error);
    }
    return write ? op_read(fs, ext.start, META_DIR, ino) : meta_read(fs, ext.start, META_DIR, ino);
}

static u32 search_index(const struct mnfs_dir_block *d, u32 hash)
{
    u32 lo = 0, hi = d->count;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (d->index[mid].hash <= hash) lo = mid + 1;
        else hi = mid;
    }
    return lo ? lo - 1 : 0;
}

/* The leaf for a hash; *upper is the first hash of the next leaf. */
static struct buf *find_leaf(struct mnfs *fs, struct vnode *dir, u32 hash, u64 *upper)
{
    u32 logical = 0;
    s32 level = -1;
    *upper = HASH_END;
    for (;;) {
        struct buf *b = read_dir_block(fs, dir, logical, false);
        if (IS_ERR(b)) return b;
        const struct mnfs_dir_block *d = dir_of(b);
        if (level >= 0 && d->level != level) {
            mnfs_complain(fs, "tree of directory %llu", (unsigned long long)dir->ino);
            brelse(b);
            return ERR_PTR(-EUCLEAN);
        }
        if (!d->level) return b;
        level = d->level - 1;
        u32 i = search_index(d, hash);
        if (i + 1 < d->count) *upper = MIN(*upper, (u64)d->index[i + 1].hash);
        logical = d->index[i].block;
        brelse(b);
    }
}

/* Offset of a name in a leaf, or 0. */
static u32 find_record(struct mnfs_dir_block *d, u32 hash, const char *name, size_t len)
{
    u32 at = HEADER;
    for (u32 i = 0; i < d->count; i++) {
        const struct mnfs_dirent *r = record(d, at);
        if (r->hash > hash) break;
        if (r->hash == hash && r->len == len && !memcmp(r->name, name, len)) return at;
        at += DIRENT_SIZE(r->len);
    }
    return 0;
}

int dir_find(struct mnfs *fs, struct vnode *dir, const char *name, size_t len, u32 *ino, u8 *type)
{
    if (!len || len > MNFS_NAME_MAX) return -ENAMETOOLONG;
    u64 upper;
    u32 hash = mnfs_hash(fs, name, len);
    struct buf *b = find_leaf(fs, dir, hash, &upper);
    if (IS_ERR(b)) return PTR_ERR(b);
    u32 at = find_record(dir_of(b), hash, name, len);
    if (at) {
        *ino = record(dir_of(b), at)->ino;
        if (type) *type = record(dir_of(b), at)->type;
    }
    brelse(b);
    return at ? 0 : -ENOENT;
}

/* Cookie: hash << 16 | number of entries with this hash already returned. */
int mnfs_readdir(struct vnode *dir, u64 cookie, dir_emit_t emit, void *ctx)
{
    struct mnfs *fs = mnfs_of(dir);
    u64 hash = cookie >> 16;
    u32 skip = cookie & 0xffff;
    while (hash < HASH_END) {
        u64 upper;
        struct buf *b = find_leaf(fs, dir, (u32)hash, &upper);
        if (IS_ERR(b)) return PTR_ERR(b);
        struct mnfs_dir_block *d = dir_of(b);
        u32 at = HEADER, same = 0;
        u64 previous = HASH_END;
        for (u32 i = 0; i < d->count; i++) {
            const struct mnfs_dirent *r = record(d, at);
            at += DIRENT_SIZE(r->len);
            same = r->hash == previous ? same + 1 : 0;
            previous = r->hash;
            if (r->hash < hash || (r->hash == hash && same < skip)) continue;
            if (!emit(ctx, r->name, r->len, r->ino, r->type, (u64)r->hash << 16 | (same + 1))) {
                brelse(b);
                return 0;
            }
        }
        brelse(b);
        if (upper <= hash) return -EUCLEAN;     /* must move forward */
        hash = upper;
        skip = 0;
    }
    return 0;
}

/* --- Changes (inside an operation) ------------------------------------------------------ */
static void init_block(struct mnfs_dir_block *d, u64 block, u32 ino, u32 level)
{
    memset(d, 0, sizeof(*d));
    d->h.magic = MNFS_DIR_MAGIC;
    d->h.block = block;
    d->ino = ino;
    d->level = (u16)level;
    d->used = HEADER;
}

/* Append a block to the directory. */
static struct buf *grow(struct mnfs *fs, struct vnode *dir, u32 level, u32 *logical)
{
    struct mnfs_inode *di = &mnode(dir)->di;
    struct mnfs_extent ext = {.logical = (u32)(di->size / MNFS_BLOCK)}, before;
    u32 g = (u32)((dir->ino - 1) / fs->sb.inodes_per_group);
    u64 goal = group_data(fs, g);
    if (di->size >> 31) return ERR_PTR(-ENOSPC);
    if (ext.logical) {
        int error = extent_find(fs, dir, ext.logical - 1, &before);
        if (error) return ERR_PTR(error);
        goal = before.start + 1;
    }
    int error = blocks_alloc(fs, goal, 1, &ext.start, &ext.count);
    if (!error) error = extent_insert(fs, dir, &ext);
    if (error) return ERR_PTR(error);
    struct buf *b = op_new(fs, ext.start, META_DIR);
    if (IS_ERR(b)) return b;
    init_block(dir_of(b), ext.start, (u32)dir->ino, level);
    di->blocks++;
    di->size += MNFS_BLOCK;
    *logical = ext.logical;
    return b;
}
int dir_create(struct mnfs *fs, struct vnode *dir)
{
    u32 logical;
    struct buf *b = grow(fs, dir, 0, &logical);
    return IS_ERR(b) ? PTR_ERR(b) : 0;
}

/* Where to cut a full leaf: near the middle, between different hashes. */
static u32 split_point(struct mnfs_dir_block *d, u32 *keep)
{
    u32 at = HEADER, best = 0, distance = MNFS_BLOCK, hash = 0;
    for (u32 i = 0; i < d->count; i++) {
        const struct mnfs_dirent *r = record(d, at);
        u32 off = at > d->used / 2u ? at - d->used / 2u : d->used / 2u - at;
        if (i && r->hash != hash && off < distance) best = at, distance = off, *keep = i;
        hash = r->hash;
        at += DIRENT_SIZE(r->len);
    }
    return best;
}

static void insert_index(struct mnfs_dir_block *d, u32 at, u32 hash, u32 block)
{
    memmove(&d->index[at + 1], &d->index[at], (d->count - at) * sizeof(d->index[0]));
    d->index[at] = (struct mnfs_dir_index){hash, block};
    d->count++;
    d->used += sizeof(d->index[0]);
}

/* Split the leaf for `hash` and every full index block on the way to it. */
static int split_leaf(struct mnfs *fs, struct vnode *dir, u32 hash)
{
    struct buf *b = read_dir_block(fs, dir, 0, true);
    if (IS_ERR(b)) return PTR_ERR(b);
    struct mnfs_dir_block *parent = dir_of(b);
    u32 logical;
    if (!parent->level || parent->count == MNFS_DIR_ENTRIES) {
        /* The root keeps its place: its contents move down one level. */
        if (parent->level + 1 == MNFS_DIR_LEVELS) return -ENOSPC;
        struct buf *child = grow(fs, dir, parent->level, &logical);
        if (IS_ERR(child)) return PTR_ERR(child);
        struct mnfs_dir_block *c = dir_of(child);
        c->count = parent->count;
        c->used = parent->used;
        memcpy(c->records, parent->records, sizeof(c->records));
        init_block(parent, parent->h.block, parent->ino, parent->level + 1u);
        insert_index(parent, 0, 0, logical);
    }
    for (;;) {
        u32 i = search_index(parent, hash);
        b = read_dir_block(fs, dir, parent->index[i].block, true);
        if (IS_ERR(b)) return PTR_ERR(b);
        struct mnfs_dir_block *d = dir_of(b);
        if (d->level + 1 != parent->level) return -EUCLEAN;
        if (d->level && d->count < MNFS_DIR_ENTRIES) {
            parent = d;
            continue;
        }
        u32 keep = d->count / 2, cut = HEADER + keep * 8, first = d->index[keep].hash;
        if (!d->level) {
            cut = split_point(d, &keep);
            if (!cut) return -ENOSPC;           /* nothing but one hash value */
            first = record(d, cut)->hash;
        }
        struct buf *right = grow(fs, dir, d->level, &logical);
        if (IS_ERR(right)) return PTR_ERR(right);
        struct mnfs_dir_block *r = dir_of(right);
        r->count = (u16)(d->count - keep);
        r->used = (u16)(d->used - cut + HEADER);
        memcpy(r->records, (u8 *)d + cut, d->used - cut);
        memset((u8 *)d + cut, 0, d->used - cut);
        d->count = (u16)keep;
        d->used = (u16)cut;
        insert_index(parent, i + 1, first, logical);
        if (!d->level) return 0;
        parent = hash >= first ? r : d;
    }
}

int dir_insert(struct mnfs *fs, struct vnode *dir, const char *name, size_t len, u32 ino, u8 type)
{
    if (!len || len > MNFS_NAME_MAX) return -ENAMETOOLONG;
    u32 hash = mnfs_hash(fs, name, len), size = DIRENT_SIZE(len);
    for (;;) {
        u64 upper;
        struct buf *b = find_leaf(fs, dir, hash, &upper);
        if (IS_ERR(b)) return PTR_ERR(b);
        struct mnfs_dir_block *d = dir_of(b);
        int error = 0;
        bool fits = d->used + size <= MNFS_BLOCK;
        if (find_record(d, hash, name, len)) error = -EEXIST;
        else if (fits) error = op_write(fs, b, META_DIR);
        brelse(b);                      /* now held by the transaction */
        if (error) return error;
        if (!fits) {
            error = split_leaf(fs, dir, hash);
            if (error) return error;
            continue;
        }
        u32 at = HEADER;
        for (u32 i = 0; i < d->count && record(d, at)->hash <= hash; i++)
            at += DIRENT_SIZE(record(d, at)->len);
        struct mnfs_dirent *r = record(d, at);
        memmove((u8 *)r + size, r, d->used - at);
        memset(r, 0, size);
        r->hash = hash;
        r->ino = ino;
        r->len = (u8)len;
        r->type = type;
        memcpy(r->name, name, len);
        d->count++;
        d->used += size;
        mnode(dir)->di.entries++;
        return 0;
    }
}

/* The leaf that holds (name, ino), writable, and the offset of the record. */
static struct buf *open_record(struct mnfs *fs, struct vnode *dir, const char *name, size_t len,
                               u32 ino, u32 *at)
{
    u64 upper;
    u32 hash = mnfs_hash(fs, name, len);
    struct buf *b = find_leaf(fs, dir, hash, &upper);
    if (IS_ERR(b)) return b;
    *at = find_record(dir_of(b), hash, name, len);
    int error = !*at || record(dir_of(b), *at)->ino != ino ? -ENOENT : op_write(fs, b, META_DIR);
    brelse(b);
    return error ? ERR_PTR(error) : b;
}
int dir_replace(struct mnfs *fs, struct vnode *dir, const char *name, size_t len, u32 old,
                u32 ino, u8 type)
{
    u32 at;
    struct buf *b = open_record(fs, dir, name, len, old, &at);
    if (IS_ERR(b)) return PTR_ERR(b);
    record(dir_of(b), at)->ino = ino;
    record(dir_of(b), at)->type = type;
    return 0;
}
int dir_delete(struct mnfs *fs, struct vnode *dir, const char *name, size_t len, u32 ino)
{
    struct mnfs_inode *di = &mnode(dir)->di;
    u32 at;
    struct buf *b = open_record(fs, dir, name, len, ino, &at);
    if (IS_ERR(b)) return PTR_ERR(b);
    if (!di->entries) return -EUCLEAN;
    struct mnfs_dir_block *d = dir_of(b);
    u32 size = DIRENT_SIZE(record(d, at)->len);
    memmove((u8 *)d + at, (u8 *)d + at + size, d->used - at - size);
    d->used -= size;
    d->count--;
    memset((u8 *)d + d->used, 0, size);
    if (--di->entries || di->size == MNFS_BLOCK) return 0;

    /* Empty again: start over with a single leaf. */
    b = read_dir_block(fs, dir, 0, true);
    if (IS_ERR(b)) return PTR_ERR(b);
    init_block(dir_of(b), b->block, (u32)dir->ino, 0);
    di->size = MNFS_BLOCK;
    bool more;
    int error = extent_cut(fs, dir, 1, &more);
    return !error && more ? orphan_add(fs, dir) : error;
}
