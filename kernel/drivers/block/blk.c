/* Block devices: registration, names, /dev nodes, partitions, statistics. */
#define LOG_CHANNEL "blk"
#include "blk_internal.h"

#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>
#include <kernel/time.h>
#include <kernel/vfs.h>
#include <minios/block.h>

static list_t devices = LIST_INIT(devices);
/* Partitions that disappeared in a rescan.  Open descriptors may still point
 * to them, so they are kept (with zero sectors) and recycled by name. */
static list_t retired = LIST_INIT(retired);
/* Unregistered disks and their partitions, until nobody uses them. */
static list_t removed = LIST_INIT(removed);
#define REMOVAL_GRACE (3 * NSEC_PER_SEC)        /* for users of blk_find() */
/* Held while the list changes and while somebody walks it across I/O. */
struct mutex blk_list_lock = MUTEX_INIT(blk_list_lock);

static struct block_device *disk_of(struct block_device *bd)
{
    while (bd->parent) bd = bd->parent;
    return bd;
}

/* --- Requests ------------------------------------------------------------- */
static int submit(struct block_device *bd, u64 lba, u32 count, void *buf, bool write)
{
    if (!count) return 0;
    if (lba >= bd->sectors || count > bd->sectors - lba) return -EIO;
    if (write && (bd->flags & BLK_READONLY)) return -EROFS;

    struct block_device *dev = bd;
    while (dev->parent) {
        lba += dev->start;
        dev = dev->parent;
        if (lba >= dev->sectors || count > dev->sectors - lba) return -EIO;
    }
    if (write && (dev->flags & BLK_READONLY)) return -EROFS;

    u8 *p = buf;
    u32 left = count, limit = dev->max_sectors ? dev->max_sectors : count;
    int error = 0;
    dev->users++;
    mutex_lock(&dev->lock);
    while (left && !error) {
        if (dev->gone) {                /* while waiting for the lock, for example */
            error = -EIO;
            break;
        }
        u32 n = MIN(left, limit);
        error = write ? dev->ops->write(dev, lba, n, p) : dev->ops->read(dev, lba, n, p);
        lba += n;
        p += (size_t)n << SECTOR_SHIFT;
        left -= n;
    }
    mutex_unlock(&dev->lock);

    for (struct block_device *d = bd; d; d = d->parent) {
        if (error) d->errors++;
        else if (write) d->write_ops++, d->write_sectors += count;
        else d->read_ops++, d->read_sectors += count;
    }
    dev->users--;
    return error;
}
int blk_read(struct block_device *bd, u64 lba, u32 count, void *buf)
{
    return submit(bd, lba, count, buf, false);
}
int blk_write(struct block_device *bd, u64 lba, u32 count, const void *buf)
{
    return submit(bd, lba, count, (void *)buf, true);
}
int blk_flush(struct block_device *bd)
{
    bd = disk_of(bd);
    if (bd->gone) return -EIO;
    if (!bd->ops->flush || (bd->flags & BLK_READONLY)) return 0;
    bd->users++;
    mutex_lock(&bd->lock);
    int error = bd->gone ? -EIO : bd->ops->flush(bd);
    mutex_unlock(&bd->lock);
    if (error) bd->errors++;
    bd->users--;
    return error;
}

/* --- Names ---------------------------------------------------------------- */
struct block_device *blk_next(struct block_device *prev)
{
    if (prev && prev->removed_ns) return NULL;  /* nobody knows what came next */
    struct list_node *next = prev ? prev->node.next : devices.next;
    return next == &devices ? NULL : list_entry(next, struct block_device, node);
}
struct block_device *blk_find(const char *name)
{
    struct block_device *bd;
    if (!strncmp(name, "/dev/", 5)) name += 5;
    list_for_each(bd, &devices, node)
        if (!strcmp(bd->name, name)) return bd;
    return NULL;
}
static bool disk_in_use(const struct block_device *disk)       /* a removed one */
{
    struct block_device *part;
    if (disk->users || disk->open_count) return true;
    list_for_each(part, &removed, node)
        if (part->parent == disk && part->open_count) return true;
    return false;
}
static bool name_taken(const char *name)
{
    struct block_device *bd;
    if (blk_find(name)) return true;
    /* Pulled out while it is mounted: another disk of that name would only
     * cause confusion. */
    list_for_each(bd, &removed, node)
        if (!bd->parent && !strcmp(bd->name, name) && disk_in_use(bd)) return true;
    return false;
}
void blk_alloc_name(const char *prefix, char *out, size_t size)
{
    for (u32 i = 0; i < 26 * 27; i++) {
        if (i < 26) snprintf(out, size, "%s%c", prefix, 'a' + i);
        else snprintf(out, size, "%s%c%c", prefix, 'a' + i / 26 - 1, 'a' + i % 26);
        if (!name_taken(out)) return;
    }
}

