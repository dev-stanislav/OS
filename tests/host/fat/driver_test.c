/* The FAT driver on volumes of mkfs.fat, checked by fsck.fat and mtools. */
#include "../kshim.h"
#include "../mnfs/testfs.h"
#include "../../../kernel/fs/fat/fat.h"

#include <kernel/ktest.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/sched.h>
#include <kernel/string.h>
#include <kernel/time.h>

static const u8 *template(u32 mb, const char *options, size_t *size)
{
    static struct { char key[100]; u8 *data; size_t size; } cache[8];
    char key[100], command[500];
    snprintf(key, sizeof(key), "%u %s", mb, options);
    unsigned i = 0;
    while (cache[i].data && strcmp(cache[i].key, key)) i++;
    ASSERT(i < 8);
    if (!cache[i].data) {
        const char *path = host_tmp("fat.img");
        snprintf(command, sizeof(command),
                 "rm -f %s && mkfs.fat -C %s %u %s >/dev/null 2>&1", path, path, mb * 1024, options);
        ASSERT(host_command(command) == 0);
        cache[i].data = host_load(path, &cache[i].size);
        ASSERT(cache[i].data);
        strlcpy(cache[i].key, key, sizeof(cache[i].key));
    }
    *size = cache[i].size;
    return cache[i].data;
}
#define FAT32 "-F 32 -s 1 -n TEST"      /* small clusters: long chains */
static struct disk *fresh(u32 mb, const char *options)
{
    size_t size;
    const u8 *image = template(mb, options, &size);
    return disk_open(0, image, size);
}
static int fsck(struct disk *d)
{
    char command[400];
    const char *path = host_tmp("check.img");
    ASSERT(!host_save(path, d->data, d->size));
    snprintf(command, sizeof(command), "fsck.fat -n %s > %s.log 2>&1 || { cat %s.log; exit 1; }", path,
             path, path);
    return host_command(command);
}
static struct mount *mount(struct disk *d, u32 flags)
{
    int error;
    struct mount *mnt = t_mount(&fat_type, d, flags, &error);
    if (error) klog(LOG_ERR, "test", "mount: %d", error);
    return mnt;
}
static void fill(u8 *buf, size_t n, u32 seed)
{
    for (size_t i = 0; i < n; i++) buf[i] = (u8)(seed * 31 + i + (i >> 8) * 7 + (i >> 16));
}

KTEST(fat_mount_and_statfs)
{
    struct disk *d = fresh(34, FAT32);
    size_t live = host_live_allocations();
    struct mount *mnt = mount(d, 0);
    struct statfs st;
    KEXPECT(mnt && !strcmp(mnt->label, "TEST"));
    KEXPECT_EQ(mnt->type->statfs(mnt, &st), 0);
    KEXPECT(st.f_bsize == 512 && st.f_blocks > 65525 && st.f_bfree == st.f_blocks - 1);
    KEXPECT_EQ(t_list(mnt, "", 10, NULL, NULL), 0);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(host_live_allocations(), live);
    /* Mounting alone changes nothing. */
    size_t size;
    KEXPECT(!memcmp(d->data, template(34, FAT32, &size), d->size));
    /* Not a FAT filesystem. */
    int error;
    memset(d->data, 0, 4096);
    KEXPECT(!t_mount(&fat_type, d, 0, &error) && error == -EINVAL);
}

