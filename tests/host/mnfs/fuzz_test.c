/* Random operations compared with a model, and damaged images. */
#include "common.h"

/* --- Model: a tree of nodes whose contents live in memory ----------------------------- */
#define NODES 120
#define FILE_MAX 200000
struct model_node {
    bool used, dir;
    int parent;
    char name[40];
    u8 *data;
    u32 size, capacity;
};
static struct model_node nodes[NODES];

static void model_reset(void)
{
    for (int i = 0; i < NODES; i++) host_free(nodes[i].data);
    memset(nodes, 0, sizeof(nodes));
    nodes[0] = (struct model_node){.used = true, .dir = true, .parent = 0};
}
static void path_of(int i, char *out, size_t size)
{
    if (!i) {
        out[0] = 0;
        return;
    }
    path_of(nodes[i].parent, out, size);
    if (out[0]) strlcat(out, "/", size);
    strlcat(out, nodes[i].name, size);
}
static int find(int parent, const char *name)
{
    for (int i = 1; i < NODES; i++)
        if (nodes[i].used && nodes[i].parent == parent && !strcmp(nodes[i].name, name)) return i;
    return -1;
}
static int pick(bool want_dir)
{
    int found = want_dir ? 0 : -1, seen = want_dir;
    for (int i = 1; i < NODES; i++)
        if (nodes[i].used && nodes[i].dir == want_dir && t_random() % (u32)++seen == 0) found = i;
    return found;
}
static bool has_children(int dir)
{
    for (int i = 1; i < NODES; i++)
        if (nodes[i].used && nodes[i].parent == dir) return true;
    return false;
}
static bool inside(int node, int dir)
{
    for (;; node = nodes[node].parent) {
        if (node == dir) return true;
        if (!node) return false;
    }
}
static void resize(struct model_node *n, u32 size)
{
    if (size > n->capacity) {
        u8 *data = host_malloc(FILE_MAX + 70000, 16);
        memset(data, 0, FILE_MAX + 70000);
        n->capacity = FILE_MAX + 70000;
        if (n->data) memcpy(data, n->data, n->size);
        host_free(n->data);
        n->data = data;
    }
    if (size < n->size) memset(n->data + size, 0, n->size - size);
    n->size = size;
}
static void delete_node(int i)
{
    host_free(nodes[i].data);
    memset(&nodes[i], 0, sizeof(nodes[i]));
}