static int rescan(struct block_device *bd);

/* --- /dev/<name>: raw access through the cache ------------------------------ */
static bool related(const struct block_device *a, const struct block_device *b)
{
    return a == b || a->parent == b || b->parent == a;
}
static bool in_use(const struct block_device *bd)
{
    struct block_device *d;
    list_for_each(d, &devices, node)
        if (d->open_count && related(d, bd)) return true;
    return false;
}
/* The disk and its partitions have separate caches of the same sectors: hand
 * the data over when somebody starts or stops using another view.  Called with
 * blk_list_lock. */
static int sync_views(struct block_device *bd)
{
    struct block_device *d;
    int error = 0;
    list_for_each(d, &devices, node) {
        if (!related(d, bd) || d->open_count) continue;
        int e = bsync(d);
        if (e && !error) error = e;
        if (!e) binvalidate(d);
    }
    return error;
}
static int blkdev_open(struct vnode *vn, struct file *f)
{
    struct block_device *bd = vn->dev_priv, *d = NULL;
    bool write = (f->flags & O_ACCMODE) != O_RDONLY;
    /* Something may have kept the node of a disk that is long gone. */
    while ((d = blk_next(d)) && d != bd) {}
    if (!d || !bd->sectors) return -ENXIO;
    if (write && (bd->flags & BLK_READONLY)) return -EROFS;
    f->priv = bd;
    disk_of(bd)->users++;
    vn->size = bd->sectors << SECTOR_SHIFT;
    mutex_lock(&blk_list_lock);
    sync_views(bd);
    mutex_unlock(&blk_list_lock);
    return 0;
}
static ssize_t blkdev_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    ssize_t done = blk_pread(f->priv, buf, n, *pos);
    if (done > 0) *pos += (u64)done;
    return done;
}
static ssize_t blkdev_write(struct file *f, const void *buf, size_t n, u64 *pos)
{
    struct block_device *bd = f->priv;
    if (in_use(bd)) return -EBUSY;      /* never scribble over a mounted disk */
    ssize_t done = blk_pwrite(bd, buf, n, *pos);
    if (done > 0) *pos += (u64)done;
    return done;
}
static int blkdev_fsync(struct file *f) { return bsync(f->priv); }
static long blkdev_ioctl(struct file *f, u32 cmd, uintptr_t arg)
{
    struct block_device *bd = f->priv;
    if (cmd == BLKFLUSH) return bsync(bd);
    if (cmd != BLKRESCAN) return -ENOTTY;
    if ((f->flags & O_ACCMODE) == O_RDONLY) return -EBADF;
    return blk_rescan(bd);
}
static void blkdev_release(struct file *f)
{
    struct block_device *bd = f->priv;
    if ((f->flags & O_ACCMODE) != O_RDONLY) {
        mutex_lock(&blk_list_lock);
        if (sync_views(bd)) kwarn("%s: writing back failed", bd->name);
        /* An installer may just have written a new partition table. */
        if (!bd->parent && bd->sectors) rescan(bd);
        mutex_unlock(&blk_list_lock);
    }
    disk_of(bd)->users--;
}
static const struct file_ops blkdev_ops = {
    .open = blkdev_open,
    .release = blkdev_release,
    .read = blkdev_read,
    .write = blkdev_write,
    .fsync = blkdev_fsync,
    .ioctl = blkdev_ioctl,
};

