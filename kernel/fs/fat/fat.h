/* FAT32 (read and write) and FAT16 (read only) driver internals.
 *
 * One mutex per mount protects everything: the FATs, directories and nodes.
 * It is never held while calling vnode_get_or_new(), which may wait for the
 * eviction of a vnode, or vnode_put(), which may evict one.
 *
 * FAT has no inodes.  A file is identified by the place of its directory entry,
 * so `struct fnode` keeps that place up to date while the vnode lives and makes
 * sure that no two living files get the same inode number. */
#pragma once

#include <kernel/blk.h>
#include <kernel/vfs.h>

#define FAT_NAME_MAX 255                /* UTF-16 units, and UTF-8 bytes here */
#define FAT_DIR_MAX 65536u              /* entries of a directory */
#define FAT_FILE_MAX 0xffffffffull

#define FAT_ATTR_RO 0x01
#define FAT_ATTR_HIDDEN 0x02
#define FAT_ATTR_SYSTEM 0x04
#define FAT_ATTR_VOLUME 0x08
#define FAT_ATTR_DIR 0x10
#define FAT_ATTR_ARCHIVE 0x20
#define FAT_ATTR_LONG 0x0f

struct fat_dirent {
    u8 name[11];
    u8 attr;
    u8 lcase;                           /* 8: base, 16: extension in lower case */
    u8 ctime_cs;                        /* creation, 10 ms units */
    u16 ctime, cdate, adate;
    u16 cluster_hi;
    u16 mtime, mdate;
    u16 cluster_lo;
    u32 size;
} __packed;
_Static_assert(sizeof(struct fat_dirent) == 32, "directory entry layout");

#define FAT_BUCKETS 128
#define NODE_MARKS 32
struct fnode {                          /* vnode->priv; without the vnode while pinned */
    struct list_node pos_node, ino_node;
    u64 ino;
    u32 pins;                           /* lookups between finding and using it */
    bool attached;                      /* some vnode->priv points here */
    bool deleted;                       /* no directory entry any more */
    bool root;
    u64 pos;                            /* device position of the 8.3 entry */
    u32 dir_first;                      /* the directory's first cluster */
    u32 slot, slots;                    /* index of the first entry (long name) and count */
    struct fat_dirent de;
    u32 first;                          /* first cluster, 0 = none */
    /* Shortcuts into the chain: marks[i] = cluster number i * stride. */
    u32 stride, marks[NODE_MARKS];
    u32 last_index, last_cluster;
    u64 next_read;                      /* sequential access detection */
};
static inline struct fnode *fnode(const struct vnode *vn) { return vn->priv; }

struct fatfs {
    struct mount *mnt;
    struct block_device *bd;
    struct mutex lock;
    bool wide;                          /* FAT32 */
    bool readonly;                      /* damaged or FAT16 */
    bool damaged;
    bool was_dirty, dirty;              /* the volume's "not unmounted" mark */
    u32 sector, cluster_size;
    u32 fats, active;                   /* active: FAT to read; mirrored if all_fats */
    bool all_fats;
    u64 fat_start, fat_bytes;           /* device positions, bytes */
    u64 root_start;                     /* FAT16: fixed root directory */
    u32 root_entries;
    u64 data_start;
    u32 end;                            /* valid clusters: 2 .. end-1 */
    u32 root_cluster;
    u64 info;                           /* position of FSInfo, 0 = none */
    u32 serial;
    u32 free, next;                     /* free clusters; where to look for one */
    bool free_known;
    u32 uid, gid, umask;
    u32 complaints;
    list_t by_pos[FAT_BUCKETS], by_ino[FAT_BUCKETS];
};
static inline struct fatfs *fatfs_of(const struct vnode *vn) { return vn->mnt->priv; }

/* fat.c */
/* Reports damage and makes the volume read-only; returns -EUCLEAN. */
int fat_damaged(struct fatfs *fs, const char *fmt, ...) __printf(2, 3);
int fat_begin(struct fatfs *fs);        /* before the first change: 0 or -EROFS */