static bool model_step(struct mount *mnt)
{
    static u8 buf[70000], back[FILE_MAX + 70000];
    char path[1024], other[1024], name[40];
    u32 r = t_random() % 100;
    int dir = pick(true), file = pick(false);
    /* Few different names: collisions and replacements are frequent. */
    snprintf(name, sizeof(name), t_random() % 4 ? "n%u" : "a much longer name %u", t_random() % 30);
    if (r < 22) {
        int slot = 1;
        while (slot < NODES && nodes[slot].used) slot++;
        if (slot == NODES) return true;
        path_of(dir, path, sizeof(path));
        if (strlen(path) > 700) return true;
        if (path[0]) strlcat(path, "/", sizeof(path));
        strlcat(path, name, sizeof(path));
        bool make_dir = r < 7;
        int error = make_dir ? t_mkdir(mnt, path, 0755) : t_create(mnt, path, 0644);
        if (find(dir, name) >= 0) return error == -EEXIST;
        if (error) return false;
        nodes[slot] = (struct model_node){.used = true, .dir = make_dir, .parent = dir};
        strlcpy(nodes[slot].name, name, sizeof(nodes[slot].name));
        return true;
    }
    if (r < 60 && file > 0) {
        struct model_node *f = &nodes[file];
        path_of(file, path, sizeof(path));
        u32 n = t_random() % (t_random() % 3 ? 300 : sizeof(buf)), pos;
        pos = t_random() % 3 ? f->size : t_random() % (f->size + 9000);
        if (pos > FILE_MAX) pos = t_random() % FILE_MAX;
        if (r < 45) {
            fill(buf, n, t_random());
            if (t_write(mnt, path, buf, n, pos) != (ssize_t)n) return false;
            if (n) {
                resize(f, MAX(f->size, pos + n));
                memcpy(f->data + pos, buf, n);
            }
            return true;
        }
        if (r < 52) {
            u32 size = t_random() % 3 ? f->size / 2 : pos;
            if (t_truncate(mnt, path, size)) return false;
            resize(f, size);
            return true;
        }
        ssize_t want = pos >= f->size ? 0 : (ssize_t)MIN(n, f->size - pos);
        return t_read(mnt, path, back, n, pos) == want && !memcmp(back, f->data + pos, (size_t)want);
    }
    if (r < 72 && file > 0) {
        path_of(file, path, sizeof(path));
        if (t_unlink(mnt, path)) return false;
        delete_node(file);
        return true;
    }
    if (r < 76 && dir) {
        path_of(dir, path, sizeof(path));
        int error = t_rmdir(mnt, path);
        if (has_children(dir)) return error == -ENOTEMPTY;
        if (error) return false;
        delete_node(dir);
        return true;
    }
    if (r < 92) {
        int from = t_random() % 3 ? file : pick(true);
        if (from <= 0 || inside(dir, from)) return true;
        path_of(from, path, sizeof(path));
        path_of(dir, other, sizeof(other));
        if (strlen(other) > 700) return true;
        if (other[0]) strlcat(other, "/", sizeof(other));
        strlcat(other, name, sizeof(other));
        int target = find(dir, name), expected = 0;
        if (target == from) expected = 0;
        else if (target > 0 && nodes[target].dir != nodes[from].dir)
            expected = nodes[target].dir ? -EISDIR : -ENOTDIR;
        else if (target > 0 && nodes[target].dir && has_children(target)) expected = -ENOTEMPTY;
        if (t_rename(mnt, path, other) != expected) return false;
        if (expected || target == from) return true;
        if (target > 0) delete_node(target);
        nodes[from].parent = dir;
        strlcpy(nodes[from].name, name, sizeof(nodes[from].name));
        return true;
    }
    if (r < 94 && file > 0) {
        path_of(file, path, sizeof(path));
        return t_fsync(mnt, path) == 0;
    }
    if (r < 95) mm_reclaim(200);
    if (r == 96) host_run_for(3 * NSEC_PER_SEC);
    if (r == 97) return mnt->type->sync(mnt) == 0;
    return true;
}

static bool compare(struct mount *mnt)
{
    static u8 back[FILE_MAX + 70000];
    char path[1024];
    for (int i = 0; i < NODES; i++) {
        if (!nodes[i].used) continue;
        path_of(i, path, sizeof(path));
        if (!nodes[i].dir) {
            if (t_read(mnt, path, back, sizeof(back), 0) != (ssize_t)nodes[i].size) return false;
            if (memcmp(back, nodes[i].data, nodes[i].size)) return false;
            continue;
        }
        int children = 0;
        for (int k = 1; k < NODES; k++) children += nodes[k].used && nodes[k].parent == i;
        if (t_list(mnt, path, 3, NULL, NULL) != children) return false;
    }
    return true;
}

KTEST(mnfs_model_fuzz)
{
    for (u32 seed = 1; seed <= 6; seed++) {
        t_seed = seed * 7919;
        struct disk *d = fresh_disk(seed % 2 ? 16 : 32, "");
        model_reset();
        for (int round = 0; round < 4; round++) {
            int error;
            struct mount *mnt = t_mount(&mnfs_type, d, 0, &error);
            KEXPECT_EQ(error, 0);
            KEXPECT(compare(mnt));
            for (int step = 0; step < 700; step++) {
                if (model_step(mnt)) continue;
                ktest_fail(__FILE__, __LINE__, "seed %u round %d step %d", seed, round, step);
                return;
            }
            KEXPECT(compare(mnt));
            KEXPECT_EQ(t_umount(mnt), 0);
            KEXPECT_EQ(live_vnodes, 0);
            KEXPECT_EQ(fsck_disk(d), 0);
        }
    }
}

