/* Functional tests of the MNFS driver on volumes made by tools/mnfs.py. */
#include "common.h"

const u8 *empty_volume(u32 mb, const char *options, size_t *size)
{
    static struct { char key[100]; u8 *data; size_t size; } cache[8];
    char key[100], command[700];
    snprintf(key, sizeof(key), "%u %s", mb, options);
    unsigned i = 0;
    while (cache[i].data && strcmp(cache[i].key, key)) i++;
    ASSERT(i < 8);
    if (!cache[i].data) {
        const char *path = host_tmp("template.img");
        snprintf(command, sizeof(command),
                 "rm -f %s && python3 tools/mnfs.py mkfs %s --size-mb %u --label Test %s", path,
                 path, mb, options);
        ASSERT(host_command(command) == 0);
        cache[i].data = host_load(path, &cache[i].size);
        ASSERT(cache[i].data);
        strlcpy(cache[i].key, key, sizeof(cache[i].key));
    }
    *size = cache[i].size;
    return cache[i].data;
}
struct disk *fresh_disk(u32 mb, const char *options)
{
    size_t size;
    const u8 *image = empty_volume(mb, options, &size);
    return disk_open(0, image, size);
}
int fsck_image(const void *data, size_t size)
{
    char command[400];
    const char *path = host_tmp("check.img");
    ASSERT(!host_save(path, data, size));
    snprintf(command, sizeof(command), "python3 tools/mnfs.py fsck -q %s", path);
    return host_command(command);
}
int fsck_disk(struct disk *d) { return fsck_image(d->data, d->size); }
void fill(u8 *buf, size_t n, u32 seed)
{
    for (size_t i = 0; i < n; i++) buf[i] = (u8)(seed * 31 + i + (i >> 8) * 7 + (i >> 16));
}
static struct mount *mount(struct disk *d, u32 flags)
{
    int error;
    struct mount *mnt = t_mount(&mnfs_type, d, flags, &error);
    if (error) klog(LOG_ERR, "test", "mount: %d", error);
    return mnt;
}

KTEST(mnfs_mount_label_statfs)
{
    struct disk *d = fresh_disk(4, "");
    size_t live = host_live_allocations();
    struct mount *mnt = mount(d, 0);
    KEXPECT(mnt && !strcmp(mnt->label, "Test"));
    struct statfs st;
    KEXPECT_EQ(mnt->type->statfs(mnt, &st), 0);
    KEXPECT(st.f_bsize == 4096 && st.f_blocks > 700 && st.f_bfree == st.f_blocks - 1);
    KEXPECT(st.f_ffree == st.f_files - 1);
    u64 before = st.f_bfree;
    KEXPECT_EQ(t_mkdir(mnt, "a", 0755), 0);
    KEXPECT_EQ(t_create(mnt, "a/f", 0600), 0);
    KEXPECT_EQ(t_write(mnt, "a/f", "x", 1, 100000), 1);
    KEXPECT_EQ(mnt->type->statfs(mnt, &st), 0);
    KEXPECT_EQ(before - st.f_bfree, 2);         /* one directory, one data block */
    char label[8];
    KEXPECT(mnfs_probe(&d->bd, label, sizeof(label)) && !strcmp(label, "Test"));
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
    KEXPECT_EQ(live_vnodes, 0);
    KEXPECT(host_live_allocations() <= live + 4);       /* threads and caches */

    mnt = mount(d, MS_RDONLY);
    KEXPECT(mnt);
    disk_record(d);
    KEXPECT_EQ(t_create(mnt, "b", 0600), -EROFS);
    char c = 0;
    KEXPECT_EQ(t_read(mnt, "a/f", &c, 1, 100000), 1);
    KEXPECT_EQ(c, 'x');
    KEXPECT_EQ(mnt->type->remount(mnt, 0), 0);
    KEXPECT_EQ(t_create(mnt, "b", 0600), 0);
    KEXPECT_EQ(mnt->type->remount(mnt, MS_RDONLY), 0);
    KEXPECT_EQ(t_create(mnt, "c", 0600), -EROFS);
    KEXPECT_EQ(fsck_disk(d), 0);
    disk_record(d);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(d->event_count, 0);              /* read-only means no writes */
    d->bd.flags = BLK_READONLY;
    mnt = mount(d, 0);
    KEXPECT(mnt && (mnt->flags & MS_RDONLY));
    KEXPECT_EQ(t_umount(mnt), 0);
}