/* --- Registration ----------------------------------------------------------- */
static int add_device(struct block_device *bd)
{
    mutex_init(&bd->lock);
    mutex_init(&bd->wb_lock);
    int error = devfs_register(bd->name, S_IFBLK | 0600, &blkdev_ops, bd);
    if (error) return error;
    list_push_back(&devices, &bd->node);
    return 0;
}
static struct block_device *new_partition(struct block_device *disk, u32 number)
{
    struct block_device *bd;
    char name[24];
    size_t n = strlen(disk->name);
    bool digit = n && disk->name[n - 1] >= '0' && disk->name[n - 1] <= '9';
    if (snprintf(name, sizeof(name), "%s%s%u", disk->name, digit ? "p" : "", number) >=
        (int)sizeof(bd->name))
        return NULL;
    list_for_each(bd, &retired, node) {
        if (bd->parent == disk && !strcmp(bd->name, name)) {
            list_remove(&bd->node);
            return bd;
        }
    }
    bd = kzalloc(sizeof(*bd));
    if (bd) strlcpy(bd->name, name, sizeof(bd->name));
    return bd;
}
static void add_partitions(struct block_device *disk)
{
    struct part_entry *parts = kcalloc(MAX_PARTITIONS, sizeof(*parts));
    if (!parts) return;
    int count = partition_scan(disk, parts, MAX_PARTITIONS);
    if (count < 0) kwarn("%s: cannot read the partition table (%d)", disk->name, count);
    for (int i = 0; i < count; i++) {
        struct block_device *bd = new_partition(disk, parts[i].number);
        if (!bd) break;
        bd->driver = disk->driver;
        bd->sector_size = disk->sector_size;
        bd->flags = (disk->flags & (BLK_READONLY | BLK_REMOVABLE)) | BLK_PARTITION;
        bd->ops = disk->ops;
        bd->parent = disk;
        bd->start = parts[i].start;
        bd->sectors = parts[i].sectors;
        bd->part_type = parts[i].type;
        if (add_device(bd)) {
            bd->sectors = 0;
            list_push_back(&retired, &bd->node);
            continue;
        }
        kinfo("%s: %llu MiB, type %02x", bd->name,
              (unsigned long long)(bd->sectors >> 11), bd->part_type);
    }
    kfree(parts);
}

int blk_register(struct block_device *bd)
{
    if (!bd->name[0] || !bd->ops || !bd->ops->read || !bd->ops->write) return -EINVAL;
    if (bd->sector_size != 512) return -EINVAL;
    bcache_start();
    mutex_lock(&blk_list_lock);
    int error = blk_find(bd->name) ? -EEXIST : add_device(bd);
    if (error) goto out;
    kinfo("%s: %s, %llu MiB%s", bd->name, bd->model[0] ? bd->model : bd->driver,
          (unsigned long long)(bd->sectors >> 11),
          bd->flags & BLK_READONLY ? ", read-only" : "");
    if (bd->sectors) add_partitions(bd);
out:
    mutex_unlock(&blk_list_lock);
    return error;
}

/* Writes everything back and retires the partitions, unless something is mounted. */
static int drop_partitions(struct block_device *bd)
{
    struct block_device *part, *tmp;
    if (in_use(bd)) return -EBUSY;
    int error = sync_views(bd);
    if (error) return error;
    list_for_each_safe(part, tmp, &devices, node) {
        if (part->parent != bd) continue;
        devfs_unregister(part->name);
        list_remove(&part->node);
        part->sectors = 0;
        list_push_back(&retired, &part->node);
    }
    return 0;
}
static int rescan(struct block_device *bd)
{
    int error = drop_partitions(bd);
    if (!error && bd->sectors) add_partitions(bd);
    return error;
}
int blk_rescan(struct block_device *bd)
{
    if (bd->parent) return -EINVAL;
    mutex_lock(&blk_list_lock);
    int error = rescan(bd);
    mutex_unlock(&blk_list_lock);
    return error;
}