/* Several threads at once: block I/O switches between them everywhere. */
static struct { struct mount *mnt; int running, errors; } shared;
static void hammer(void *arg)
{
    int id = (int)(intptr_t)arg;
    static u8 bufs[4][20000];
    u8 *buf = bufs[id];
    char path[64], other[64];
    for (u32 i = 0; i < 300 && !shared.errors; i++) {
        snprintf(path, sizeof(path), "t%d-%u", id, i % 17);
        snprintf(other, sizeof(other), "d%u/t%d-%u", i % 3, id, i % 5);
        int error = t_create(shared.mnt, path, 0644);
        if (error && error != -EEXIST) shared.errors++;
        u32 n = (i * 773 + (u32)id * 99) % sizeof(bufs[0]);
        fill(buf, n, i + (u32)id);
        if (t_write(shared.mnt, path, buf, n, 0) != (ssize_t)n) shared.errors++;
        if (t_read(shared.mnt, path, buf, n, 0) != (ssize_t)n) shared.errors++;
        for (u32 k = 0; k < n; k++)
            if (buf[k] != (u8)((i + (u32)id) * 31 + k + (k >> 8) * 7)) shared.errors++;
        if (i % 3 == 0 && t_rename(shared.mnt, path, other)) shared.errors++;
        if (i % 7 == 0 && i % 3 && t_unlink(shared.mnt, path)) shared.errors++;
        if (i % 11 == 0 && shared.mnt->type->sync(shared.mnt)) shared.errors++;
        if (i % 13 == 0) t_list(shared.mnt, "d1", 4, NULL, NULL);
        schedule();
    }
    shared.running--;
}
KTEST(mnfs_concurrent)
{
    struct disk *d = fresh_disk(16, "");
    int error;
    shared.mnt = t_mount(&mnfs_type, d, 0, &error);
    KEXPECT_EQ(error, 0);
    KEXPECT(!t_mkdir(shared.mnt, "d0", 0755) && !t_mkdir(shared.mnt, "d1", 0755) &&
            !t_mkdir(shared.mnt, "d2", 0755));
    shared.running = 4;
    shared.errors = 0;
    for (int i = 0; i < 4; i++) kthread_create("hammer", hammer, (void *)(intptr_t)i);
    while (shared.running) thread_sleep_ns(NSEC_PER_MSEC);
    KEXPECT_EQ(shared.errors, 0);
    KEXPECT_EQ(t_umount(shared.mnt), 0);
    KEXPECT_EQ(live_vnodes, 0);
    KEXPECT_EQ(fsck_disk(d), 0);
}

/* --- Damaged images ------------------------------------------------------------------------- */
/* Recompute the checksum of a metadata block, so that the structural checks are
 * tested and not only the checksums. */
static void fix_checksum(struct mnfs *fs, u8 *image, u64 block)
{
    u8 *b = image + block * 4096;
    struct mnfs_header *h = (struct mnfs_header *)b;
    if (block >= 2 && block < fs->sb.orphan_start) {
        struct mnfs_group *gd = (struct mnfs_group *)b;
        for (u32 g = 0; g < fs->sb.group_count; g++) gd[g].crc = mnfs_group_crc(fs, g, &gd[g]);
    } else if (block == group_bitmap(fs, 0) || block == group_bitmap(fs, 0) + 1) {
        struct mnfs_group *gd = (struct mnfs_group *)(image + 2 * 4096);
        u32 crc = crc32c(fs->seed, b, 4096);
        if (block == group_bitmap(fs, 0)) gd->block_bitmap_crc = crc;
        else gd->inode_bitmap_crc = crc;
        gd->crc = mnfs_group_crc(fs, 0, gd);
    } else if (block >= group_bitmap(fs, 0) + 2 && block < group_data(fs, 0)) {
        for (u32 i = 0; i < 16; i++) {
            struct mnfs_inode *di = (struct mnfs_inode *)b + i;
            u32 ino = (u32)(block - group_bitmap(fs, 0) - 2) * 16 + i + 1;
            if (!di->crc) continue;
            di->crc = 0;
            di->crc = crc32c(crc32c(fs->seed, &ino, 4), di, 256);
        }
    } else if (h->magic == MNFS_EXTENT_MAGIC || h->magic == MNFS_DIR_MAGIC ||
               h->magic == MNFS_ORPHAN_MAGIC) {
        h->crc = mnfs_node_crc(fs, b);
    }
}