/* table.c */
static inline u64 cluster_pos(const struct fatfs *fs, u32 cluster)
{
    return fs->data_start + (u64)(cluster - 2) * fs->cluster_size;
}
static inline bool cluster_valid(const struct fatfs *fs, u32 cluster)
{
    return cluster >= 2 && cluster < fs->end;
}
int fat_next(struct fatfs *fs, u32 cluster, u32 *next);         /* 0 = end of chain */
int fat_count_free(struct fatfs *fs);
int fat_free_chain(struct fatfs *fs, u32 first);
/* A new last cluster behind `after` (0 = a new chain). */
int fat_append(struct fatfs *fs, u32 after, bool zero, u32 *cluster);
void fat_node_forget_chain(struct fnode *fn);
/* Cluster number `index` of the file: *cluster = 0 when the chain is shorter;
 * then last_index/last_cluster describe its end if it has any. */
int fat_node_cluster(struct fatfs *fs, struct fnode *fn, u32 index, u32 *cluster);
/* Like fat_node_cluster(), but extends the chain (first may change). */
int fat_node_extend(struct fatfs *fs, struct fnode *fn, u32 index, bool zero, u32 *cluster);
int fat_node_cut(struct fatfs *fs, struct fnode *fn, u32 clusters); /* keep this many */

/* names.c */
u32 fat_utf16_to_utf8(const u16 *in, u32 units, char *out, u32 size);   /* 0 = invalid */
int fat_utf8_to_utf16(const char *in, size_t len, u16 *out);    /* units or -EINVAL */
bool fat_same_name(const char *a, size_t alen, const char *b, size_t blen);     /* any case */
u32 fat_short_to_utf8(const struct fat_dirent *de, char *out, u32 size);
void fat_label_to_utf8(const u8 *raw, char *out);        /* 11 bytes; out: 40 */
u8 fat_checksum(const u8 *name);
bool fat_name_allowed(const char *name, size_t len);
/* The 8.3 form if the name is exactly that, in capital letters. */
bool fat_plain_short(const char *name, size_t len, u8 *out);
/* 8.3 basis for a long name, without "~n". */
void fat_short_basis(const char *name, size_t len, u8 *out);
void fat_number_name(u8 *name, u32 number);     /* "LONGFI~2TXT" */
s64 fat_to_unix(u16 date, u16 time, u8 cs);     /* ns */
void fat_from_unix(s64 ns, u16 *date, u16 *time, u8 *cs);

/* dir.c */
struct found {
    u32 slot, index;                    /* first entry with the long name, the 8.3 entry */
    u64 pos;
    struct fat_dirent de;
    u32 len;
    char name[FAT_NAME_MAX + 1];
};
/* The next file at or after *index, which moves behind it.  1 = found, 0 = end. */
int fat_dir_next(struct fatfs *fs, struct fnode *dir, u32 *index, struct found *out);
int fat_dir_find(struct fatfs *fs, struct fnode *dir, const char *name, size_t len, struct found *out);
/* -EEXIST if a name differs from an existing one at most by case; `except` is
 * the position of an entry that does not count. */
int fat_dir_add(struct fatfs *fs, struct fnode *dir, const char *name, size_t len, u64 except,
            const struct fat_dirent *de, struct found *out);
int fat_dir_erase(struct fatfs *fs, struct fnode *dir, u32 slot, u32 slots);
int fat_dir_empty(struct fatfs *fs, struct fnode *dir);             /* 0 or -ENOTEMPTY */
int fat_entry_store(struct fatfs *fs, const struct fnode *fn);      /* fn->de to the disk */
int fat_entry_write(struct fatfs *fs, u64 pos, const struct fat_dirent *de);
int fat_find_label(struct fatfs *fs, struct fnode *root, char *out, size_t size);
/* A fake directory node to walk any directory by its first cluster. */
void fat_node_for_dir(struct fatfs *fs, struct fnode *fn, u32 first);

/* node.c */
extern const struct vnode_ops fat_dir_ops, fat_file_ops;
struct vnode *fat_root(struct fatfs *fs);
extern struct fs_type fat_type;
