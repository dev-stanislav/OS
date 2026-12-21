/* Mounting, superblock, group table and validated metadata reads. */
#define LOG_CHANNEL "mnfs"
#include "mnfs.h"

#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/mnfs.h>
#include <kernel/sched.h>
#include <kernel/string.h>

#define COMMIT_AGE (5 * NSEC_PER_SEC)

/* One line per problem, and an end to them on a badly damaged volume. */
void mnfs_complain(struct mnfs *fs, const char *fmt, ...)
{
    char text[128];
    va_list ap;
    if (++fs->complaints > 20) return;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    kerr("%s: damaged: %s%s", fs->bd->name, text,
         fs->complaints == 20 ? " (further messages suppressed)" : "");
}

/* --- Geometry --------------------------------------------------------------------- */
u64 group_end(const struct mnfs *fs, u32 g)
{
    return MIN(group_start(g) + MNFS_GROUP_BLOCKS, fs->sb.total_blocks);
}
u64 group_bitmap(const struct mnfs *fs, u32 g)
{
    return g ? group_start(g) : fs->sb.journal_start + fs->sb.journal_blocks;
}
u64 group_data(const struct mnfs *fs, u32 g)
{
    return group_bitmap(fs, g) + 2 + fs->sb.inodes_per_group / INODES_PER_BLOCK;
}

/* --- Checksums and validated reads --------------------------------------------------- */
u32 mnfs_node_crc(const struct mnfs *fs, void *block)
{
    struct mnfs_header *h = block;
    u32 stored = h->crc;
    h->crc = 0;
    u32 crc = crc32c(fs->seed, block, MNFS_BLOCK);
    h->crc = stored;
    return crc;
}
u32 mnfs_group_crc(const struct mnfs *fs, u32 g, struct mnfs_group *gd)
{
    u32 stored = gd->crc;
    gd->crc = 0;
    u32 crc = crc32c(crc32c(fs->seed, &g, 4), gd, sizeof(*gd));
    gd->crc = stored;
    return crc;
}

static bool group_valid(const struct mnfs *fs, u32 g, struct mnfs_group *gd)
{
    return mnfs_group_crc(fs, g, gd) == gd->crc && gd->block_bitmap == group_bitmap(fs, g) &&
           gd->inode_bitmap == gd->block_bitmap + 1 && gd->inode_table == gd->block_bitmap + 2 &&
           gd->free_blocks <= group_end(fs, g) - group_data(fs, g) &&
           gd->free_inodes <= fs->sb.inodes_per_group &&
           gd->directories <= fs->sb.inodes_per_group;
}
static bool node_valid(const struct mnfs *fs, const struct buf *b, enum meta_kind kind, u32 owner)
{
    const struct mnfs_header *h = (const void *)b->data;
    static const u32 magic[] = {[META_EXTENTS] = MNFS_EXTENT_MAGIC, [META_DIR] = MNFS_DIR_MAGIC,
                                [META_ORPHANS] = MNFS_ORPHAN_MAGIC};
    if (h->magic != magic[kind] || h->block != b->block) return false;
    if (mnfs_node_crc(fs, b->data) != h->crc) return false;
    if (kind == META_EXTENTS) {
        const struct mnfs_node *n = (const void *)b->data;
        return n->ino == owner && n->count && n->count <= MNFS_NODE_ENTRIES &&
               n->level < MNFS_MAX_DEPTH && extents_valid(fs, n->extents, n->count, !n->level);
    }
    if (kind == META_DIR) {
        const struct mnfs_dir_block *d = (const void *)b->data;
        return d->ino == owner && dir_block_valid(d);
    }
    return true;
}
static bool bitmap_valid(struct mnfs *fs, const struct buf *b, bool inodes)
{
    u32 g = (u32)(b->block / MNFS_GROUP_BLOCKS);
    struct buf *table = meta_read(fs, fs->sb.group_table + g / GROUPS_PER_BLOCK, META_GROUPS, 0);
    if (IS_ERR(table)) return false;
    const struct mnfs_group *gd = (const struct mnfs_group *)table->data + g % GROUPS_PER_BLOCK;
    u32 stored = inodes ? gd->inode_bitmap_crc : gd->block_bitmap_crc;
    brelse(table);
    return crc32c(fs->seed, b->data, MNFS_BLOCK) == stored;
}