static const char long_name[] = "Дуже довга назва файлу з пробілами, крапками.і.цифрами 0123456789.txt";
static void has_name(void *ctx, const char *name, u8 type)
{
    if (!strcmp(name, long_name) && type == DT_REG) ++*(int *)ctx;
}
KTEST(fat_files_and_tools)
{
    static u8 data[300000], back[300000];
    char path[200], command[900];
    struct disk *d = fresh(34, FAT32);
    struct mount *mnt = mount(d, 0);
    KEXPECT(mnt);
    fill(data, sizeof(data), 3);
    KEXPECT_EQ(t_mkdir(mnt, "Каталог", 0755), 0);
    snprintf(path, sizeof(path), "Каталог/%s", long_name);
    KEXPECT_EQ(t_create(mnt, path, 0644), 0);
    KEXPECT_EQ(t_create(mnt, path, 0644), -EEXIST);
    KEXPECT_EQ(t_write(mnt, path, data, sizeof(data), 0), sizeof(data));
    KEXPECT_EQ(t_create(mnt, "SHORT.TXT", 0444), 0);
    KEXPECT_EQ(t_create(mnt, "short.txt", 0644), -EEXIST);
    KEXPECT_EQ(t_create(mnt, "bad?name", 0644), -EINVAL);
    KEXPECT_EQ(t_create(mnt, "trailing.", 0644), -EINVAL);
    KEXPECT_EQ(t_create(mnt, "bad\xff", 0644), -EINVAL);
    KEXPECT_EQ(t_symlink(mnt, "link", "x"), -EPERM);
    KEXPECT_EQ(t_write(mnt, "SHORT.TXT", "hello", 5, 0), 5);
    int seen = 0;
    KEXPECT_EQ(t_list(mnt, "Каталог", 1, has_name, &seen), 1);
    KEXPECT_EQ(seen, 1);
    /* The far end of a file: the gap reads as zeros. */
    KEXPECT_EQ(t_create(mnt, "gap", 0644), 0);
    KEXPECT_EQ(t_write(mnt, "gap", data, 700, 0), 700);
    KEXPECT_EQ(t_truncate(mnt, "gap", 100), 0);
    KEXPECT_EQ(t_write(mnt, "gap", "end", 3, 5000), 3);
    KEXPECT_EQ(t_read(mnt, "gap", back, sizeof(back), 0), 5003);
    KEXPECT(!memcmp(back, data, 100) && !memcmp(back + 5000, "end", 3));
    for (int i = 100; i < 5000; i++) KEXPECT_EQ(back[i], 0);
    KEXPECT_EQ(t_truncate(mnt, "gap", 9000), 0);
    KEXPECT_EQ(t_read(mnt, "gap", back, sizeof(back), 5003), 3997);
    KEXPECT_EQ(t_truncate(mnt, "gap", 1ull << 32), -EFBIG);
    KEXPECT_EQ(t_truncate(mnt, "gap", 0xffffffffull), -ENOSPC);
    KEXPECT_EQ(t_truncate(mnt, "gap", 5003), 0);

    struct vnode *vn;
    KEXPECT_EQ(t_lookup(mnt, "SHORT.TXT", &vn), 0);
    KEXPECT(vn->mode == (S_IFREG | 0555) && vn->size == 5);
    struct vattr attr = {.mask = ATTR_MODE | ATTR_MTIME, .mode = 0644,
                         .mtime = 1000000000ll * (s64)NSEC_PER_SEC};
    KEXPECT_EQ(vn->ops->setattr(vn, &attr), 0);
    attr.mask = ATTR_UID;
    attr.uid = 1000;
    KEXPECT_EQ(vn->ops->setattr(vn, &attr), -EPERM);
    vnode_put(vn);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck(d), 0);

    /* mtools reads the same contents and adds files, which the driver reads. */
    ASSERT(!host_save(host_tmp("source"), data, 123456));
    snprintf(command, sizeof(command),
             "export MTOOLS_SKIP_CHECK=1 TZ=UTC LC_ALL=C.UTF-8; cd %s && mcopy -n -i check.img '::Каталог/%s' "
             "out.bin && mdir -i check.img ::/ > list && grep -q 'SHORT *TXT *5 2001-09-09' list "
             "&& mmd -i check.img '::New directory' && "
             "mcopy -i check.img source '::New directory/a file from mtools.dat' && "
             "mcopy -i check.img source ::lower.txt", host_tmp(""), long_name);
    KEXPECT_EQ(host_command(command), 0);
    size_t size;
    u8 *out = host_load(host_tmp("out.bin"), &size);
    KEXPECT(out && size == sizeof(data) && !memcmp(out, data, size));
    host_unload(out);
    out = host_load(host_tmp("check.img"), &size);
    d = disk_open(0, out, size);
    host_unload(out);
    mnt = mount(d, 0);
    KEXPECT(mnt);
    KEXPECT_EQ(t_read(mnt, "New directory/a file from mtools.dat", back, sizeof(back), 0), 123456);
    KEXPECT(!memcmp(back, data, 123456));
    KEXPECT_EQ(t_read(mnt, "lower.txt", back, sizeof(back), 0), 123456);
    KEXPECT_EQ(t_lookup(mnt, "SHORT.TXT", &vn), 0);
    KEXPECT(vn->mode == (S_IFREG | 0755) && vn->mtime == 1000000000ll * (s64)NSEC_PER_SEC);
    vnode_put(vn);
    KEXPECT_EQ(t_umount(mnt), 0);
}

