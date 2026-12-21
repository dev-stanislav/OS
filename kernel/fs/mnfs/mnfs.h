/* MNFS 2 driver internals.
 *
 * Every change is an *operation* that runs under fs->lock:
 *
 *     do {
 *         error = op_begin(fs, vn, dir, NULL);
 *         if (!error) error = change_something(fs, ...);
 *     } while (op_end(fs, &error));
 *
 * An operation gets writable metadata buffers from op_read()/op_new()/
 * op_write(); they join the running transaction and need no brelse().  When it
 * fails, op_end() restores the buffers and inodes to their previous contents,
 * so code inside an operation simply returns the error.  When it fails for
 * lack of space that a commit would release, op_end() commits and asks for
 * another attempt.
 *
 * Reading needs no fs->lock: the VFS lock of the vnode keeps its inode, extent
 * tree and directory blocks stable. */
#pragma once

#include <kernel/blk.h>
#include <kernel/vfs.h>
#include "format.h"

#define OP_MAX_BUFS 96                  /* metadata blocks one operation may change */
#define OP_MAX_VNODES 4

enum meta_kind { META_INODES, META_GROUPS, META_BLOCK_BITMAP, META_INODE_BITMAP,
                 META_EXTENTS, META_DIR, META_ORPHANS };

struct mnode {                          /* vnode->priv */
    struct mnfs_inode di;               /* current contents of the disk inode */
    u64 tid;                            /* last transaction that changed it */
    s32 orphan_slot;                    /* -1 = not in the orphan table */
    u32 next_read;                      /* sequential access detection */
};
static inline struct mnode *mnode(const struct vnode *vn) { return vn->priv; }

struct group_info {                     /* cached from the group table */
    u32 free_blocks, free_inodes, directories;
};

struct run { u64 start; u32 count; bool meta; };
struct run_list { struct run *v; u32 count, capacity; };

struct txbuf {                          /* buf->owner while in a transaction */
    struct buf *b;
    struct list_node node;
    enum meta_kind kind;
    u64 op;                             /* last operation that saved its contents */
};

struct mnfs {
    struct mount *mnt;
    struct block_device *bd;
    struct mnfs_super sb;
    u32 seed;                           /* of all metadata checksums */
    struct group_info *groups;
    u64 free_blocks, free_inodes;
    u64 next_alloc;                     /* where the last file data went */
    bool readonly;
    bool failed;                        /* journal unusable: nothing more is written */
    u32 complaints;
    struct mutex lock;

    /* Journal: the running transaction. */
    u64 tid;                            /* its sequence number */
    u32 log_pos;                        /* next free block of the log */
    list_t tx_bufs;
    u32 tx_count, tx_limit;
    u64 tx_started;
    struct run_list data;               /* file blocks to write before the commit */
    struct run_list freed;              /* blocks to release at commit */
    u64 freed_blocks;
    u32 revokes;                        /* metadata blocks in `freed` */
    u8 *staging;
    u32 staging_blocks;

    /* The operation in progress. */
    u64 op;
    struct { struct buf *b; u8 *copy; bool joined; } undo[OP_MAX_BUFS];
    u32 undo_count;
    struct { struct vnode *vn; struct mnode node; } saved[OP_MAX_VNODES];
    u32 saved_count;
    u32 saved_freed, saved_revokes, saved_freed_last;
    u64 saved_freed_blocks;
    u8 *spare[8];                       /* undo pages kept for reuse */
    u32 spare_count;

    struct waitq wake;                  /* the commit thread */
    bool stop, stopped;
};
static inline struct mnfs *mnfs_of(const struct vnode *vn) { return vn->mnt->priv; }

/* super.c */
void mnfs_complain(struct mnfs *fs, const char *fmt, ...) __printf(2, 3);
static inline u64 group_start(u32 g) { return (u64)g * MNFS_GROUP_BLOCKS; }
u64 group_end(const struct mnfs *fs, u32 g);
u64 group_bitmap(const struct mnfs *fs, u32 g);
u64 group_data(const struct mnfs *fs, u32 g);   /* first block that can be allocated */
void group_reload(struct mnfs *fs, u64 table_block, const struct buf *b);
u32 mnfs_node_crc(const struct mnfs *fs, void *block);
u32 mnfs_group_crc(const struct mnfs *fs, u32 g, struct mnfs_group *gd);
/* Reads and validates; the caller releases the buffer. */
struct buf *meta_read(struct mnfs *fs, u64 block, enum meta_kind kind, u32 owner);

