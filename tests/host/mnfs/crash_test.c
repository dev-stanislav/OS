/* Power failure at every write: the disk records what the driver writes, and
 * images are rebuilt as they could look after a crash - a prefix of the writes,
 * or everything up to the last flush plus an arbitrary part of the rest. */
#include "common.h"

#define PINNED 60                       /* files written once and fsynced */
#define IMAGES 40                       /* per fsck run */

struct promise { u32 event; u32 size; };        /* fsync of file i returned here */
static struct promise promises[PINNED];
static u32 promised;

static void workload(struct mount *mnt, struct disk *d)
{
    static u8 buf[60000];
    char path[80], other[80];
    promised = 0;
    t_mkdir(mnt, "pinned", 0755);
    t_mkdir(mnt, "work", 0755);
    for (u32 step = 0; step < 900; step++) {
        u32 r = t_random() % 100, n = t_random() % (r % 4 ? 5000 : sizeof(buf));
        snprintf(path, sizeof(path), "work/file %u", t_random() % 40);
        snprintf(other, sizeof(other), "work/%u", t_random() % 40);
        fill(buf, n, step);
        if (step % 15 == 14 && promised < PINNED) {
            u32 id = promised;
            snprintf(path, sizeof(path), "pinned/%u", id);
            fill(buf, n, 1000 + id);
            if (t_create(mnt, path, 0644) || t_write(mnt, path, buf, n, 0) != (ssize_t)n ||
                t_fsync(mnt, path))
                panic("workload: file %u", id);
            promises[promised++] = (struct promise){d->event_count, n};
        } else if (r < 30) t_create(mnt, path, 0644);
        else if (r < 60) t_write(mnt, path, buf, n, t_random() % 3 ? 0 : t_random() % 90000);
        else if (r < 70) t_unlink(mnt, path);
        else if (r < 78) t_rename(mnt, path, other);
        else if (r < 84) t_rename(mnt, other, path);
        else if (r < 88) t_truncate(mnt, path, t_random() % 30000);
        else if (r < 90) t_mkdir(mnt, other, 0700);
        else if (r < 92) t_rmdir(mnt, other);
        else if (r < 94) t_link(mnt, path, other);
        else if (r < 95) mnt->type->sync(mnt);
        else if (r < 97) host_run_for(2 * NSEC_PER_SEC);        /* write-back happens */
    }
}

/* What survives when the power fails after event `k`. */
static void crash_image(u8 *image, const u8 *base, size_t size, const struct disk *d, u32 k,
                        bool reorder, u32 *durable)
{
    u32 flushed = k;
    memcpy(image, base, size);
    if (reorder)
        while (flushed && d->events[flushed - 1].count) flushed--;
    *durable = flushed;
    for (u32 i = 0; i < k; i++) {
        const struct disk_event *e = &d->events[i];
        u32 count = e->count, first = 0;
        if (!count) continue;
        if (i >= flushed) {             /* still in the drive's cache */
            u32 r = t_random() % 4;
            if (r == 0) continue;
            if (r == 1) first = t_random() % count, count = 1 + t_random() % (count - first);
        }
        memcpy(image + (e->lba + first) * 512ul, e->data + first * 512, count * 512ul);
    }
}

static bool promises_kept(struct mount *mnt, u32 durable)
{
    static u8 want[60000], have[60001];
    char path[40];
    for (u32 i = 0; i < promised && promises[i].event <= durable; i++) {
        snprintf(path, sizeof(path), "pinned/%u", i);
        fill(want, promises[i].size, 1000 + i);
        if (t_read(mnt, path, have, sizeof(have), 0) != (ssize_t)promises[i].size ||
            memcmp(want, have, promises[i].size))
            return false;
    }
    return true;
}

static bool crash_round(u32 seed, u32 samples)
{
    size_t size;
    const u8 *base = empty_volume(5, "", &size);
    struct disk *d = disk_open(0, base, size);
    int error;
    char command[700] = "rm -rf ", name[40];
    strlcat(command, host_tmp("crash"), sizeof(command));
    strlcat(command, "; mkdir ", sizeof(command));
    strlcat(command, host_tmp("crash"), sizeof(command));
    if (host_command(command)) return false;
    snprintf(command, sizeof(command), "python3 tools/mnfs.py fsck -q %s/*.img > %s || "
             "{ grep -v replayed %s | head -20; exit 1; }", host_tmp("crash"), host_tmp("log"),
             host_tmp("log"));

    t_seed = seed;
    disk_record(d);
    struct mount *mnt = t_mount(&mnfs_type, d, 0, &error);
    if (error) return false;
    workload(mnt, d);
    if (t_umount(mnt)) return false;
    d->recording = false;
    u8 *image = host_malloc(size, 16);
    u32 pending = 0;
    bool ok = true;
    for (u32 i = 0; i < samples && ok; i++) {
        /* Every early event, then a random selection. */
        u32 k = i < samples / 4 ? i : t_random() % (d->event_count + 1), durable;
        crash_image(image, base, size, d, k, i % 2, &durable);
        snprintf(name, sizeof(name), "crash/%u.img", pending++);
        if (host_save(host_tmp(name), image, size)) return false;
        struct disk *d2 = disk_open(1, image, size);
        mnt = t_mount(&mnfs_type, d2, 0, &error);
        ok = mnt != NULL;
        if (ok) ok = t_walk(mnt, "", NULL) > 0 && promises_kept(mnt, durable);
        if (ok) ok = t_create(mnt, "after the crash", 0600) == 0 && t_umount(mnt) == 0;
        if (!ok) ktest_fail(__FILE__, __LINE__, "seed %u, crash after event %u of %u (%s): %d", seed,
                            k, d->event_count, i % 2 ? "reordered" : "in order", error);
        /* The volume the driver has repaired, now and then. */
        if (i % 8 == 0) {
            snprintf(name, sizeof(name), "crash/%u.img", pending++);
            if (host_save(host_tmp(name), d2->data, size)) return false;
        }
        if (pending >= IMAGES || i + 1 == samples) {
            if (host_command(command)) {
                ktest_fail(__FILE__, __LINE__, "seed %u: fsck, samples up to %u", seed, i);
                ok = false;
            }
            pending = 0;
        }
    }
    host_free(image);
    disk_reset_events(d);
    return ok;
}