KTEST(mnfs_inline_and_blocks)
{
    struct disk *d = fresh_disk(4, "");
    struct mount *mnt = mount(d, 0);
    static u8 a[300000], b[300000];
    struct vnode *vn;
    KEXPECT_EQ(t_create(mnt, "f", 0640), 0);
    fill(a, sizeof(a), 1);
    /* Grow through every representation, at odd offsets. */
    static const u32 sizes[] = {0, 1, 100, 160, 161, 4095, 4096, 4097, 70001, 300000};
    for (unsigned i = 1; i < ARRAY_SIZE(sizes); i++) {
        u32 from = sizes[i - 1], n = sizes[i] - from;
        KEXPECT_EQ(t_write(mnt, "f", a + from, n, from), n);
        KEXPECT_EQ(t_read(mnt, "f", b, sizeof(b), 0), sizes[i]);
        KEXPECT(!memcmp(a, b, sizes[i]));
    }
    KEXPECT_EQ(t_lookup(mnt, "f", &vn), 0);
    KEXPECT(vn->mode == (S_IFREG | 0640) && vn->uid == 5 && vn->gid == 6 && vn->nlink == 1);
    KEXPECT_EQ(vn->blocks, 74 * 8);
    vnode_put(vn);
    /* Shrink, then grow again: the old contents must not come back. */
    for (unsigned i = ARRAY_SIZE(sizes) - 1; i--;) {
        KEXPECT_EQ(t_truncate(mnt, "f", sizes[i]), 0);
        KEXPECT_EQ(t_truncate(mnt, "f", sizes[i] + 5000), 0);
        KEXPECT_EQ(t_read(mnt, "f", b, sizeof(b), 0), sizes[i] + 5000);
        KEXPECT(!memcmp(a, b, sizes[i]));
        for (u32 k = 0; k < 5000; k++) KEXPECT_EQ(b[sizes[i] + k], 0);
        KEXPECT_EQ(t_truncate(mnt, "f", sizes[i]), 0);
        /* A write behind the end leaves zeros in the gap. */
        KEXPECT_EQ(t_write(mnt, "f", "z", 1, sizes[i] + 200), 1);
        KEXPECT_EQ(t_read(mnt, "f", b, sizeof(b), sizes[i]), 201);
        for (u32 k = 0; k < 200; k++) KEXPECT_EQ(b[k], 0);
        KEXPECT_EQ(b[200], 'z');
        KEXPECT_EQ(t_truncate(mnt, "f", sizes[i]), 0);
    }
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
}

