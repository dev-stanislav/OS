/* Tests of the block layer on a RAM backed device that can fail on demand. */
#include "blk_internal.h"

#include <kernel/ktest.h>
#include <kernel/mm.h>
#include <kernel/sched.h>
#include <kernel/string.h>

#define DISK_SECTORS 4099u              /* deliberately not a multiple of 8 */
static u8 *disk;
static struct block_device dev;
static u32 reads, writes, flushes, largest;
static u64 bad_lba = UINT64_MAX;        /* requests touching it fail */
static bool fail_writes;

static int fake_read(struct block_device *bd, u64 lba, u32 count, void *buf)
{
    reads++;
    largest = MAX(largest, count);
    if (bad_lba - lba < count) return -EIO;
    thread_sleep_ns(1000);
    memcpy(buf, disk + lba * 512, count * 512);
    return 0;
}
static int fake_write(struct block_device *bd, u64 lba, u32 count, const void *buf)
{
    writes++;
    largest = MAX(largest, count);
    if (fail_writes || bad_lba - lba < count) return -EIO;
    memcpy(disk + lba * 512, buf, count * 512);
    thread_sleep_ns(1000);
    return 0;
}
static int fake_flush(struct block_device *bd) { flushes++; return 0; }
static const struct block_ops fake_ops = {fake_read, fake_write, fake_flush};

static bool setup(void)
{
    if (!disk) {
        disk = vmalloc(DISK_SECTORS * 512);
        if (!disk) return false;
        memset(disk, 0, DISK_SECTORS * 512);
        strlcpy(dev.name, "tst", sizeof(dev.name));
        dev.driver = "test";
        dev.sector_size = 512;
        dev.sectors = DISK_SECTORS;
        dev.ops = &fake_ops;
        if (blk_register(&dev)) return false;
    }
    bad_lba = UINT64_MAX;
    fail_writes = false;
    bsync(&dev);
    binvalidate(&dev);
    for (u32 i = 0; i < DISK_SECTORS * 512; i++) disk[i] = (u8)(i / 512 + i);
    disk[510] = 0;
    reads = writes = flushes = largest = 0;
    return true;
}

KTEST(blk_bounds)
{
    u8 *buf = kmalloc(4096);
    KEXPECT(setup() && buf);
    KEXPECT_EQ(blk_read(&dev, DISK_SECTORS - 1, 1, buf), 0);
    KEXPECT_EQ(blk_read(&dev, DISK_SECTORS - 1, 2, buf), -EIO);
    KEXPECT_EQ(blk_read(&dev, DISK_SECTORS, 1, buf), -EIO);
    KEXPECT_EQ(blk_read(&dev, UINT64_MAX, 1, buf), -EIO);
    KEXPECT_EQ(blk_read(&dev, 0, 0, buf), 0);
    dev.max_sectors = 3;
    memset(buf, 0, 4096);
    largest = 0;
    KEXPECT_EQ(blk_read(&dev, 5, 8, buf), 0);
    dev.max_sectors = 0;
    KEXPECT_EQ(largest, 3);
    KEXPECT(!memcmp(buf, disk + 5 * 512, 4096));
    KEXPECT(blk_find("/dev/tst") == &dev && blk_find("tst") == &dev && !blk_find("tst9"));
    char name[8];
    blk_alloc_name("ts", name, sizeof(name));
    KEXPECT(!strcmp(name, "tsa"));
    kfree(buf);
}

KTEST(blk_pread_pwrite_unaligned)
{
    KEXPECT(setup());
    u32 size = 40000;
    u8 *a = kmalloc(size), *model = vmalloc(DISK_SECTORS * 512);
    KEXPECT(a && model);
    memcpy(model, disk, DISK_SECTORS * 512);
    u32 seed = 1;
    for (int i = 0; i < 400; i++) {
        seed = seed * 1103515245 + 12345;
        u32 pos = (seed >> 4) % (DISK_SECTORS * 512), n = (seed >> 9) % size;
        ssize_t want = MIN(n, DISK_SECTORS * 512 - pos);
        if (i & 1) {
            memset(a, i, n);
            KEXPECT_EQ(blk_pwrite(&dev, a, n, pos), want);
            memset(model + pos, i, (size_t)want);
        } else {
            KEXPECT_EQ(blk_pread(&dev, a, n, pos), want);
            KEXPECT(!memcmp(a, model + pos, (size_t)want));
        }
    }
    KEXPECT_EQ(blk_pread(&dev, a, 10, DISK_SECTORS * 512), 0);
    KEXPECT_EQ(blk_pwrite(&dev, a, 10, DISK_SECTORS * 512), -ENOSPC);
    KEXPECT_EQ(bsync(&dev), 0);
    KEXPECT(flushes > 0);
    KEXPECT(!memcmp(disk, model, DISK_SECTORS * 512));
    kfree(a);
    vfree(model);
}

