/* A small stand-in for the VFS (paths, vnode cache, the documented locking)
 * and a RAM disk that records writes, for tests of filesystem drivers. */
#pragma once

#include <kernel/blk.h>
#include <kernel/vfs.h>

/* --- hostcmd.c: things that need the C library ------------------------------------ */
int host_command(const char *command);          /* exit status */
void *host_load(const char *path, size_t *size);        /* kmalloc-independent */
int host_save(const char *path, const void *data, size_t size);
const char *host_tmp(const char *name);         /* path below build/host/tmp */
void host_unload(void *data);

/* --- Disk ----------------------------------------------------------------------------- */
struct disk_event { u32 lba, count; u8 *data; };        /* count 0 = flush */
struct disk {
    struct block_device bd;
    u8 *data;
    size_t size;
    bool recording;
    struct disk_event *events;
    u32 event_count, event_capacity;
    u32 fail_after;             /* n > 0: the n-th write from now and all later ones fail */
    bool failing;
    u64 bad_lba;                /* reads of this sector fail; UINT64_MAX = none */
};
struct disk *disk_open(int slot, const void *image, size_t size);       /* copies */
void disk_record(struct disk *d);               /* start, forgetting older events */
void disk_reset_events(struct disk *d);

/* --- Filesystem by path ----------------------------------------------------------------- */
extern u32 live_vnodes;
struct mount *t_mount(struct fs_type *type, struct disk *d, u32 flags, int *error);
int t_umount(struct mount *mnt);
int t_lookup(struct mount *mnt, const char *path, struct vnode **out);
int t_create(struct mount *mnt, const char *path, u32 mode);
int t_mkdir(struct mount *mnt, const char *path, u32 mode);
int t_symlink(struct mount *mnt, const char *path, const char *target);
int t_link(struct mount *mnt, const char *from, const char *to);
int t_unlink(struct mount *mnt, const char *path);
int t_rmdir(struct mount *mnt, const char *path);
int t_rename(struct mount *mnt, const char *from, const char *to);
ssize_t t_write(struct mount *mnt, const char *path, const void *buf, size_t n, u64 pos);
ssize_t t_read(struct mount *mnt, const char *path, void *buf, size_t n, u64 pos);
int t_truncate(struct mount *mnt, const char *path, u64 size);
int t_fsync(struct mount *mnt, const char *path);
/* Number of entries, calling fn for each; restarts readdir every `batch`
 * entries like getdents() does. */
typedef void (*t_entry_fn)(void *ctx, const char *name, u8 type);
int t_list(struct mount *mnt, const char *path, u32 batch, t_entry_fn fn, void *ctx);
/* Visit everything and read all contents; returns the number of objects or the
 * first error (EUCLEAN and EIO are counted in *damaged instead if given). */
int t_walk(struct mount *mnt, const char *path, u32 *damaged);

u32 t_random(void);
extern u32 t_seed;