KTEST(mnfs_sparse_and_limits)
{
    struct disk *d = fresh_disk(4, "");
    struct mount *mnt = mount(d, 0);
    u8 b[16];
    KEXPECT_EQ(t_create(mnt, "big", 0600), 0);
    KEXPECT_EQ(t_write(mnt, "big", "end", 3, (1ull << 40) - 3), 3);     /* 1 TiB */
    KEXPECT_EQ(t_write(mnt, "big", "mid", 3, 1ull << 39), 3);
    KEXPECT_EQ(t_read(mnt, "big", b, 16, (1ull << 40) - 3), 3);
    KEXPECT(!memcmp(b, "end", 3));
    KEXPECT_EQ(t_read(mnt, "big", b, 16, (1ull << 39) - 1), 16);
    KEXPECT(b[0] == 0 && !memcmp(b + 1, "mid", 3) && b[4] == 0);
    KEXPECT_EQ(t_write(mnt, "big", "x", 1, MNFS_MAX_SIZE), -EFBIG);
    KEXPECT_EQ(t_write(mnt, "big", "xy", 2, MNFS_MAX_SIZE - 1), 1);
    KEXPECT_EQ(t_truncate(mnt, "big", MNFS_MAX_SIZE + 1), -EFBIG);
    KEXPECT_EQ(t_truncate(mnt, "big", MNFS_MAX_SIZE), 0);
    KEXPECT_EQ(t_truncate(mnt, "big", 1ull << 40), 0);
    /* Every second block, written backwards: a deep and wide extent tree. */
    KEXPECT_EQ(t_create(mnt, "holes", 0600), 0);
    for (u32 i = 0; i < 600; i++) {
        u32 at = (i * 377 % 600) * 2 * 4096;
        KEXPECT_EQ(t_write(mnt, "holes", &at, 4, at), 4);
    }
    struct vnode *vn;
    KEXPECT_EQ(t_lookup(mnt, "holes", &vn), 0);
    KEXPECT(mnode(vn)->di.depth == 1 && vn->blocks > 600 * 8);
    vnode_put(vn);
    for (u32 i = 0; i < 600; i++) {
        u32 at = i * 2 * 4096, value = 1;
        KEXPECT_EQ(t_read(mnt, "holes", &value, 4, at), 4);
        KEXPECT_EQ(value, at);
        if (i < 599) KEXPECT_EQ(t_read(mnt, "holes", &value, 4, at + 4096), 4);
        KEXPECT_EQ(value, i < 599 ? 0 : at);
    }
    KEXPECT_EQ(mnt->type->sync(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
    for (u32 size = 1200; size; size = size * 2 / 3) {
        KEXPECT_EQ(t_truncate(mnt, "holes", size * 4096ull), 0);
        KEXPECT_EQ(mnt->type->sync(mnt), 0);
        KEXPECT_EQ(fsck_disk(d), 0);
    }
    KEXPECT_EQ(t_unlink(mnt, "holes"), 0);
    KEXPECT_EQ(t_unlink(mnt, "big"), 0);
    struct statfs st;
    KEXPECT_EQ(t_umount(mnt), 0);
    mnt = mount(d, 0);
    mnt->type->statfs(mnt, &st);
    KEXPECT_EQ(st.f_bfree, st.f_blocks - 1);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
}

static void count_entry(void *ctx, const char *name, u8 type)
{
    u32 n = 0;
    while (*name >= '0' && *name <= '9') n = n * 10 + (u32)(*name++ - '0');
    ((u8 *)ctx)[n]++;
}
KTEST(mnfs_large_directory)
{
    enum { COUNT = 6000 };
    static u8 seen[COUNT];
    char path[300], tail[250];
    struct disk *d = fresh_disk(16, "--inodes-per-group 8192");
    struct mount *mnt = mount(d, 0);
    KEXPECT_EQ(t_mkdir(mnt, "dir", 0755), 0);
    KEXPECT_EQ(t_create(mnt, "one", 0644), 0);
    memset(tail, 'n', sizeof(tail));
    for (u32 i = 0; i < COUNT; i++) {
        snprintf(path, sizeof(path), "dir/%u-%.*s", i, (int)(i % 240), tail);
        KEXPECT_EQ(i % 3 ? t_link(mnt, "one", path) : t_create(mnt, path, 0600), 0);
    }
    KEXPECT_EQ(t_create(mnt, path, 0600), -EEXIST);
    snprintf(path, sizeof(path), "dir/%.*s%.*s", 128, tail, 128, tail);
    KEXPECT_EQ(t_create(mnt, path, 0600), -ENAMETOOLONG);
    memset(seen, 0, sizeof(seen));
    KEXPECT_EQ(t_list(mnt, "dir", 7, count_entry, seen), COUNT);
    for (u32 i = 0; i < COUNT; i++) KEXPECT_EQ(seen[i], 1);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
    mnt = mount(d, 0);
    struct vnode *vn;
    KEXPECT_EQ(t_lookup(mnt, "one", &vn), 0);
    KEXPECT_EQ(vn->nlink, 1 + COUNT / 3 * 2);
    vnode_put(vn);
    KEXPECT_EQ(t_rmdir(mnt, "dir"), -ENOTEMPTY);
    for (u32 k = 0; k < COUNT; k++) {
        u32 i = k * 4999 % COUNT;
        snprintf(path, sizeof(path), "dir/%u-%.*s", i, (int)(i % 240), tail);
        KEXPECT_EQ(t_unlink(mnt, path), 0);
        KEXPECT_EQ(t_unlink(mnt, path), -ENOENT);
        if (k == COUNT / 2) {
            KEXPECT_EQ(t_list(mnt, "dir", 1000, NULL, NULL), COUNT - k - 1);
            KEXPECT_EQ(mnt->type->sync(mnt), 0);
            KEXPECT_EQ(fsck_disk(d), 0);
        }
    }
    KEXPECT_EQ(t_lookup(mnt, "dir", &vn), 0);
    KEXPECT_EQ(vn->size, 4096);                 /* it gave its blocks back */
    vnode_put(vn);
    KEXPECT_EQ(t_create(mnt, "dir/again", 0600), 0);
    KEXPECT_EQ(t_unlink(mnt, "dir/again"), 0);
    KEXPECT_EQ(t_rmdir(mnt, "dir"), 0);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
}

KTEST(mnfs_links_and_rename)
{
    struct disk *d = fresh_disk(4, "");
    struct mount *mnt = mount(d, 0);
    struct vnode *vn, *dir;
    char text[600] = "", target[513];
    KEXPECT_EQ(t_mkdir(mnt, "a", 0755), 0);
    KEXPECT_EQ(t_mkdir(mnt, "b", 0755), 0);
    KEXPECT_EQ(t_mkdir(mnt, "a/sub", 0755), 0);
    KEXPECT_EQ(t_create(mnt, "a/f", 0644), 0);
    KEXPECT_EQ(t_write(mnt, "a/f", "first", 5, 0), 5);
    KEXPECT_EQ(t_link(mnt, "a/f", "b/g"), 0);
    KEXPECT_EQ(t_link(mnt, "a", "b/dir"), -EPERM);
    KEXPECT_EQ(t_unlink(mnt, "a/f"), 0);
    KEXPECT_EQ(t_read(mnt, "b/g", text, 99, 0), 5);
    KEXPECT(!strcmp(text, "first"));
    KEXPECT_EQ(t_unlink(mnt, "a"), -EISDIR);
    KEXPECT_EQ(t_rmdir(mnt, "b/g"), -ENOTDIR);
    KEXPECT_EQ(t_rmdir(mnt, "a"), -ENOTEMPTY);

    KEXPECT_EQ(t_create(mnt, "b/h", 0644), 0);
    KEXPECT_EQ(t_write(mnt, "b/h", "second", 6, 0), 6);
    KEXPECT_EQ(t_rename(mnt, "b/g", "b/h"), 0);         /* replaces */
    KEXPECT_EQ(t_read(mnt, "b/h", text, 99, 0), 5);
    KEXPECT_EQ(t_lookup(mnt, "b/g", &vn), -ENOENT);
    KEXPECT_EQ(t_rename(mnt, "a/sub", "b/moved"), 0);   /* across directories */
    KEXPECT_EQ(t_lookup(mnt, "a", &dir), 0);
    KEXPECT_EQ(dir->nlink, 2);
    vnode_put(dir);
    KEXPECT_EQ(t_lookup(mnt, "b", &dir), 0);
    KEXPECT_EQ(dir->nlink, 3);
    vnode_put(dir);
    KEXPECT_EQ(t_rename(mnt, "a", "b/moved"), 0);       /* over an empty directory */
    KEXPECT_EQ(t_rename(mnt, "b/moved", "b/h"), -ENOTDIR);
    KEXPECT_EQ(t_rename(mnt, "b/h", "b/moved"), -EISDIR);
    KEXPECT_EQ(t_create(mnt, "b/moved/x", 0644), 0);
    KEXPECT_EQ(t_mkdir(mnt, "c", 0755), 0);
    KEXPECT_EQ(t_rename(mnt, "c", "b/moved"), -ENOTEMPTY);

    memset(target, 't', 512);
    target[512] = 0;
    KEXPECT_EQ(t_symlink(mnt, "short", "b/h"), 0);
    KEXPECT_EQ(t_symlink(mnt, "long", target), 0);
    KEXPECT_EQ(t_symlink(mnt, "none", ""), -ENOENT);
    KEXPECT_EQ(t_lookup(mnt, "long", &vn), 0);
    KEXPECT_EQ(vn->ops->readlink(vn, text, sizeof(text)), 512);
    KEXPECT(!memcmp(text, target, 512));
    vnode_put(vn);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
}

KTEST(mnfs_open_unlinked)
{
    struct disk *d = fresh_disk(4, "");
    struct mount *mnt = mount(d, 0);
    struct vnode *vn;
    static u8 a[50000], b[50000];
    fill(a, sizeof(a), 9);
    KEXPECT_EQ(t_create(mnt, "f", 0644), 0);
    KEXPECT_EQ(t_write(mnt, "f", a, sizeof(a), 0), sizeof(a));
    KEXPECT_EQ(t_lookup(mnt, "f", &vn), 0);
    KEXPECT_EQ(t_unlink(mnt, "f"), 0);
    KEXPECT_EQ(vn->nlink, 0);
    KEXPECT_EQ(vn->ops->write(vn, "more", 4, sizeof(a)), 4);
    KEXPECT_EQ(vn->ops->read(vn, b, sizeof(b), 0), sizeof(b));
    KEXPECT(!memcmp(a, b, sizeof(a)));
    KEXPECT_EQ(mnt->type->sync(mnt), 0);
    /* "Pull the plug" now: the next mount deletes the file. */
    static u8 *copy;
    copy = host_malloc(d->size, 16);
    memcpy(copy, d->data, d->size);
    KEXPECT_EQ(fsck_disk(d), 0);
    vnode_put(vn);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
    struct disk *d2 = disk_open(1, copy, d->size);
    host_free(copy);
    mnt = mount(d2, 0);
    struct statfs st;
    mnt->type->statfs(mnt, &st);
    KEXPECT(st.f_ffree == st.f_files - 1 && st.f_bfree == st.f_blocks - 1);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d2), 0);
}