KTEST(fat_rename_and_delete)
{
    struct disk *d = fresh(34, FAT32);
    struct mount *mnt = mount(d, 0);
    char buf[32];
    struct vnode *vn, *other;
    KEXPECT(mnt);
    KEXPECT(!t_mkdir(mnt, "one", 0755) && !t_mkdir(mnt, "two", 0755) && !t_create(mnt, "one/f", 0644));
    KEXPECT_EQ(t_write(mnt, "one/f", "contents", 8, 0), 8);
    KEXPECT_EQ(t_lookup(mnt, "one/f", &vn), 0);
    u64 ino = vn->ino;
    KEXPECT_EQ(t_rename(mnt, "one/f", "two/A longer name"), 0);
    KEXPECT_EQ(t_create(mnt, "one/f", 0644), 0);        /* takes the old entry */
    KEXPECT_EQ(t_lookup(mnt, "two/A longer name", &other), 0);
    KEXPECT(other == vn && vn->ino == ino);
    vnode_put(other);
    KEXPECT_EQ(t_lookup(mnt, "one/f", &other), 0);
    KEXPECT(other != vn && other->ino != ino);
    vnode_put(other);
    /* Only the case changes; another file's name in another case is taken. */
    KEXPECT_EQ(t_rename(mnt, "two/A longer name", "two/a LONGER name"), 0);
    KEXPECT_EQ(t_create(mnt, "two/a longer NAME", 0644), -EEXIST);
    /* Replacing: the old file lives on while it is open. */
    KEXPECT_EQ(t_write(mnt, "one/f", "new", 3, 0), 3);
    KEXPECT_EQ(t_rename(mnt, "one/f", "two/a LONGER name"), 0);
    KEXPECT_EQ(vn->nlink, 0);
    KEXPECT_EQ(vn->ops->read(vn, buf, sizeof(buf), 0), 8);
    KEXPECT(!memcmp(buf, "contents", 8));
    vnode_put(vn);
    KEXPECT_EQ(t_read(mnt, "two/a LONGER name", buf, sizeof(buf), 0), 3);
    /* Directories. */
    KEXPECT_EQ(t_rmdir(mnt, "two"), -ENOTEMPTY);
    KEXPECT_EQ(t_unlink(mnt, "two"), -EISDIR);
    KEXPECT_EQ(t_rename(mnt, "one", "two"), -ENOTEMPTY);
    KEXPECT_EQ(t_rename(mnt, "two", "one"), 0);
    KEXPECT_EQ(t_mkdir(mnt, "deep", 0755), 0);
    KEXPECT_EQ(t_rename(mnt, "one", "deep/moved"), 0);
    KEXPECT_EQ(t_read(mnt, "deep/moved/a LONGER name", buf, sizeof(buf), 0), 3);
    KEXPECT_EQ(t_unlink(mnt, "deep/moved/a LONGER name"), 0);
    KEXPECT_EQ(t_rmdir(mnt, "deep/moved"), 0);
    KEXPECT_EQ(t_list(mnt, "deep", 9, NULL, NULL), 0);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(live_vnodes, 0);
    KEXPECT_EQ(fsck(d), 0);
}

