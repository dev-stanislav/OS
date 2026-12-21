/* Loop devices on a file in a tmpfs. */
#include "../../fs/test_util.h"
#include "blk_internal.h"

#include <kernel/mm.h>
#include <minios/block.h>

#define SECTORS 2048u
#define PART_START 64u
#define PART_SECTORS 1000u
static const char IMAGE[] = "/kt/disk.img";

/* A disk with one partition; every sector starts with its number. */
static struct file *make_image(u32 flags)
{
    struct file *f = file_open(IMAGE, O_RDWR | O_CREAT | O_TRUNC, 0644);
    u32 sector[128] = {0};
    if (IS_ERR(f)) return f;
    for (u32 i = 0; i < SECTORS; i++) {
        sector[0] = i;
        if (file_write_at(f, sector, 512, (u64)i * 512) != 512) return ERR_PTR(-EIO);
    }
    static const u8 entry[16] = {[4] = 0x7f, [8] = PART_START, [12] = PART_SECTORS & 0xff,
                                 [13] = PART_SECTORS >> 8};
    file_write_at(f, entry, sizeof(entry), 446);
    file_write_at(f, "\x55\xaa", 2, 510);
    if (flags == O_RDWR) return f;
    file_put(f);
    return file_open(IMAGE, flags, 0);
}

KTEST(loop_read_write)
{
    KEXPECT_EQ(kt_enter(), 0);
    struct file *f = make_image(O_RDWR);
    KEXPECT(!IS_ERR(f));
    int n = loop_attach(f, 0);
    KEXPECT(n >= 0 && n < LOOP_MAX);
    KEXPECT_EQ(loop_attach(f, 0), -EBUSY);
    KEXPECT_EQ(loop_attach(f, LOOP_READONLY), -EBUSY);
    char name[24];
    snprintf(name, sizeof(name), "loop%dp1", n);
    struct block_device *part = blk_find(name);
    KEXPECT(part && part->sectors == PART_SECTORS && part->part_type == 0x7f);
    KEXPECT(part->parent->sectors == SECTORS && part->parent->ops == part->ops);
    u32 *buf = kmalloc(8192);
    KEXPECT(buf != NULL);
    KEXPECT_EQ(blk_pread(part, buf, 8192, 3 * 512), 8192);
    for (u32 i = 0; i < 16; i++) KEXPECT_EQ(buf[i * 128], PART_START + 3 + i);
    KEXPECT_EQ(blk_pwrite(part, "written through the device", 26, 700 * 512), 26);
    KEXPECT_EQ(bsync(part), 0);
    KEXPECT_EQ(file_read_at(f, buf, 26, (PART_START + 700) * 512), 26);
    KEXPECT(!memcmp(buf, "written through the device", 26));

    /* The device alone keeps the file and its filesystem. */
    file_put(f);
    KEXPECT_EQ(vfs_umount("/kt", 0), -EBUSY);
    KEXPECT_EQ(vfs_mount(NULL, "/kt", NULL, MS_REMOUNT | MS_RDONLY, ""), -EBUSY);
    part->open_count++;                                 /* as if mounted */
    KEXPECT_EQ(loop_detach((u32)n), -EBUSY);
    part->open_count--;
    KEXPECT_EQ(blk_pwrite(part, "late", 4, 0), 4);      /* detaching writes it back */
    KEXPECT_EQ(loop_detach((u32)n), 0);
    KEXPECT_EQ(loop_detach((u32)n), -ENXIO);
    KEXPECT(!blk_find(name) && part->sectors == 0);
    KEXPECT_EQ(blk_read(part, 0, 1, buf), -EIO);        /* a stale descriptor */
    f = file_open(IMAGE, O_RDONLY, 0);
    KEXPECT(!IS_ERR(f));
    KEXPECT_EQ(file_read_at(f, buf, 4, PART_START * 512), 4);
    KEXPECT(!memcmp(buf, "late", 4));
    file_put(f);
    kfree(buf);
    KEXPECT_EQ(kt_leave(), 0);
}

