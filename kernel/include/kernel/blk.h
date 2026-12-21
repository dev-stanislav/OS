/* Block devices, partitions and the block cache. */
#pragma once

#include <kernel/list.h>
#include <kernel/sync.h>
#include <kernel/types.h>

struct block_device;

/* Synchronous requests in thread context.  `buf` is direct-mapped kernel
 * memory (kmalloc, pages, cache buffers), at least 16-byte aligned; drivers
 * may program DMA with virt_to_phys(buf).  Return 0 or -EIO etc. */
struct block_ops {
    int (*read)(struct block_device *bd, u64 lba, u32 count, void *buf);
    int (*write)(struct block_device *bd, u64 lba, u32 count, const void *buf);
    int (*flush)(struct block_device *bd);              /* may be NULL */
};

#define BLK_READONLY 1
#define BLK_PARTITION 2
#define BLK_REMOVABLE 4

struct block_device {
    char name[16];              /* "hda", "hda1", "sda", "vda", "ram0" */
    char model[48];
    const char *driver;
    u32 sector_size;            /* 512 */
    u64 sectors;
    u32 flags;
    u32 max_sectors;            /* per request; 0 = no limit */
    const struct block_ops *ops;
    void *priv;
    struct block_device *parent;        /* partitions */
    u64 start;                  /* first sector on the parent */
    u8 part_type;               /* MBR type byte (GPT: mapped) */
    u32 open_count;             /* mounts and exclusive users */
    u64 read_ops, write_ops, read_sectors, write_sectors, errors;
    struct mutex lock;          /* serialises requests */
    struct mutex wb_lock;       /* one write-back batch at a time */
    struct list_node node;
    /* For devices that can go away; see blk_unregister(). */
    void (*release)(struct block_device *bd);           /* may be NULL */
    bool gone;                  /* every request fails */
    u64 removed_ns;             /* when it left the list of devices; 0 = it is there */
    u32 users;                  /* disks: open files and requests, partitions' too */
};

/* Registers the device, creates /dev/<name>, scans MBR/GPT partitions.
 * The structure must stay allocated. */
int blk_register(struct block_device *bd);
/* Writes everything back and removes the device and its partitions from /dev;
 * -EBUSY while one of them is mounted.  Descriptors may still be open: they get
 * errors, and the structure may only be used for the same device name again,
 * never freed. */
int blk_unregister_unused(struct block_device *bd);
/* A registered disk is gone, perhaps in the middle of being used.  All requests
 * for it and its partitions fail from now on, the names disappear and what the
 * cache could not write any more is lost.  Afterwards the driver is not called
 * again, except once for bd->release(bd): from a kernel thread, when no mount,
 * open file or cached block refers to the disk.  Then its memory may be freed. */
void blk_unregister(struct block_device *bd);
/* "hd" -> "hda", "hdb", ... */
void blk_alloc_name(const char *prefix, char *out, size_t size);
int blk_rescan(struct block_device *bd);        /* re-read partition table */
/* What these return stays valid for some seconds even if the device is removed
 * at once.  Whoever keeps it longer has to be counted in open_count. */
struct block_device *blk_find(const char *name);        /* "hda1", "/dev/hda1" */
struct block_device *blk_next(struct block_device *prev);       /* NULL = first*/

int blk_read(struct block_device *bd, u64 lba, u32 count, void *buf);
int blk_write(struct block_device *bd, u64 lba, u32 count, const void *buf);
int blk_flush(struct block_device *bd);

/* RAM disk over existing memory (read-write in RAM only). */
struct block_device *ramdisk_create(void *data, size_t size, bool readonly);

/* --- Block cache: 4 KiB buffers, write-back, LRU, shrinks under pressure --- */
#define BLOCK_SIZE 4096u
struct buf {
    struct block_device *bd;
    u64 block;                  /* in BLOCK_SIZE units */
    u8 *data;
    u32 refcount;
    bool valid, dirty;
    int error;                  /* of the last write-back; cleared by success */
    u32 checked;                /* filesystem's mark "contents validated as this
                                 * type"; 0 after every read from the device */
    void *owner;                /* journal: keep from being written early */
    u64 dirtied_ns, dirty_seq;
    struct mutex lock;          /* I/O in progress */
    struct list_node hash_node, lru_node, dirty_node;
    struct page *page;
};
struct buf *bread(struct block_device *bd, u64 block);  /* or ERR_PTR(-EIO) */
struct buf *bget(struct block_device *bd, u64 block);   /* contents undefined
                                                         * unless ->valid */
void bdirty(struct buf *b);     /* schedule write-back (a few seconds) */
int bwrite(struct buf *b);      /* write now, wait */
void brelse(struct buf *b);
void breadahead(struct block_device *bd, u64 block, u32 count);
int bsync(struct block_device *bd);     /* write all dirty buffers + flush;
                                         * NULL = every device */
void binvalidate(struct block_device *bd);      /* drop clean+dirty (umount) */
u64 bcache_bytes(void);

/* Ordering helpers for journals and other careful writers. */
struct buf *bfind(struct block_device *bd, u64 block);  /* cached or NULL */
void bforget(struct buf *b);    /* contents no longer matter: never write */
/* Write these (referenced) buffers if dirty, merging neighbours, and wait.
 * Does not flush the drive.  Owned buffers are skipped. */
int bwrite_many(struct buf **bufs, u32 count);
/* Byte ranges through the cache; short at the end of the device. */
ssize_t blk_pread(struct block_device *bd, void *buf, size_t n, u64 pos);
ssize_t blk_pwrite(struct block_device *bd, const void *buf, size_t n, u64 pos);