struct buf *meta_read(struct mnfs *fs, u64 block, enum meta_kind kind, u32 owner)
{
    struct buf *b = bread(fs->bd, block);
    if (IS_ERR(b)) return b;
    if (b->checked != kind + 1u) {
        bool ok = true;
        if (kind == META_GROUPS) {
            u32 g = (u32)(block - fs->sb.group_table) * GROUPS_PER_BLOCK;
            struct mnfs_group *gd = (struct mnfs_group *)b->data;
            for (u32 i = 0; ok && i < GROUPS_PER_BLOCK && g + i < fs->sb.group_count; i++)
                ok = group_valid(fs, g + i, &gd[i]);
        } else if (kind == META_BLOCK_BITMAP || kind == META_INODE_BITMAP) {
            ok = bitmap_valid(fs, b, kind == META_INODE_BITMAP);
        } else if (kind >= META_EXTENTS) {
            ok = node_valid(fs, b, kind, owner);
        }
        if (!ok) goto bad;              /* inodes are checked one by one */
        b->checked = kind + 1;
    } else if ((kind == META_EXTENTS || kind == META_DIR) &&
               ((const struct mnfs_node *)b->data)->ino != owner) {
        goto bad;                       /* both have the inode at offset 16 */
    }
    return b;
bad:
    mnfs_complain(fs, "metadata block %llu (kind %u)", (unsigned long long)block, kind);
    brelse(b);
    return ERR_PTR(-EUCLEAN);
}

/* The counters of one group table block changed. */
void group_reload(struct mnfs *fs, u64 table_block, const struct buf *b)
{
    const struct mnfs_group *gd = (const struct mnfs_group *)b->data;
    u32 g = (u32)(table_block - fs->sb.group_table) * GROUPS_PER_BLOCK;
    for (u32 i = 0; i < GROUPS_PER_BLOCK && g + i < fs->sb.group_count; i++) {
        struct group_info *gi = &fs->groups[g + i];
        fs->free_blocks += (u64)gd[i].free_blocks - gi->free_blocks;
        fs->free_inodes += (u64)gd[i].free_inodes - gi->free_inodes;
        *gi = (struct group_info){gd[i].free_blocks, gd[i].free_inodes, gd[i].directories};
    }
}

/* --- Superblock -------------------------------------------------------------------------- */
static u32 super_crc(const struct mnfs_super *sb)
{
    struct mnfs_super copy = *sb;
    copy.crc = 0;
    return crc32c(0, &copy, sizeof(copy));
}
static bool super_valid(const struct mnfs_super *sb, u64 device_blocks)
{
    if (memcmp(sb->magic, MNFS_MAGIC, 8) || super_crc(sb) != sb->crc) return false;
    if (sb->version != MNFS_VERSION || sb->block_size != MNFS_BLOCK ||
        sb->blocks_per_group != MNFS_GROUP_BLOCKS || sb->inode_size != sizeof(struct mnfs_inode))
        return false;
    if (sb->total_blocks < 512 || sb->total_blocks > MNFS_MAX_BLOCKS ||
        sb->total_blocks > device_blocks)
        return false;
    if (sb->group_count != (sb->total_blocks + MNFS_GROUP_BLOCKS - 1) / MNFS_GROUP_BLOCKS)
        return false;
    if (!sb->inodes_per_group || sb->inodes_per_group > 32768 ||
        sb->inodes_per_group % INODES_PER_BLOCK)
        return false;
    if (sb->orphan_blocks < 1 || sb->orphan_blocks > 16 || sb->journal_blocks < 128 ||
        sb->journal_blocks > 8192 || sb->group_table != MNFS_GROUP_TABLE ||
        sb->orphan_start != sb->group_table + DIV_ROUND_UP(sb->group_count, GROUPS_PER_BLOCK) ||
        sb->journal_start != sb->orphan_start + sb->orphan_blocks)
        return false;
    /* The metadata of the first and the last group must fit. */
    u64 meta = 2 + sb->inodes_per_group / INODES_PER_BLOCK, last = group_start(sb->group_count - 1);
    u64 first = sb->journal_start + sb->journal_blocks + meta;
    return first < MIN(sb->total_blocks, (u64)MNFS_GROUP_BLOCKS) &&
           (sb->group_count == 1 || last + meta < sb->total_blocks);
}