KTEST(mnfs_attributes_and_special)
{
    struct disk *d = fresh_disk(4, "");
    struct mount *mnt = mount(d, 0);
    struct vnode *vn, *root = mnt->root->vnode;
    KEXPECT_EQ(root->ops->create(root, "null", 4, S_IFCHR | 0666, 1, 2, 0x103, &vn), 0);
    KEXPECT(S_ISCHR(vn->mode) && vn->rdev == 0x103);
    struct vattr attr = {.mask = ATTR_MODE | ATTR_UID | ATTR_GID | ATTR_ATIME | ATTR_MTIME,
                         .mode = 01600, .uid = 70000, .gid = 80000, .atime = 5, .mtime = -7};
    KEXPECT_EQ(vn->ops->setattr(vn, &attr), 0);
    vnode_put(vn);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
    mnt = mount(d, 0);
    KEXPECT_EQ(t_lookup(mnt, "null", &vn), 0);
    KEXPECT(vn->mode == (S_IFCHR | 01600) && vn->uid == 70000 && vn->gid == 80000);
    KEXPECT(vn->atime == 5 && vn->mtime == -7 && vn->rdev == 0x103 && vn->ctime > 0);
    vnode_put(vn);
    KEXPECT_EQ(t_umount(mnt), 0);
}

