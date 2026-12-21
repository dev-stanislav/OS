/* Shared by the files of the block layer only. */
#pragma once

#include <kernel/blk.h>

#define SECTOR_SHIFT 9
#define SECTORS_PER_BLOCK (BLOCK_SIZE >> SECTOR_SHIFT)

extern struct mutex blk_list_lock;

int blk_init(void);
void bcache_start(void);        /* idempotent; called by blk_register() */
/* -EIO when the device refuses writes and dirty data piles up. */
int bcache_throttle(struct block_device *bd);
/* Drops all buffers that nobody holds.  Returns how many are left and adds the
 * number of those that were never written to *lost. */
u32 bcache_forget(struct block_device *bd, u32 *lost);
/* Gives removed devices back that nobody uses any more; called now and then. */
void blk_reap(void);

/* One entry of a partition table. */
struct part_entry {
    u32 number;                 /* 1... as in "hda1" */
    u64 start, sectors;
    u8 type;
};
#define MAX_PARTITIONS 128

/* loop.c: attaching returns the number n of /dev/loop<n>. */
struct file;
int loop_attach(struct file *f, u32 flags);
int loop_detach(u32 n);

/* Fills `out`; returns the number of partitions (0 = no table) or -errno. */
int partition_scan(struct block_device *bd, struct part_entry *out, u32 max);