KTEST(loop_limits)
{
    KEXPECT_EQ(kt_enter(), 0);
    u32 *buf = kmalloc(4096);
    KEXPECT(buf != NULL);
    struct file *f = make_image(O_RDONLY);
    KEXPECT(!IS_ERR(f));
    KEXPECT_EQ(loop_attach(f, 0), -EBADF);              /* not open for writing */
    KEXPECT_EQ(loop_attach(f, 0x80), -EINVAL);
    int n = loop_attach(f, LOOP_READONLY), second = loop_attach(f, LOOP_READONLY);
    KEXPECT(n >= 0 && second >= 0 && n != second);
    char name[24];
    snprintf(name, sizeof(name), "loop%d", n);
    struct block_device *bd = blk_find(name);
    KEXPECT(bd != NULL);
    KEXPECT_EQ(blk_write(bd, 5, 1, buf), -EROFS);
    KEXPECT_EQ(blk_read(bd, SECTORS - 1, 1, buf), 0);
    KEXPECT_EQ(buf[0], SECTORS - 1);
    KEXPECT_EQ(blk_read(bd, SECTORS, 1, buf), -EIO);

    /* A file on a filesystem that is on a loop device. */
    struct mount *mnt = f->vnode->mnt;
    mnt->bdev = bd;
    KEXPECT_EQ(loop_attach(f, LOOP_READONLY), -ELOOP);
    mnt->bdev = NULL;

    /* The file becomes shorter behind the back of the device. */
    KEXPECT_EQ(kt_write(IMAGE, "short"), 0);
    KEXPECT_EQ(blk_read(bd, 100, 1, buf), -EIO);
    file_put(f);
    KEXPECT_EQ(loop_detach((u32)n), 0);
    KEXPECT_EQ(loop_detach((u32)second), 0);

    f = file_open(IMAGE, O_RDWR, 0);
    KEXPECT(!IS_ERR(f));
    KEXPECT_EQ(loop_attach(f, 0), -EINVAL);             /* too small for a disk */
    file_put(f);
    f = file_open("/kt", O_RDONLY, 0);
    KEXPECT(!IS_ERR(f));
    KEXPECT_EQ(loop_attach(f, LOOP_READONLY), -EINVAL);
    file_put(f);
    KEXPECT_EQ(loop_detach(LOOP_MAX), -ENXIO);
    kfree(buf);
    KEXPECT_EQ(kt_leave(), 0);
}

/* More devices than numbers; numbers are used again. */
KTEST(loop_numbers)
{
    struct file *files[LOOP_MAX + 1];
    char path[24];
    int numbers[LOOP_MAX];
    KEXPECT_EQ(kt_enter(), 0);
    for (u32 i = 0; i <= LOOP_MAX; i++) {
        snprintf(path, sizeof(path), "/kt/%u", i);
        files[i] = file_open(path, O_RDWR | O_CREAT, 0644);
        KEXPECT(!IS_ERR(files[i]));
        KEXPECT_EQ(file_write_at(files[i], "x", 1, 8191), 1);
        int n = loop_attach(files[i], 0);
        if (i < LOOP_MAX) numbers[i] = n;
        KEXPECT(i < LOOP_MAX ? n >= 0 && n < LOOP_MAX : n == -ENOSPC);
    }
    KEXPECT_EQ(loop_detach((u32)numbers[3]), 0);
    KEXPECT_EQ(loop_attach(files[LOOP_MAX], 0), numbers[3]);
    for (u32 i = 0; i < LOOP_MAX; i++) KEXPECT_EQ(loop_detach((u32)numbers[i]), 0);
    for (u32 i = 0; i <= LOOP_MAX; i++) file_put(files[i]);
    KEXPECT_EQ(kt_leave(), 0);
}