KTEST(mnfs_no_space)
{
    struct disk *d = fresh_disk(3, "--inodes-per-group 128");
    struct mount *mnt = mount(d, 0);
    struct statfs st;
    static u8 a[65536], b[65536];
    char path[64];
    mnt->type->statfs(mnt, &st);
    u64 total = st.f_bfree;
    for (int round = 0; round < 3; round++) {
        KEXPECT_EQ(t_create(mnt, "f", 0644), 0);
        u64 pos = 0;
        ssize_t n;
        while ((n = t_write(mnt, "f", a, sizeof(a) - 11, pos)) > 0) {
            fill(a, 100, (u32)pos);
            pos += (u64)n;
        }
        KEXPECT_EQ(n, -ENOSPC);
        mnt->type->statfs(mnt, &st);
        KEXPECT(st.f_bfree == 0 && pos / 4096 >= total - 2);
        KEXPECT_EQ(t_mkdir(mnt, "d", 0755), -ENOSPC);
        KEXPECT_EQ(t_create(mnt, "tiny", 0644), 0);     /* needs no block */
        KEXPECT_EQ(t_write(mnt, "tiny", "inline", 6, 0), 6);
        KEXPECT_EQ(t_write(mnt, "tiny", a, 500, 0), -ENOSPC);
        KEXPECT_EQ(t_read(mnt, "tiny", b, 500, 0), 6);  /* unchanged by the failure */
        KEXPECT_EQ(t_unlink(mnt, "tiny"), 0);
        KEXPECT_EQ(mnt->type->sync(mnt), 0);
        KEXPECT_EQ(fsck_disk(d), 0);
        KEXPECT_EQ(t_unlink(mnt, "f"), 0);
        /* The space is there again at once, although nothing was synced. */
        KEXPECT_EQ(t_mkdir(mnt, "d", 0755), 0);
        KEXPECT_EQ(t_rmdir(mnt, "d"), 0);
    }
    int made = 0, error;
    for (;; made++) {
        snprintf(path, sizeof(path), "inode%d", made);
        if ((error = t_create(mnt, path, 0600))) break;
    }
    KEXPECT_EQ(error, -ENOSPC);
    KEXPECT_EQ(made, 127);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
}