KTEST(mnfs_crash_anywhere)
{
    for (u32 seed = 1; seed <= 3; seed++) KEXPECT(crash_round(seed * 1000003, 120));
}

/* A crash while the journal is being replayed. */
KTEST(mnfs_crash_during_replay)
{
    size_t size;
    const u8 *base = empty_volume(5, "", &size);
    struct disk *d = disk_open(0, base, size);
    int error;
    t_seed = 99;
    struct mount *mnt = t_mount(&mnfs_type, d, 0, &error);
    KEXPECT(mnt);
    workload(mnt, d);
    KEXPECT_EQ(mnt->type->sync(mnt), 0);
    KEXPECT_EQ(t_create(mnt, "last", 0644), 0);
    KEXPECT_EQ(mnt->type->sync(mnt), 0);
    u8 *dirty = host_malloc(size, 16), *image = host_malloc(size, 16);
    memcpy(dirty, d->data, size);
    KEXPECT_EQ(t_umount(mnt), 0);
    d = disk_open(0, dirty, size);
    disk_record(d);
    mnt = t_mount(&mnfs_type, d, 0, &error);
    KEXPECT(mnt);
    KEXPECT_EQ(t_umount(mnt), 0);
    d->recording = false;
    KEXPECT(d->event_count > 4);
    for (u32 k = 0; k <= d->event_count; k++) {
        u32 durable;
        crash_image(image, dirty, size, d, k, k % 2, &durable);
        struct disk *d2 = disk_open(1, image, size);
        mnt = t_mount(&mnfs_type, d2, 0, &error);
        KEXPECT(mnt);
        struct vnode *vn;
        KEXPECT_EQ(t_lookup(mnt, "last", &vn), 0);
        vnode_put(vn);
        KEXPECT(t_walk(mnt, "", NULL) > 0);
        KEXPECT_EQ(t_umount(mnt), 0);
        if (k % 5 == 0) KEXPECT_EQ(fsck_disk(d2), 0);
    }
    host_free(dirty);
    host_free(image);
}

/* File contents reach the disk before the metadata that points to them: after
 * a crash no file shows what a deleted one left in its blocks. */
static bool own_data(struct mount *mnt)
{
    static u8 buf[80000];
    for (char name[2] = "a"; name[0] < 'a' + 12; name[0]++) {
        ssize_t n = t_read(mnt, name, buf, sizeof(buf), 0);
        if (n < 0 && n != -ENOENT) return false;
        for (ssize_t i = 0; i < n; i++)
            if (buf[i] != (u8)name[0]) return false;
    }
    return true;
}
KTEST(mnfs_crash_no_foreign_data)
{
    size_t size;
    const u8 *base = empty_volume(2, "", &size);
    struct disk *d = disk_open(0, base, size);
    static u8 buf[60000];
    int error;
    t_seed = 7;
    disk_record(d);
    struct mount *mnt = t_mount(&mnfs_type, d, 0, &error);
    KEXPECT(mnt);
    for (u32 round = 0; round < 60; round++) {
        char name[8] = {(char)('a' + round % 12), 0};
        memset(buf, name[0], sizeof(buf));
        t_unlink(mnt, name);
        KEXPECT_EQ(t_create(mnt, name, 0644), 0);
        KEXPECT_EQ(t_write(mnt, name, buf, sizeof(buf), 0), sizeof(buf));
        if (round % 3 == 2) KEXPECT_EQ(mnt->type->sync(mnt), 0);
    }
    KEXPECT_EQ(t_umount(mnt), 0);
    d->recording = false;
    u8 *image = host_malloc(size, 16);
    for (u32 i = 0; i < 300; i++) {
        u32 k = t_random() % (d->event_count + 1), durable;
        crash_image(image, base, size, d, k, true, &durable);
        mnt = t_mount(&mnfs_type, disk_open(1, image, size), 0, &error);
        KEXPECT(mnt);
        KEXPECT(own_data(mnt));
        KEXPECT_EQ(t_umount(mnt), 0);
    }
    host_free(image);
    disk_reset_events(d);
}
