/* Mounting, unmounting and volume-wide state of FAT filesystems. */
#define LOG_CHANNEL "fat"
#include "fat.h"

#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>

#define STATE_DIRTY 0x01                /* boot sector: not unmounted properly */
#define CLEAN_BIT 0x08000000u           /* the same in FAT[1], inverted */
#define INFO_LEAD 0x41615252u
#define INFO_STRUCT 0x61417272u

static u16 get16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
static u32 get32(const u8 *p) { return get16(p) | (u32)get16(p + 2) << 16; }

int fat_damaged(struct fatfs *fs, const char *fmt, ...)
{
    if (fs->complaints < 20) {
        char text[160];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(text, sizeof(text), fmt, ap);
        va_end(ap);
        kerr("%s: %s%s", fs->bd->name, text, fs->readonly ? "" : "; now read-only");
        fs->complaints++;
    }
    fs->damaged = fs->readonly = true;
    fs->mnt->flags |= MS_RDONLY;
    return -EUCLEAN;
}

/* --- The mark of volumes in use ------------------------------------------------------ */
static int set_dirty(struct fatfs *fs, bool dirty)
{
    u8 state;
    if (blk_pread(fs->bd, &state, 1, 65) != 1) return -EIO;
    state = (u8)(dirty ? state | STATE_DIRTY : state & ~STATE_DIRTY);
    if (blk_pwrite(fs->bd, &state, 1, 65) != 1) return -EIO;
    for (u32 i = 0; i < fs->fats; i++) {
        u32 entry;
        u64 pos = fs->fat_start + i * fs->fat_bytes + 4;
        if (!fs->all_fats && i != fs->active) continue;
        if (blk_pread(fs->bd, &entry, 4, pos) != 4) return -EIO;
        entry = dirty ? entry & ~CLEAN_BIT : entry | CLEAN_BIT;
        if (blk_pwrite(fs->bd, &entry, 4, pos) != 4) return -EIO;
    }
    fs->dirty = dirty;
    return 0;
}
int fat_begin(struct fatfs *fs)
{
    if (fs->readonly || (fs->mnt->flags & MS_RDONLY)) return -EROFS;
    if (fs->dirty) return 0;
    int error = set_dirty(fs, true);
    return error ? error : bsync(fs->bd);       /* on the disk before any change */
}

static int write_info(struct fatfs *fs)
{
    if (!fs->info || !fs->dirty) return 0;
    if (!fs->free_known) {
        int error = fat_count_free(fs);
        if (error) return error;
    }
    u32 values[2] = {fs->free, cluster_valid(fs, fs->next) ? fs->next : 2}, old[2];
    if (blk_pread(fs->bd, old, 8, fs->info + 488) == 8 && !memcmp(old, values, 8)) return 0;
    return blk_pwrite(fs->bd, values, 8, fs->info + 488) == 8 ? 0 : -EIO;
}
static int fat_sync(struct mount *mnt)
{
    struct fatfs *fs = mnt->priv;
    mutex_lock(&fs->lock);
    int error = fs->readonly ? 0 : write_info(fs), result = bsync(fs->bd);
    mutex_unlock(&fs->lock);
    return error ? error : result;
}
/* Everything written, nothing in progress: the volume may be marked clean,
 * unless it already came damaged or was not unmounted before. */
static int settle(struct fatfs *fs)
{
    int error = fs->readonly ? 0 : write_info(fs), result = bsync(fs->bd);
    if (!error) error = result;
    if (!error && fs->dirty && !fs->was_dirty && !fs->damaged) {
        error = set_dirty(fs, false);
        result = bsync(fs->bd);
        if (!error) error = result;
    }
    return error;
}

/* --- Mounting -------------------------------------------------------------------------- */
static bool power_of_two(u32 v) { return v && !(v & (v - 1)); }