KTEST(mnfs_out_of_memory)
{
    struct disk *d = fresh_disk(4, "");
    struct mount *mnt = mount(d, 0);
    static u8 a[20000];
    char path[100], to[100];
    int failures = 0;
    /* Fail the n-th allocation inside each operation: it must have no effect. */
    for (unsigned n = 1; n < 40; n++) {
        for (int op = 0; op < 6; op++) {
            mm_reclaim(1000);
            snprintf(path, sizeof(path), "f%u", n);
            snprintf(to, sizeof(to), "to%u", n);
            host_fail_alloc_after(n);
            int error;
            if (op == 0) error = t_create(mnt, path, 0600);
            else if (op == 1) error = (int)t_write(mnt, path, a, sizeof(a), 4096 * n);
            else if (op == 2) error = t_rename(mnt, path, to);
            else if (op == 3) error = t_mkdir(mnt, path, 0700);
            else if (op == 4) error = t_truncate(mnt, to, 5000);
            else error = t_unlink(mnt, to);
            host_fail_alloc_after(0);
            if (error == -ENOMEM) failures++;
            else KEXPECT(error >= 0 || error == -ENOENT || error == -EEXIST);
        }
    }
    KEXPECT(failures > 20);
    KEXPECT(!(mnt->flags & MS_RDONLY));
    KEXPECT_EQ(t_create(mnt, "still alive", 0600), 0);
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
}

KTEST(mnfs_io_errors)
{
    for (u32 n = 1; n < 60; n += 3) {
        struct disk *d = fresh_disk(4, "");
        struct mount *mnt = mount(d, 0);
        static u8 a[30000];
        KEXPECT(mnt);
        KEXPECT_EQ(t_create(mnt, "before", 0600), 0);
        KEXPECT_EQ(t_fsync(mnt, "before"), 0);
        d->fail_after = n;
        int errors = 0;
        char path[20];
        for (u32 i = 0; i < 40; i++) {
            snprintf(path, sizeof(path), "f%u", i);
            if (t_create(mnt, path, 0600)) errors++;
            else if (t_write(mnt, path, a, sizeof(a), 0) < 0) errors++;
            else if (t_fsync(mnt, path)) errors++;
        }
        KEXPECT(errors > 0 && d->failing);
        KEXPECT_EQ(t_create(mnt, "after", 0600), -EROFS);
        KEXPECT(t_umount(mnt) != 0);
        KEXPECT_EQ(fsck_disk(d), 0);    /* the journal has a consistent state */
        d->failing = false;
        mnt = mount(d, 0);
        struct vnode *vn;
        KEXPECT(mnt && t_lookup(mnt, "before", &vn) == 0);
        vnode_put(vn);
        KEXPECT_EQ(t_umount(mnt), 0);
        KEXPECT_EQ(fsck_disk(d), 0);
    }
}

KTEST(mnfs_periodic_commit)
{
    struct disk *d = fresh_disk(4, "");
    struct mount *mnt = mount(d, 0);
    KEXPECT_EQ(t_create(mnt, "f", 0600), 0);
    static u8 a[9000], b[9000];
    fill(a, sizeof(a), 3);
    KEXPECT_EQ(t_write(mnt, "f", a, 9000, 0), 9000);
    disk_record(d);
    host_run_for(20 * NSEC_PER_SEC);
    KEXPECT(d->event_count >= 3);
    struct disk *d2 = disk_open(1, d->data, d->size);   /* no unmount, no sync */
    struct mount *second = mount(d2, 0);
    KEXPECT_EQ(t_read(second, "f", b, 9000, 0), 9000);
    KEXPECT(!memcmp(a, b, 9000));
    KEXPECT_EQ(t_umount(second), 0);
    KEXPECT_EQ(t_umount(mnt), 0);
}