static u64 device_blocks(const struct block_device *bd) { return bd->sectors / (MNFS_BLOCK / 512); }
static int super_read(struct block_device *bd, struct mnfs_super *sb, bool *backup)
{
    u64 blocks = device_blocks(bd);
    u64 places[] = {MNFS_SUPER_BLOCK, blocks ? blocks - 1 : 0};
    int error = -EINVAL;
    for (int i = 0; i < 2; i++) {
        struct buf *b = bread(bd, places[i]);
        if (IS_ERR(b)) {
            error = PTR_ERR(b);
            continue;
        }
        memcpy(sb, b->data, sizeof(*sb));
        brelse(b);
        if (!super_valid(sb, blocks)) continue;
        *backup = i == 1;
        return 0;
    }
    return error;
}
static int super_write(struct mnfs *fs)
{
    int result = 0;
    u64 places[] = {MNFS_SUPER_BLOCK, fs->sb.total_blocks - 1};
    fs->sb.crc = super_crc(&fs->sb);
    for (int i = 0; i < 2; i++) {
        struct buf *b = bget(fs->bd, places[i]);
        int error = IS_ERR(b) ? PTR_ERR(b) : 0;
        if (!error) {
            memset(b->data, 0, MNFS_BLOCK);
            memcpy(b->data, &fs->sb, sizeof(fs->sb));
            error = bwrite(b);
            if (!error) error = blk_flush(fs->bd);
            brelse(b);
        }
        if (error && !result) result = error;
    }
    return result;
}

bool mnfs_probe(struct block_device *bd, char *label, size_t size)
{
    struct mnfs_super sb;
    bool backup;
    if (super_read(bd, &sb, &backup)) return false;
    sb.label[sizeof(sb.label) - 1] = 0;
    if (label) strlcpy(label, sb.label, size);
    return true;
}

/* --- Mount -------------------------------------------------------------------------------- */
static void commit_thread(void *arg)
{
    struct mnfs *fs = arg;
    while (!fs->stop) {
        wait_event_timeout_nointr(&fs->wake, fs->stop, COMMIT_AGE / 2);
        if (fs->stop) break;
        mutex_lock(&fs->lock);
        if (fs->tx_count && ktime_ns() - fs->tx_started >= COMMIT_AGE) journal_commit(fs);
        mutex_unlock(&fs->lock);
    }
    fs->stopped = true;
    waitq_wake_all(&fs->wake);
}
/* Start changing the volume: mark it dirty and commit periodically. */
static int go_writable(struct mnfs *fs)
{
    if (fs->bd->flags & BLK_READONLY) return -EROFS;
    if (fs->sb.ro_compat) return -EROFS;        /* no such feature is known */
    fs->sb.state &= ~(u32)MNFS_STATE_CLEAN;
    fs->sb.mount_count++;
    fs->sb.last_mount = realtime_ns();
    int error = super_write(fs);
    if (error) return error;
    fs->readonly = false;
    fs->stop = fs->stopped = false;
    if (!kthread_create("mnfs", commit_thread, fs)) {
        fs->readonly = true;
        return -ENOMEM;
    }
    return orphan_process(fs);
}
/* Commit, empty the journal and mark the volume clean. */
static int go_readonly(struct mnfs *fs)
{
    fs->stop = true;
    waitq_wake_all(&fs->wake);
    wait_event(&fs->wake, fs->stopped);
    mutex_lock(&fs->lock);
    int error = journal_commit(fs);
    if (!error) error = journal_checkpoint(fs);
    bool damaged = fs->readonly || fs->complaints;
    fs->readonly = true;
    if (!error && damaged) fs->sb.state |= MNFS_STATE_ERRORS;
    if (!error) {
        fs->sb.state |= MNFS_STATE_CLEAN;
        error = super_write(fs);
    }
    mutex_unlock(&fs->lock);
    return error;
}

static void destroy(struct mnfs *fs)
{
    while (fs->spare_count) kfree(fs->spare[--fs->spare_count]);
    kfree(fs->freed.v);
    kfree(fs->data.v);
    kfree(fs->staging);
    vfree(fs->groups);
    kfree(fs);
}

static int load_groups(struct mnfs *fs)
{
    for (u32 g = 0; g < fs->sb.group_count; g += GROUPS_PER_BLOCK) {
        u64 block = fs->sb.group_table + g / GROUPS_PER_BLOCK;
        struct buf *b = meta_read(fs, block, META_GROUPS, 0);
        if (IS_ERR(b)) return PTR_ERR(b);
        group_reload(fs, block, b);
        brelse(b);
    }
    return 0;
}