static u8 *populated_image(size_t *size)
{
    static u8 *image;
    char path[300];
    struct disk *d = fresh_disk(4, "");
    *size = d->size;
    if (image) return image;
    int error;
    struct mount *mnt = t_mount(&mnfs_type, d, 0, &error);
    static u8 data[40000];
    ASSERT(mnt && !t_mkdir(mnt, "dir", 0755) && !t_mkdir(mnt, "dir/deeper", 0755));
    for (u32 i = 0; i < 180; i++) {
        snprintf(path, sizeof(path), "dir/a name of some length to fill directory blocks %u", i);
        ASSERT(!t_create(mnt, path, 0644));
        if (i < 20) t_write(mnt, path, data, i * 911, 0);
    }
    ASSERT(!t_create(mnt, "sparse", 0644) && !t_symlink(mnt, "link", "dir/deeper"));
    for (u32 i = 0; i < 40; i++) t_write(mnt, "sparse", "x", 1, i * 8192ull);
    ASSERT(!t_umount(mnt));
    image = host_malloc(*size, 16);
    memcpy(image, d->data, *size);
    return image;
}

KTEST(mnfs_damaged_images)
{
    size_t size;
    const u8 *good = populated_image(&size);
    u8 *image = host_malloc(size, 16);
    struct mnfs fs = {0};
    memcpy(&fs.sb, good + 4096, sizeof(fs.sb));
    fs.seed = crc32c(0, fs.sb.uuid, 16);
    u32 end = (u32)group_data(&fs, 0) + 60, mounted = 0, damaged_mounts = 0;
    char command[900];
    t_seed = 4711;
    for (u32 round = 0; round < 700; round++) {
        memcpy(image, good, size);
        u32 flips = 1 + t_random() % 4;
        for (u32 i = 0; i < flips; i++) {
            u64 block = 1 + t_random() % (end - 1);
            /* The journal area is large and boring. */
            if (block > fs.sb.journal_start && block < fs.sb.journal_start + fs.sb.journal_blocks)
                block = group_bitmap(&fs, 0) + 2 + t_random() % 14;
            u32 at = t_random() % (t_random() % 2 ? 4096 : 600);
            if (t_random() % 3) image[block * 4096 + at] ^= (u8)(1u << t_random() % 8);
            else image[block * 4096 + at] = (u8)t_random();
            if (round % 4 && block > 1) fix_checksum(&fs, image, block);
        }
        struct disk *d = disk_open(0, image, size);
        int error;
        struct mount *mnt = t_mount(&mnfs_type, d, round % 3 ? 0 : MS_RDONLY, &error);
        if (mnt) {
            u32 damaged = 0;
            mounted++;
            int n = t_walk(mnt, "", &damaged);
            KEXPECT(n >= 0 || n == -EUCLEAN || n == -EIO);
            damaged_mounts += damaged > 0;
            t_unlink(mnt, "sparse");
            t_create(mnt, "new", 0644);
            t_write(mnt, "new", good, 100000, 0);
            t_rename(mnt, "new", "dir/deeper/new");
            t_truncate(mnt, "dir/deeper/new", 12345);
            t_rmdir(mnt, "dir/deeper");
            t_walk(mnt, "", &damaged);
            t_umount(mnt);
            KEXPECT_EQ(live_vnodes, 0);
        } else {
            KEXPECT(error == -EUCLEAN || error == -EINVAL || error == -ENOTSUP || error == -EIO);
        }
        if (round % 12 == 0) {          /* the repair tool brings it back */
            const char *path = host_tmp("damaged.img");
            KEXPECT(!host_save(path, image, size));
            snprintf(command, sizeof(command),
                     "python3 tools/mnfs.py fsck -q -y %s > %s.log; code=$?; "
                     "[ $code -le 1 ] && python3 tools/mnfs.py fsck -q %s || "
                     "{ cat %s.log; exit 1; }",
                     path, path, path, path);
            if (host_command(command)) {
                ktest_fail(__FILE__, __LINE__, "round %u cannot be repaired", round);
                return;
            }
        }
    }
    KEXPECT(mounted > 300 && damaged_mounts > 50);
    host_free(image);
}