KTEST(fat_many_files)
{
    char name[80];
    struct disk *d = fresh(34, FAT32);
    struct mount *mnt = mount(d, 0);
    KEXPECT(mnt);
    for (u32 i = 0; i < 400; i++) {
        snprintf(name, sizeof(name), "A file with a similar name, number %u.txt", i);
        KEXPECT_EQ(t_create(mnt, name, 0644), 0);
    }
    KEXPECT_EQ(t_list(mnt, "", 7, NULL, NULL), 400);
    for (u32 i = 0; i < 400; i += 2) {
        snprintf(name, sizeof(name), "A file with a similar name, number %u.txt", i);
        KEXPECT_EQ(t_unlink(mnt, name), 0);
    }
    for (u32 i = 0; i < 200; i++) {
        snprintf(name, sizeof(name), "%u", i);
        KEXPECT_EQ(t_create(mnt, name, 0644), 0);
    }
    KEXPECT_EQ(t_list(mnt, "", 50, NULL, NULL), 400);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck(d), 0);
}

KTEST(fat_full_volume)
{
    static u8 data[1 << 20];
    char name[20];
    struct disk *d = fresh(34, FAT32);
    struct mount *mnt = mount(d, 0);
    struct statfs st;
    KEXPECT(mnt);
    fill(data, sizeof(data), 1);
    int files = 0;
    ssize_t n;
    do {
        snprintf(name, sizeof(name), "big%d", files++);
        KEXPECT_EQ(t_create(mnt, name, 0644), 0);
        n = t_write(mnt, name, data, sizeof(data), 0);
    } while (n == sizeof(data));
    KEXPECT(files > 30);
    KEXPECT_EQ(mnt->type->statfs(mnt, &st), 0);
    KEXPECT_EQ(st.f_bfree, 0);
    KEXPECT_EQ(t_write(mnt, "big0", data, 10, sizeof(data)), -ENOSPC);
    KEXPECT_EQ(t_mkdir(mnt, "dir", 0755), -ENOSPC);
    KEXPECT_EQ(t_unlink(mnt, "big1"), 0);
    KEXPECT_EQ(mnt->type->statfs(mnt, &st), 0);
    KEXPECT_EQ(st.f_bfree, 2048);
    KEXPECT_EQ(t_mkdir(mnt, "dir", 0755), 0);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck(d), 0);
}

KTEST(fat16_read_only)
{
    static u8 data[50000], back[60000];
    char command[600];
    size_t size;
    struct disk *d = fresh(16, "-F 16 -n OLD");
    fill(data, sizeof(data), 9);
    ASSERT(!host_save(host_tmp("source"), data, sizeof(data)));
    ASSERT(!host_save(host_tmp("old.img"), d->data, d->size));
    snprintf(command, sizeof(command), "export LC_ALL=C.UTF-8; cd %s && mmd -i old.img ::Directory && "
             "mcopy -i old.img source '::Directory/Довге ім’я' && mcopy -i old.img source ::ROOT.DAT",
             host_tmp(""));
    KEXPECT_EQ(host_command(command), 0);
    u8 *image = host_load(host_tmp("old.img"), &size);
    d = disk_open(0, image, size);
    struct mount *mnt = mount(d, 0);
    KEXPECT(mnt && (mnt->flags & MS_RDONLY) && !strcmp(mnt->label, "OLD"));
    KEXPECT_EQ(t_list(mnt, "", 1, NULL, NULL), 2);
    KEXPECT_EQ(t_read(mnt, "Directory/Довге ім’я", back, sizeof(back), 0), sizeof(data));
    KEXPECT(!memcmp(back, data, sizeof(data)));
    KEXPECT_EQ(t_read(mnt, "ROOT.DAT", back, sizeof(back), 0), sizeof(data));
    KEXPECT_EQ(t_create(mnt, "NEW", 0644), -EROFS);
    KEXPECT_EQ(mnt->type->remount(mnt, 0), -EROFS);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT(!memcmp(d->data, image, size));
    host_unload(image);
}