static int read_layout(struct fatfs *fs, char *label)
{
    u8 b[512];
    struct block_device *bd = fs->bd;
    if (blk_pread(bd, b, sizeof(b), 0) != sizeof(b)) return -EIO;
    u32 sector = get16(b + 11), per_cluster = b[13], reserved = get16(b + 14);
    u32 roots = get16(b + 17), total = get16(b + 19), fat = get16(b + 22);
    fs->fats = b[16];
    if (get16(b + 510) != 0xaa55 || !power_of_two(sector) || sector < 512 || sector > 4096 ||
        !power_of_two(per_cluster) || per_cluster * sector > 65536 || !reserved || !fs->fats ||
        fs->fats > 4 || (b[21] != 0xf0 && b[21] < 0xf8))
        return -EINVAL;
    fs->wide = !fat;
    if (fs->wide) fat = get32(b + 36);
    if (!total) total = get32(b + 32);
    u64 root_sectors = DIV_ROUND_UP(roots * 32u, sector);
    u64 data = reserved + (u64)fs->fats * fat + root_sectors;
    if (!fat || data >= total || (u64)total * sector > bd->sectors * 512 ||
        (fs->wide ? roots != 0 : !roots || roots * 32u % sector))
        return -EINVAL;

    fs->sector = sector;
    fs->cluster_size = per_cluster * sector;
    fs->fat_start = (u64)reserved * sector;
    fs->fat_bytes = (u64)fat * sector;
    fs->root_start = fs->fat_start + fs->fats * fs->fat_bytes;
    fs->root_entries = roots;
    fs->data_start = data * sector;
    u64 clusters = (total - data) / per_cluster, entries = fs->fat_bytes / (fs->wide ? 4 : 2);
    if (!fs->wide && (clusters < 4085 || clusters > 65524)) return -EINVAL;     /* FAT12 */
    if (clusters + 2 > entries) {
        kwarn("%s: the FAT covers only %llu clusters", bd->name, (unsigned long long)entries - 2);
        clusters = entries > 2 ? entries - 2 : 0;
    }
    if (!clusters || clusters > 0x0ffffff5) return -EINVAL;
    fs->end = (u32)clusters + 2;
    fs->all_fats = true;

    const u8 *ext = b + (fs->wide ? 64 : 36);
    fs->was_dirty = ext[1] & STATE_DIRTY;
    if (ext[2] == 0x29) {
        fs->serial = get32(ext + 3);
        fat_label_to_utf8(ext + 7, label);
    }
    if (!fs->wide) return 0;

    u32 flags = get16(b + 40), info = get16(b + 48);
    fs->root_cluster = get32(b + 44);
    if (get16(b + 42) || !cluster_valid(fs, fs->root_cluster)) return -EINVAL;
    if (flags & 0x80) {
        fs->active = flags & 15;
        fs->all_fats = false;
        if (fs->active >= fs->fats) return -EINVAL;
    }
    fs->info = info && info < reserved ? (u64)info * sector : 0;
    return 0;
}
static int read_state(struct fatfs *fs)
{
    u32 entry;
    if (!fs->wide) return 0;
    if (blk_pread(fs->bd, &entry, 4, fs->fat_start + fs->active * fs->fat_bytes + 4) != 4)
        return -EIO;
    if (!(entry & CLEAN_BIT)) fs->was_dirty = true;
    fs->next = 2;
    if (!fs->info) return 0;
    u8 b[512];
    if (blk_pread(fs->bd, b, sizeof(b), fs->info) != sizeof(b)) return -EIO;
    if (get32(b) != INFO_LEAD || get32(b + 484) != INFO_STRUCT) {
        fs->info = 0;                   /* not ours to write either */
        return 0;
    }
    fs->free = get32(b + 488);
    fs->free_known = !fs->was_dirty && fs->free <= fs->end - 2;
    fs->next = get32(b + 492);
    if (!cluster_valid(fs, fs->next)) fs->next = 2;
    return 0;
}

static int parse_options(struct fatfs *fs, const char *options)
{
    fs->umask = 022;
    while (options && *options) {
        const char *comma = strchr(options, ',');
        size_t len = comma ? (size_t)(comma - options) : strlen(options);
        char word[32];
        if (len >= sizeof(word)) return -EINVAL;
        memcpy(word, options, len);
        word[len] = 0;
        int error = 0;
        if (!strncmp(word, "uid=", 4)) error = kstrtou32(word + 4, 10, &fs->uid);
        else if (!strncmp(word, "gid=", 4)) error = kstrtou32(word + 4, 10, &fs->gid);
        else if (!strncmp(word, "umask=", 6)) error = kstrtou32(word + 6, 8, &fs->umask);
        else if (len) error = -EINVAL;
        if (error || fs->umask > 0777) return -EINVAL;
        options += len + (comma ? 1 : 0);
    }
    return 0;
}