int blk_unregister_unused(struct block_device *bd)
{
    if (bd->parent) return -EINVAL;
    mutex_lock(&blk_list_lock);
    int error = blk_find(bd->name) == bd ? drop_partitions(bd) : -ENODEV;
    if (!error) {
        devfs_unregister(bd->name);
        list_remove(&bd->node);
        bd->sectors = 0;                /* for descriptors that are still open */
    }
    mutex_unlock(&blk_list_lock);
    return error;
}

/* --- Removal ---------------------------------------------------------------- */
static void retire_partitions(struct block_device *disk, list_t *list)
{
    struct block_device *d, *tmp;
    list_for_each_safe(d, tmp, list, node) {
        if (d != disk && d->parent != disk) continue;
        if (list == &devices) devfs_unregister(d->name);
        list_remove(&d->node);
        list_push_back(&removed, &d->node);
        d->gone = true;
        d->sectors = 0;
        d->removed_ns = ktime_ns();
    }
}
void blk_unregister(struct block_device *bd)
{
    /* First, so that whoever holds the lock and works on this disk gives up. */
    bd->gone = true;
    bd->sectors = 0;
    mutex_lock(&blk_list_lock);
    retire_partitions(bd, &devices);
    retire_partitions(bd, &retired);
    mutex_lock(&bd->lock);              /* the driver finishes its last request */
    mutex_unlock(&bd->lock);
    struct block_device *d;
    u32 lost = 0;
    list_for_each(d, &removed, node)
        if (d == bd || d->parent == bd) bcache_forget(d, &lost);
    mutex_unlock(&blk_list_lock);
    if (lost) kwarn("%s: removed before %u KiB were written", bd->name, lost * (BLOCK_SIZE / 1024));
}
/* Takes a disk that nobody uses off the list, or returns NULL. */
static struct block_device *take_unused(void)
{
    struct block_device *disk, *d, *tmp;
    list_for_each(disk, &removed, node) {
        if (disk->parent || ktime_ns() - disk->removed_ns < REMOVAL_GRACE) continue;
        if (disk_in_use(disk)) continue;
        u32 used = 0, lost = 0;
        list_for_each(d, &removed, node)
            if (d == disk || d->parent == disk) used += bcache_forget(d, &lost);
        if (used) continue;
        list_for_each_safe(d, tmp, &removed, node) {
            if (d->parent != disk) continue;
            list_remove(&d->node);
            kfree(d);
        }
        list_remove(&disk->node);
        return disk;
    }
    return NULL;
}
void blk_reap(void)
{
    struct block_device *disk;
    while (!list_empty(&removed)) {
        mutex_lock(&blk_list_lock);
        disk = take_unused();
        mutex_unlock(&blk_list_lock);
        if (!disk) break;
        if (disk->release) disk->release(disk);
    }
}

/* --- sysinfo(SYSINFO_BLOCKDEVS) ------------------------------------------------ */
static ssize_t blockdevs_info(void *buf, size_t size, uintptr_t arg)
{
    struct si_blockdev *out = buf;
    size_t room = size / sizeof(*out), n = 0;
    struct block_device *bd;
    list_for_each(bd, &devices, node) {
        if (n++ >= room) continue;
        struct si_blockdev *si = &out[n - 1];
        memset(si, 0, sizeof(*si));
        strlcpy(si->name, bd->name, sizeof(si->name));
        strlcpy(si->model, bd->model, sizeof(si->model));
        if (bd->driver) strlcpy(si->driver, bd->driver, sizeof(si->driver));
        if (bd->parent) strlcpy(si->parent, bd->parent->name, sizeof(si->parent));
        si->size = bd->sectors << SECTOR_SHIFT;
        si->sector_size = bd->sector_size;
        si->flags = bd->flags;
        si->part_type = bd->part_type;
        si->start = bd->start << SECTOR_SHIFT;
        si->read_bytes = bd->read_sectors << SECTOR_SHIFT;
        si->write_bytes = bd->write_sectors << SECTOR_SHIFT;
        si->read_ops = bd->read_ops;
        si->write_ops = bd->write_ops;
        si->errors = bd->errors;
    }
    return (ssize_t)(n * sizeof(*out));
}
int blk_init(void) { return sysinfo_register(SYSINFO_BLOCKDEVS, blockdevs_info); }
INITCALL_FS(blk_init);