KTEST(fat_dirty_mark)
{
    struct disk *d = fresh(34, FAT32);
    struct mount *mnt = mount(d, 0);
    KEXPECT(mnt);
    KEXPECT_EQ(d->data[65] & 1, 0);
    KEXPECT_EQ(t_create(mnt, "x", 0644), 0);
    KEXPECT_EQ(d->data[65] & 1, 1);
    KEXPECT_EQ(mnt->type->remount(mnt, MS_RDONLY), 0);
    KEXPECT_EQ(d->data[65] & 1, 0);
    KEXPECT_EQ(t_create(mnt, "y", 0644), -EROFS);
    KEXPECT_EQ(mnt->type->remount(mnt, 0), 0);
    KEXPECT_EQ(t_create(mnt, "y", 0644), 0);
    KEXPECT_EQ(mnt->type->sync(mnt), 0);
    /* The power fails; the mark stays until a check of the volume. */
    u8 *copy = host_malloc(d->size, 16);
    memcpy(copy, d->data, d->size);
    KEXPECT_EQ(t_umount(mnt), 0);
    d = disk_open(0, copy, d->size);
    host_free(copy);
    mnt = mount(d, 0);
    KEXPECT(mnt);
    KEXPECT_EQ(t_create(mnt, "z", 0644), 0);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(d->data[65] & 1, 1);
}

/* --- Random operations against a model ----------------------------------------------- */
#define FILES 40
static struct { bool used; char name[100]; u32 size; u8 *data; } model[FILES];
static const char *const styles[] = {"dir a/%s %u", "Б/%s-%u.довгий", "dir a/sub/%s%u.TXT", "F%.0s%u.BIN"};

static bool agree(struct mount *mnt)
{
    static u8 back[70000];
    int count = 0;
    for (int i = 0; i < FILES; i++) {
        if (!model[i].used) continue;
        count++;
        if (t_read(mnt, model[i].name, back, sizeof(back), 0) != (ssize_t)model[i].size ||
            memcmp(back, model[i].data, model[i].size)) return false;
    }
    return t_walk(mnt, "", NULL) == count + 4;
}
static int random_step(struct mount *mnt)
{
    static u8 buf[70000];
    char name[100];
    int i = (int)(t_random() % FILES), free = 0;
    u32 what = t_random() % 100;
    while (free < FILES && model[free].used) free++;
    if ((what < 30 && free < FILES) || (what >= 75 && what < 90 && model[i].used)) {
        const char *format = styles[t_random() % 4];
        snprintf(name, sizeof(name), format, "name", t_random() % 30);
        int k = 0;
        while (k < FILES && (!model[k].used || strcmp(model[k].name, name))) k++;
        if (what < 30) {
            if (t_create(mnt, name, 0644) != (k < FILES ? -EEXIST : 0)) return -1;
            if (k < FILES) return 0;
            model[free].used = true;
            model[free].size = 0;
            strlcpy(model[free].name, name, sizeof(name));
            return 0;
        }
        if (t_rename(mnt, model[i].name, name)) return -2;
        if (k == i) return 0;
        if (k < FILES) model[k].used = false;
        strlcpy(model[i].name, name, sizeof(name));
    } else if (!model[i].used) {
        return 0;
    } else if (what < 60) {
        u32 pos = t_random() % (t_random() % 2 ? MIN(model[i].size + 1, 50000u) : 40000), n = 1 + t_random() % 20000;
        fill(buf, n, t_random());
        if (t_write(mnt, model[i].name, buf, n, pos) != (ssize_t)n) return -3;
        if (pos > model[i].size) memset(model[i].data + model[i].size, 0, pos - model[i].size);
        memcpy(model[i].data + pos, buf, n);
        model[i].size = MAX(model[i].size, pos + n);
    } else if (what < 70) {
        u32 size = t_random() % 60000;
        if (t_truncate(mnt, model[i].name, size)) return -4;
        if (size > model[i].size) memset(model[i].data + model[i].size, 0, size - model[i].size);
        model[i].size = size;
    } else if (what < 75) {
        if (mnt->type->sync(mnt)) return -5;
    } else if (what >= 90) {
        if (t_unlink(mnt, model[i].name)) return -6;
        model[i].used = false;
    }
    return 0;
}
KTEST(fat_model_fuzz)
{
    for (int i = 0; i < FILES; i++) model[i].data = host_malloc(70000, 16);
    for (u32 seed = 1; seed <= 4; seed++) {
        t_seed = seed * 104729;
        for (int i = 0; i < FILES; i++) model[i].used = false;
        struct disk *d = fresh(34, seed % 2 ? FAT32 : "-F 32 -s 4 -S 2048 -f 1");
        struct mount *mnt = mount(d, 0);
        KEXPECT(mnt);
        KEXPECT(!t_mkdir(mnt, "dir a", 0755) && !t_mkdir(mnt, "Б", 0755) &&
                !t_mkdir(mnt, "dir a/sub", 0755));
        for (int round = 0; round < 4; round++) {
            for (int step = 0; step < 500; step++) {
                int result = random_step(mnt);
                if (result) ktest_fail(__FILE__, __LINE__, "seed %u step %d: %d", seed, step, result);
                if (result) return;
            }
            KEXPECT(agree(mnt));
            KEXPECT_EQ(t_umount(mnt), 0);
            KEXPECT_EQ(live_vnodes, 0);
            KEXPECT_EQ(fsck(d), 0);
            mnt = mount(d, 0);
            KEXPECT(mnt && agree(mnt));
        }
        KEXPECT_EQ(t_umount(mnt), 0);
    }
    for (int i = 0; i < FILES; i++) host_free(model[i].data);
}