KTEST(blk_cache_writeback)
{
    KEXPECT(setup());
    struct buf *b[8];
    for (int i = 0; i < 8; i++) {
        b[i] = bget(&dev, 10 + (u64)(i * 5 % 8));
        KEXPECT(!IS_ERR(b[i]) && !b[i]->valid);
        memset(b[i]->data, 0x40 + i, BLOCK_SIZE);
        bdirty(b[i]);
    }
    b[2]->owner = &dev;                 /* pinned by a pretended journal */
    thread_sleep_ns(3 * NSEC_PER_SEC);
    KEXPECT_EQ(writes, 0);              /* younger than five seconds */
    thread_sleep_ns(5 * NSEC_PER_SEC);
    KEXPECT_EQ(writes, 2);              /* neighbours merged around the hole */
    KEXPECT(b[2]->dirty && !b[3]->dirty);
    KEXPECT(disk[(10 + 10 % 8) * 4096] != 0x42);
    KEXPECT_EQ(bsync(&dev), 0);
    KEXPECT(b[2]->dirty);
    b[2]->owner = NULL;
    KEXPECT_EQ(bwrite(b[2]), 0);
    KEXPECT_EQ(disk[(10 + 10 % 8) * 4096], 0x42);
    for (int i = 0; i < 8; i++) brelse(b[i]);
    u64 bytes = bcache_bytes();
    binvalidate(&dev);
    KEXPECT_EQ(bytes - bcache_bytes(), 8 * BLOCK_SIZE);
}

KTEST(blk_cache_errors)
{
    KEXPECT(setup());
    bad_lba = 81;
    KEXPECT_EQ(PTR_ERR(bread(&dev, 10)), -EIO);
    breadahead(&dev, 8, 8);             /* must not hide the error or hang */
    KEXPECT_EQ(PTR_ERR(bread(&dev, 10)), -EIO);
    struct buf *b = bread(&dev, 11);
    KEXPECT(!IS_ERR(b));
    b->data[0] = 0x77;
    fail_writes = true;
    bdirty(b);
    KEXPECT_EQ(bsync(&dev), -EIO);
    KEXPECT(b->dirty && b->error == -EIO);
    fail_writes = false;
    KEXPECT_EQ(bsync(&dev), 0);         /* the data was kept for a retry */
    KEXPECT(!b->dirty && b->error == 0 && disk[11 * 4096] == 0x77);
    brelse(b);
    KEXPECT_EQ(PTR_ERR(bget(&dev, DISK_SECTORS / 8 + 1)), -EIO);
    b = bread(&dev, DISK_SECTORS / 8);  /* a short last block */
    KEXPECT(!IS_ERR(b));
    KEXPECT(b->data[2 * 512] == disk[(DISK_SECTORS - 1) * 512] && b->data[3 * 512] == 0);
    b->data[0] = 0x55;
    bdirty(b);
    brelse(b);
    KEXPECT_EQ(bsync(&dev), 0);
    KEXPECT_EQ(disk[DISK_SECTORS / 8 * 4096], 0x55);
}

static void slow_reader(void *arg)
{
    struct buf *b = bread(&dev, 20);
    if (!IS_ERR(b)) brelse(b);
    *(int *)arg = 1;
}
KTEST(blk_cache_overwrite_during_read)
{
    KEXPECT(setup());
    int done = 0;
    kthread_create("reader", slow_reader, &done);
    schedule();                         /* the reader now waits for the disk */
    struct buf *b = bget(&dev, 20);
    KEXPECT(!IS_ERR(b));
    memset(b->data, 0x99, BLOCK_SIZE);
    bdirty(b);
    while (!done) thread_sleep_ns(1000);
    KEXPECT_EQ(b->data[100], 0x99);
    brelse(b);
}

KTEST(blk_shrink)
{
    KEXPECT(setup());
    breadahead(&dev, 0, 64);
    KEXPECT(reads <= 3);
    u64 before = bcache_bytes();
    KEXPECT(before >= 64 * BLOCK_SIZE);
    KEXPECT(mm_reclaim(16) >= 16);
    KEXPECT(bcache_bytes() <= before - 16 * BLOCK_SIZE);
}

/* --- Partition tables ------------------------------------------------------- */
static void mbr_entry(u32 lba, int index, u8 type, u32 start, u32 sectors)
{
    u8 *e = disk + lba * 512 + 446 + index * 16;
    memset(e, 0, 16);
    e[4] = type;
    memcpy(e + 8, &start, 4);
    memcpy(e + 12, &sectors, 4);
    disk[lba * 512 + 510] = 0x55;
    disk[lba * 512 + 511] = 0xaa;
}
static void clear_tables(void)
{
    binvalidate(&dev);
    memset(disk, 0, DISK_SECTORS * 512);
}