/* A tree written by the tool is read by the driver and the other way round. */
KTEST(mnfs_tool_interoperation)
{
    size_t size;
    u8 *image;
    char command[1600];
    const char *path = host_tmp("interop.img"), *list = host_tmp("interop.manifest");
    struct disk *d = fresh_disk(8, "--inodes-per-group 2048");
    struct mount *mnt = mount(d, 0);
    static u8 a[1000000], b[1000000];
    fill(a, sizeof(a), 77);
    KEXPECT_EQ(t_mkdir(mnt, "from driver", 0750), 0);
    KEXPECT_EQ(t_create(mnt, "from driver/big", 0604), 0);
    KEXPECT_EQ(t_write(mnt, "from driver/big", a, sizeof(a), 0), sizeof(a));
    for (u32 i = 0; i < 300; i++) {
        char name[64];
        snprintf(name, sizeof(name), "from driver/%u.txt", i);
        KEXPECT_EQ(t_create(mnt, name, 0600), 0);
        KEXPECT_EQ(t_write(mnt, name, name, strlen(name), 0), (ssize_t)strlen(name));
    }
    KEXPECT_EQ(mnt->type->sync(mnt), 0);
    KEXPECT(!host_save(path, d->data, d->size));        /* journal not empty */
    KEXPECT_EQ(t_umount(mnt), 0);
    snprintf(command, sizeof(command),
             "set -e; python3 tools/mnfs.py get %s '/from driver/big' %s.big;"
             "test $(stat -c %%s %s.big) = 1000000;"
             "test \"$(python3 tools/mnfs.py cat %s '/from driver/123.txt')\" = 'from driver/123.txt';"
             "test $(python3 tools/mnfs.py ls %s '/from driver' | wc -l) = 301;"
             "for i in $(seq 1 700); do printf 'file\\t/tool/%%s\\t0711\\t3\\t4\\t%s.big\\n' $i; done > %s;"
             "sed -i 's/interop.img.big/interop.img.small/; $ s/small/big/' %s; echo small > %s.small;"
             "printf 'link\\t/tool/link\\t0777\\t0\\t0\\t../from driver/big\\n' >> %s;"
             "python3 tools/mnfs.py sync %s --manifest %s > /dev/null;"
             "python3 tools/mnfs.py fsck -q %s", path, path, path, path, path, path, list, list,
             path, list, path, list, path);
    KEXPECT_EQ(host_command(command), 0);
    image = host_load(path, &size);
    KEXPECT(image && size == d->size);
    d = disk_open(0, image, size);
    host_unload(image);
    mnt = mount(d, 0);
    KEXPECT(mnt);
    KEXPECT_EQ(t_list(mnt, "tool", 50, NULL, NULL), 701);
    KEXPECT_EQ(t_read(mnt, "tool/350", b, sizeof(b), 0), 6);
    KEXPECT(!memcmp(b, "small\n", 6));
    KEXPECT_EQ(t_read(mnt, "tool/700", b, sizeof(b), 0), sizeof(b));
    KEXPECT(!memcmp(a, b, sizeof(a)));
    KEXPECT_EQ(t_read(mnt, "from driver/big", b, sizeof(b), 0), sizeof(b));
    KEXPECT(!memcmp(a, b, sizeof(a)));
    struct vnode *vn;
    KEXPECT_EQ(t_lookup(mnt, "tool/7", &vn), 0);
    KEXPECT(vn->mode == (S_IFREG | 0711) && vn->uid == 3 && vn->gid == 4);
    vnode_put(vn);
    KEXPECT_EQ(t_lookup(mnt, "tool/link", &vn), 0);
    KEXPECT(S_ISLNK(vn->mode) && vn->size == 18);
    vnode_put(vn);
    for (u32 i = 1; i <= 700; i += 2) {
        char name[32];
        snprintf(name, sizeof(name), "tool/%u", i);
        KEXPECT_EQ(t_unlink(mnt, name), 0);
    }
    KEXPECT_EQ(t_umount(mnt), 0);
    KEXPECT_EQ(fsck_disk(d), 0);
}

void host_setup(void) { log_set_console_level(LOG_PANIC); }