/* --- Several threads; block I/O switches between them ------------------------------------- */
static struct { struct mount *mnt; int running, errors; } shared;
static void hammer(void *arg)
{
    int id = (int)(intptr_t)arg;
    static u8 bufs[4][9000], backs[4][9000];
    char path[64], other[64];
    for (u32 i = 0; i < 200 && !shared.errors; i++) {
        snprintf(path, sizeof(path), "thread %d-%u", id, i % 7);
        snprintf(other, sizeof(other), "common/thread %d-%u", id, i % 3);
        u32 n = 1 + (i * 773 + (u32)id * 99) % 8999;
        fill(bufs[id], n, i);
        int error = t_create(shared.mnt, path, 0644);
        if (error && error != -EEXIST) shared.errors++;
        if (t_truncate(shared.mnt, path, 0)) shared.errors++;
        if (t_write(shared.mnt, path, bufs[id], n, 0) != (ssize_t)n) shared.errors++;
        if (t_read(shared.mnt, path, backs[id], 9000, 0) != (ssize_t)n ||
            memcmp(bufs[id], backs[id], n)) shared.errors++;
        if (i % 3 == 0 && t_rename(shared.mnt, path, other)) shared.errors++;
        else if (i % 3 == 1 && t_unlink(shared.mnt, path)) shared.errors++;
        if (i % 11 == 0) t_list(shared.mnt, "common", 2, NULL, NULL);
    }
    shared.running--;
}
KTEST(fat_concurrent)
{
    struct disk *d = fresh(34, FAT32);
    shared.mnt = mount(d, 0);
    KEXPECT(shared.mnt && !t_mkdir(shared.mnt, "common", 0755));
    shared.running = 4;
    shared.errors = 0;
    for (int i = 0; i < 4; i++) kthread_create("hammer", hammer, (void *)(intptr_t)i);
    while (shared.running) thread_sleep_ns(NSEC_PER_MSEC);
    KEXPECT_EQ(shared.errors, 0);
    KEXPECT_EQ(t_umount(shared.mnt), 0);
    KEXPECT_EQ(live_vnodes, 0);
    KEXPECT_EQ(fsck(d), 0);
}