KTEST(blk_partitions_mbr)
{
    KEXPECT(setup());
    clear_tables();
    mbr_entry(0, 0, 0x0c, 64, 500);
    mbr_entry(0, 1, 0x7f, 600, 5000);   /* past the end: ignored */
    mbr_entry(0, 2, 0x05, 1000, 3000);
    mbr_entry(1000, 0, 0x83, 8, 100);
    mbr_entry(1000, 1, 0x05, 200, 300);
    mbr_entry(1200, 0, 0x7f, 8, 100);
    mbr_entry(1200, 1, 0x05, 0, 300);   /* a cycle */
    KEXPECT_EQ(blk_rescan(&dev), 0);
    struct block_device *p1 = blk_find("tst1"), *p5 = blk_find("tst5"), *p6 = blk_find("tst6");
    KEXPECT(p1 && p5 && p6 && !blk_find("tst2") && !blk_find("tst3") && !blk_find("tst7"));
    KEXPECT(p1->part_type == 0x0c && p1->start == 64 && p1->sectors == 500);
    KEXPECT(p5->start == 1008 && p6->start == 1208 && p6->part_type == 0x7f);

    u8 *buf = kmalloc(512);
    disk[1208 * 512 + 7] = 0xe1;
    KEXPECT_EQ(blk_read(p6, 0, 1, buf), 0);
    KEXPECT_EQ(buf[7], 0xe1);
    KEXPECT_EQ(blk_read(p6, 99, 2, buf), -EIO);
    kfree(buf);

    p6->open_count++;
    KEXPECT_EQ(blk_rescan(&dev), -EBUSY);
    p6->open_count--;
    disk[511] = 0;
    KEXPECT_EQ(blk_rescan(&dev), 0);
    KEXPECT(!blk_find("tst1") && !blk_find("tst6"));
    KEXPECT_EQ(blk_read(p6, 0, 1, disk), -EIO);         /* a stale pointer is safe */
    /* Boot code that merely looks like a table. */
    mbr_entry(0, 0, 0x0c, 64, 500);
    disk[446] = 0x33;
    KEXPECT_EQ(blk_rescan(&dev), 0);
    KEXPECT(!blk_find("tst1"));
}

static void put_gpt(u64 lba, u64 other, u64 entries)
{
    u8 *h = disk + lba * 512, *e = disk + entries * 512;
    u32 value;
    u64 wide;
    memset(e, 0, 128 * 128);
    static const u8 efi[16] = {0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
                               0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b};
    memcpy(e, efi, 16);
    wide = 40, memcpy(e + 32, &wide, 8);
    wide = 139, memcpy(e + 40, &wide, 8);
    memset(e + 256, 0x5a, 16);
    wide = 200, memcpy(e + 256 + 32, &wide, 8);
    wide = 299, memcpy(e + 256 + 40, &wide, 8);
    memset(h, 0, 512);
    memcpy(h, "EFI PART", 8);
    value = 0x10000, memcpy(h + 8, &value, 4);
    value = 92, memcpy(h + 12, &value, 4);
    memcpy(h + 24, &lba, 8);
    memcpy(h + 32, &other, 8);
    wide = 34, memcpy(h + 40, &wide, 8);
    wide = DISK_SECTORS - 34, memcpy(h + 48, &wide, 8);
    memcpy(h + 72, &entries, 8);
    value = 128, memcpy(h + 80, &value, 4), memcpy(h + 84, &value, 4);
    value = crc32(0, e, 128 * 128), memcpy(h + 88, &value, 4);
    value = crc32(0, h, 92), memcpy(h + 16, &value, 4);
}
KTEST(blk_partitions_gpt)
{
    KEXPECT(setup());
    clear_tables();
    mbr_entry(0, 0, 0xee, 1, DISK_SECTORS - 1);
    put_gpt(1, DISK_SECTORS - 1, 2);
    put_gpt(DISK_SECTORS - 1, 1, DISK_SECTORS - 33);
    for (int round = 0; round < 3; round++) {
        KEXPECT_EQ(blk_rescan(&dev), 0);
        struct block_device *p1 = blk_find("tst1"), *p3 = blk_find("tst3");
        KEXPECT(p1 && p3 && !blk_find("tst2"));
        KEXPECT(p1->part_type == 0xef && p1->start == 40 && p1->sectors == 100);
        KEXPECT(p3->part_type == 0xff && p3->start == 200 && p3->sectors == 100);
        if (round == 0) disk[2 * 512 + 33] ^= 1;        /* damaged entries */
        else disk[512 + 20] ^= 1;                       /* damaged header */
    }
    disk[(DISK_SECTORS - 1) * 512 + 20] ^= 1;
    KEXPECT_EQ(blk_rescan(&dev), 0);
    KEXPECT(!blk_find("tst1"));
}

KTEST(blk_ramdisk)
{
    static u8 *memory;                  /* devices cannot be removed */
    if (!memory) memory = vmalloc(65536);
    KEXPECT(memory && IS_ERR(ramdisk_create(memory, 100, false)));
    static struct block_device *rd;
    memset(memory, 0, 65536);
    if (!rd) rd = ramdisk_create(memory, 65536, true);
    KEXPECT(!IS_ERR(rd) && blk_find(rd->name) == rd);
    u8 *buf = kmalloc(512);
    memory[1000] = 7;
    KEXPECT_EQ(blk_read(rd, 1, 1, buf), 0);
    KEXPECT_EQ(buf[1000 - 512], 7);
    KEXPECT_EQ(blk_write(rd, 1, 1, buf), -EROFS);
    KEXPECT_EQ(blk_pwrite(rd, buf, 1, 0), -EROFS);
    kfree(buf);
}