/* journal.c */
int journal_load(struct mnfs *fs);      /* replay; sets tid and log_pos */
int journal_commit(struct mnfs *fs);    /* fs->lock held */
int journal_checkpoint(struct mnfs *fs);        /* after a commit */
void journal_discard(struct mnfs *fs);  /* give up the running transaction */
int run_add(struct run_list *list, u64 start, u32 count, bool meta);
int op_begin(struct mnfs *fs, struct vnode *a, struct vnode *b, struct vnode *c, struct vnode *d);
void op_track(struct mnfs *fs, struct vnode *vn);        /* one more vnode to restore */
bool op_end(struct mnfs *fs, int *error);
struct buf *op_read(struct mnfs *fs, u64 block, enum meta_kind kind, u32 owner);
struct buf *op_new(struct mnfs *fs, u64 block, enum meta_kind kind);    /* zeroed */
int op_write(struct mnfs *fs, struct buf *b, enum meta_kind kind);      /* before modifying */
void tx_forget(struct mnfs *fs, struct buf *b);
void op_data(struct mnfs *fs, struct buf *b);   /* file contents: order before commit */

/* alloc.c */
int blocks_alloc(struct mnfs *fs, u64 goal, u32 want, u64 *start, u32 *got);
int blocks_free(struct mnfs *fs, u64 start, u32 count, bool meta);
void blocks_release_freed(struct mnfs *fs);     /* commit time */
int inode_alloc(struct mnfs *fs, u32 parent, bool dir, u32 *ino);
int inode_free(struct mnfs *fs, u32 ino, bool dir);

/* inode.c */
struct vnode *mnfs_iget(struct mnfs *fs, u32 ino);      /* or ERR_PTR */
int inode_check_free(struct mnfs *fs, u32 ino);
int inode_store(struct mnfs *fs, struct vnode *vn);     /* mnode -> buffer, vnode */
void inode_mirror(struct vnode *vn);                    /* mnode -> vnode */
void inode_init_vnode(struct vnode *vn);                /* operations by type */
int orphan_add(struct mnfs *fs, struct vnode *vn);
int orphan_remove(struct mnfs *fs, struct vnode *vn);
int orphan_process(struct mnfs *fs);                    /* at mount */
int inode_trim(struct mnfs *fs, struct vnode *vn);      /* free blocks after size */
void mnfs_evict(struct vnode *vn);
int mnfs_setattr(struct vnode *vn, const struct vattr *attr);
int mnfs_fsync(struct vnode *vn);

/* extent.c */
/* The mapping of a logical block: start = 0 for a hole of (at least) count. */
int extent_find(struct mnfs *fs, struct vnode *vn, u32 logical, struct mnfs_extent *out);
int extent_insert(struct mnfs *fs, struct vnode *vn, const struct mnfs_extent *ext);
int extent_cut(struct mnfs *fs, struct vnode *vn, u32 from, bool *more);
/* Checks the entries of an inode or node; `end` = first logical block after. */
bool extents_valid(const struct mnfs *fs, const struct mnfs_extent *e, u32 count, bool leaf);

/* file.c */
ssize_t mnfs_read(struct vnode *vn, void *buf, size_t n, u64 pos);
ssize_t mnfs_write(struct vnode *vn, const void *buf, size_t n, u64 pos);
int mnfs_truncate(struct vnode *vn, u64 size);
ssize_t mnfs_readlink(struct vnode *vn, char *buf, size_t size);
int file_write_op(struct mnfs *fs, struct vnode *vn, const void *buf, size_t n, u64 pos,
                  size_t *done);

/* dir.c */
u32 mnfs_hash(const struct mnfs *fs, const char *name, size_t len);
bool dir_block_valid(const struct mnfs_dir_block *d);
int dir_find(struct mnfs *fs, struct vnode *dir, const char *name, size_t len, u32 *ino, u8 *type);
int dir_create(struct mnfs *fs, struct vnode *dir);     /* first, empty block */
int dir_insert(struct mnfs *fs, struct vnode *dir, const char *name, size_t len, u32 ino, u8 type);
int dir_replace(struct mnfs *fs, struct vnode *dir, const char *name, size_t len, u32 old,
                u32 ino, u8 type);
int dir_delete(struct mnfs *fs, struct vnode *dir, const char *name, size_t len, u32 ino);
int mnfs_readdir(struct vnode *dir, u64 cookie, dir_emit_t emit, void *ctx);

/* namei.c */
extern const struct vnode_ops mnfs_dir_ops, mnfs_file_ops, mnfs_symlink_ops, mnfs_special_ops;
extern struct fs_type mnfs_type;