/* --- Damage and errors -------------------------------------------------------------------- */
static void modify(struct mount *mnt)
{
    static u8 buf[9000];
    char name[40];
    for (int i = 0; i < 12; i++) {
        snprintf(name, sizeof(name), i % 3 ? "new %d" : "dir a/new %d", i);
        t_create(mnt, name, 0644);
        t_write(mnt, name, buf, sizeof(buf), (u64)i * 1000);
        t_rename(mnt, name, "dir a/target");
        t_truncate(mnt, "dir a/target", 10);
        t_unlink(mnt, i % 2 ? "dir a/target" : "file");
    }
    t_rmdir(mnt, "dir a/sub");
    t_mkdir(mnt, "dir b", 0755);
}
static u8 *populated(size_t *size)
{
    static u8 buf[20000];
    struct disk *d = fresh(34, FAT32);
    struct mount *mnt = mount(d, 0);
    char name[60];
    ASSERT(mnt && !t_mkdir(mnt, "dir a", 0755) && !t_mkdir(mnt, "dir a/sub", 0755));
    for (int i = 0; i < 30; i++) {
        snprintf(name, sizeof(name), "%sfile with a long name %d", i % 3 ? "dir a/" : "dir a/sub/", i);
        ASSERT(!t_create(mnt, name, 0644) && t_write(mnt, name, buf, sizeof(buf), 0) == sizeof(buf));
    }
    ASSERT(!t_create(mnt, "file", 0644) && t_write(mnt, "file", buf, 5000, 0) == 5000);
    ASSERT(!t_umount(mnt));
    *size = d->size;
    u8 *image = host_malloc(d->size, 16);
    memcpy(image, d->data, d->size);
    return image;
}
KTEST(fat_damaged_images)
{
    size_t size;
    u8 *good = populated(&size), *bad = host_malloc(size, 16);
    u32 fat = 32 * 512, root = 0;
    root = fat + 2 * (*(const u32 *)(good + 36)) * 512;
    t_seed = 77;
    for (int i = 0; i < 500; i++) {
        int error;
        memcpy(bad, good, size);
        for (u32 k = 1 + t_random() % 6; k; k--) {
            u32 r = t_random();
            switch (t_random() % 4) {
            case 0: bad[t_random() % 512] = (u8)r; break;       /* boot sector */
            case 1:                                             /* a FAT entry, small values */
                *(u32 *)(bad + fat + t_random() % 1300 * 4) = r % 3 ? r % 1400 : r;
                break;
            case 2: bad[root + t_random() % 6000] = (u8)r; break;       /* directories */
            case 3: bad[root + t_random() % (700 * 512)] ^= (u8)(1 << r % 8); break;
            }
        }
        struct disk *d = disk_open(0, bad, size);
        struct mount *mnt = t_mount(&fat_type, d, 0, &error);
        if (!mnt) continue;
        u32 damaged = 0;
        t_walk(mnt, "", &damaged);
        modify(mnt);
        t_walk(mnt, "", &damaged);
        t_umount(mnt);
        KEXPECT_EQ(live_vnodes, 0);
    }
    host_free(good);
    host_free(bad);
}
KTEST(fat_failing_disk)
{
    size_t size;
    u8 *good = populated(&size);
    for (u32 n = 1; n < 60; n += 3) {
        int error;
        struct disk *d = disk_open(0, good, size);
        struct mount *mnt = t_mount(&fat_type, d, 0, &error);
        KEXPECT(mnt);
        d->fail_after = n;
        modify(mnt);
        t_umount(mnt);
        KEXPECT_EQ(live_vnodes, 0);
    }
    /* Unreadable sectors. */
    for (u32 lba = 32; lba < 2200; lba += 37) {
        int error;
        struct disk *d = disk_open(0, good, size);
        d->bad_lba = lba;
        struct mount *mnt = t_mount(&fat_type, d, 0, &error);
        if (!mnt) continue;
        u32 damaged = 0;
        t_walk(mnt, "", &damaged);
        modify(mnt);
        t_umount(mnt);
        KEXPECT_EQ(live_vnodes, 0);
    }
    host_free(good);
}
KTEST(fat_out_of_memory)
{
    size_t size;
    u8 *good = populated(&size);
    for (unsigned n = 1; n < 200; n += 3) {
        int error;
        struct disk *d = disk_open(0, good, size);
        host_fail_alloc_after(n);
        struct mount *mnt = t_mount(&fat_type, d, 0, &error);
        if (mnt) modify(mnt);
        host_fail_alloc_after(0);
        if (mnt) KEXPECT_EQ(t_umount(mnt), 0);
        KEXPECT_EQ(live_vnodes, 0);
        if (n % 15 == 1) KEXPECT_EQ(fsck(d), 0);
    }
    host_free(good);
}