static int mnfs_mount(struct mount *mnt, const char *options, struct vnode **root)
{
    struct block_device *bd = mnt->bdev;
    if (!bd) return -ENODEV;
    struct mnfs *fs = kzalloc(sizeof(*fs));
    if (!fs) return -ENOMEM;
    fs->mnt = mnt;
    fs->bd = bd;
    fs->readonly = true;
    mutex_init(&fs->lock);
    waitq_init(&fs->wake);
    list_init(&fs->tx_bufs);
    fs->stopped = true;

    bool backup = false;
    int error = super_read(bd, &fs->sb, &backup);
    if (error) goto fail;
    if (backup) kwarn("%s: using the backup superblock", bd->name);
    if (fs->sb.incompat & ~(u32)MNFS_INCOMPAT_KNOWN) {
        kerr("%s: unsupported features %#x", bd->name, fs->sb.incompat);
        error = -ENOTSUP;
        goto fail;
    }
    fs->seed = crc32c(0, fs->sb.uuid, sizeof(fs->sb.uuid));
    fs->groups = vzalloc(fs->sb.group_count * sizeof(*fs->groups));
    for (fs->staging_blocks = 32; fs->staging_blocks; fs->staging_blocks /= 2)
        if ((fs->staging = kmalloc(fs->staging_blocks * MNFS_BLOCK))) break;
    error = -ENOMEM;
    if (!fs->groups || !fs->staging) goto fail;

    error = journal_load(fs);
    if (!error) error = load_groups(fs);
    if (error) goto fail;
    if (fs->sb.state & MNFS_STATE_ERRORS)
        kwarn("%s: errors were found on this volume; run fsck", bd->name);
    mnt->priv = fs;
    memcpy(mnt->label, fs->sb.label, sizeof(mnt->label));
    mnt->label[sizeof(mnt->label) - 1] = 0;

    if (!(mnt->flags & MS_RDONLY)) {
        error = go_writable(fs);
        if (error == -EROFS) {
            kwarn("%s: mounted read-only", bd->name);
            mnt->flags |= MS_RDONLY;
        } else if (error) {
            goto fail_running;
        }
    }
    struct vnode *vn = mnfs_iget(fs, MNFS_ROOT_INO);
    error = IS_ERR(vn) ? PTR_ERR(vn) : 0;
    if (!error && !S_ISDIR(vn->mode)) {
        vnode_put(vn);
        error = -EUCLEAN;
    }
    if (error) goto fail_running;
    kinfo("%s: \"%s\", %llu of %llu MiB free", bd->name, mnt->label,
          (unsigned long long)(fs->free_blocks >> 8), (unsigned long long)(fs->sb.total_blocks >> 8));
    *root = vn;
    return 0;

fail_running:
    if (!fs->stopped) go_readonly(fs);
    mnt->priv = NULL;
fail:
    binvalidate(bd);
    destroy(fs);
    return error;
}

static int mnfs_unmount(struct mount *mnt)
{
    struct mnfs *fs = mnt->priv;
    int error = fs->stopped ? 0 : go_readonly(fs);
    binvalidate(fs->bd);
    mnt->priv = NULL;
    destroy(fs);
    return error;
}

static int mnfs_sync(struct mount *mnt)
{
    struct mnfs *fs = mnt->priv;
    mutex_lock(&fs->lock);
    int error = fs->stopped ? 0 : journal_commit(fs);
    mutex_unlock(&fs->lock);
    return error;
}

static int mnfs_remount(struct mount *mnt, u32 flags)
{
    struct mnfs *fs = mnt->priv;
    if (flags & MS_RDONLY) return fs->stopped ? 0 : go_readonly(fs);
    if (!fs->readonly) return 0;
    if (fs->failed || !fs->stopped) return -EROFS;      /* stopped after an error */
    return go_writable(fs);
}

static int mnfs_statfs(struct mount *mnt, struct statfs *out)
{
    struct mnfs *fs = mnt->priv;
    u64 usable = 0;
    memset(out, 0, sizeof(*out));
    for (u32 g = 0; g < fs->sb.group_count; g++) usable += group_end(fs, g) - group_data(fs, g);
    strlcpy(out->f_fstype, "mnfs", sizeof(out->f_fstype));
    out->f_blocks = usable - 1;                         /* the backup superblock */
    out->f_bfree = out->f_bavail = fs->free_blocks + fs->freed_blocks;
    out->f_files = (u64)fs->sb.group_count * fs->sb.inodes_per_group;
    out->f_ffree = fs->free_inodes;
    out->f_bsize = MNFS_BLOCK;
    out->f_flags = mnt->flags;
    out->f_namelen = MNFS_NAME_MAX;
    memcpy(&out->f_fsid, fs->sb.uuid, sizeof(out->f_fsid));
    memcpy(out->f_label, mnt->label, sizeof(out->f_label));
    return 0;
}

struct fs_type mnfs_type = {
    .name = "mnfs",
    .needs_device = true,
    .mount = mnfs_mount,
    .unmount = mnfs_unmount,
    .sync = mnfs_sync,
    .remount = mnfs_remount,
    .statfs = mnfs_statfs,
};
static int mnfs_init(void) { return fs_register(&mnfs_type); }
INITCALL_FS(mnfs_init);