static int fat_mount(struct mount *mnt, const char *options, struct vnode **root)
{
    char label[40] = "", found[40] = "";
    struct fatfs *fs = kzalloc(sizeof(*fs));
    if (!fs) return -ENOMEM;
    fs->mnt = mnt;
    fs->bd = mnt->bdev;
    mutex_init(&fs->lock);
    for (u32 i = 0; i < FAT_BUCKETS; i++) {
        list_init(&fs->by_pos[i]);
        list_init(&fs->by_ino[i]);
    }
    int error = parse_options(fs, options);
    if (!error) error = read_layout(fs, label);
    if (!error) error = read_state(fs);
    if (error) goto fail;
    mnt->priv = fs;
    if (!fs->wide && !(mnt->flags & MS_RDONLY)) {
        kinfo("%s: FAT16 is supported read-only", fs->bd->name);
        mnt->flags |= MS_RDONLY;
    }
    fs->readonly = !fs->wide;
    if (fs->was_dirty) kwarn("%s: was not unmounted properly", fs->bd->name);
    struct vnode *vn = fat_root(fs);
    if (IS_ERR(vn)) {
        error = (int)PTR_ERR(vn);
        goto fail;
    }
    mutex_lock(&fs->lock);
    if (fat_find_label(fs, fnode(vn), found, sizeof(found)) == 1) strlcpy(label, found, sizeof(label));
    mutex_unlock(&fs->lock);
    if (strcmp(label, "NO NAME")) strlcpy(mnt->label, label, sizeof(mnt->label));
    *root = vn;
    return 0;
fail:
    mnt->priv = NULL;
    binvalidate(mnt->bdev);
    kfree(fs);
    return error;
}
static int fat_unmount(struct mount *mnt)
{
    struct fatfs *fs = mnt->priv;
    mutex_lock(&fs->lock);
    int error = settle(fs);
    mutex_unlock(&fs->lock);
    binvalidate(fs->bd);
    mnt->priv = NULL;
    kfree(fs);
    return error;
}
static int fat_remount(struct mount *mnt, u32 flags)
{
    struct fatfs *fs = mnt->priv;
    int error = 0;
    mutex_lock(&fs->lock);
    if (!(flags & MS_RDONLY)) {
        if (fs->readonly || (fs->bd->flags & BLK_READONLY)) error = -EROFS;
    } else if (!(mnt->flags & MS_RDONLY)) {
        error = settle(fs);
    }
    if (!error) mnt->flags = (mnt->flags & ~MS_RDONLY) | (flags & MS_RDONLY);
    mutex_unlock(&fs->lock);
    return error;
}
static int fat_statfs(struct mount *mnt, struct statfs *out)
{
    struct fatfs *fs = mnt->priv;
    memset(out, 0, sizeof(*out));
    mutex_lock(&fs->lock);
    int error = fs->free_known ? 0 : fat_count_free(fs);
    out->f_blocks = fs->end - 2;
    out->f_bfree = out->f_bavail = fs->free;
    out->f_bsize = fs->cluster_size;
    out->f_namelen = FAT_NAME_MAX;
    out->f_fsid = fs->serial;
    out->f_flags = mnt->flags;
    strlcpy(out->f_fstype, "fat", sizeof(out->f_fstype));
    strlcpy(out->f_label, mnt->label, sizeof(out->f_label));
    mutex_unlock(&fs->lock);
    return error;
}

struct fs_type fat_type = {
    .name = "fat",
    .needs_device = true,
    .mount = fat_mount,
    .unmount = fat_unmount,
    .sync = fat_sync,
    .remount = fat_remount,
    .statfs = fat_statfs,
};
static int fat_init(void) { return fs_register(&fat_type); }
INITCALL_FS(fat_init);
