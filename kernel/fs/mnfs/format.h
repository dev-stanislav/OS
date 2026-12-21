/* MNFS 2 on-disk structures.  Specification: docs/MNFS.md. */
#pragma once

#include <kernel/types.h>

#define MNFS_MAGIC "MiniFS2\n"
#define MNFS_VERSION 2
#define MNFS_BLOCK 4096u
#define MNFS_GROUP_BLOCKS 32768u
#define MNFS_SUPER_BLOCK 1
#define MNFS_GROUP_TABLE 2
#define MNFS_ROOT_INO 1
#define MNFS_NAME_MAX 255
#define MNFS_MAX_BLOCKS 0xffffffffull   /* of a volume and of a file */
#define MNFS_MAX_SIZE (MNFS_MAX_BLOCKS * MNFS_BLOCK)

#define MNFS_INCOMPAT_JOURNAL 1
#define MNFS_INCOMPAT_HASHED_DIRS 2
#define MNFS_INCOMPAT_KNOWN 3
#define MNFS_STATE_CLEAN 1
#define MNFS_STATE_ERRORS 2

struct mnfs_super {
    char magic[8];
    u32 crc, version;
    u32 compat, incompat, ro_compat;
    u32 block_size;
    u64 total_blocks;
    u32 blocks_per_group, group_count, inodes_per_group, inode_size;
    u64 group_table, journal_start;
    u32 journal_blocks, orphan_blocks;
    u64 orphan_start;
    u8 uuid[16];
    u32 hash_seed[2];
    char label[32];
    u32 state, mount_count;
    s64 created, last_mount, last_check;
    u8 zero[512 - 176];
};
_Static_assert(sizeof(struct mnfs_super) == 512, "superblock layout");

struct mnfs_group {
    u32 crc;
    u32 free_blocks, free_inodes;
    u32 block_bitmap_crc, inode_bitmap_crc;
    u32 directories;
    u64 block_bitmap, inode_bitmap, inode_table;
    u64 zero[2];
};
_Static_assert(sizeof(struct mnfs_group) == 64, "group layout");
#define GROUPS_PER_BLOCK (MNFS_BLOCK / sizeof(struct mnfs_group))

struct mnfs_extent { u32 logical, count; u64 start; };
struct mnfs_index { u32 logical, zero; u64 block; };    /* same size and key */

#define MNFS_INLINE 1                   /* inode flag */
#define MNFS_PAYLOAD 160
#define MNFS_INODE_ENTRIES (MNFS_PAYLOAD / sizeof(struct mnfs_extent))
#define MNFS_MAX_DEPTH 4
struct mnfs_inode {
    u32 crc, generation;
    u32 mode, nlink, uid, gid;
    u32 flags;
    u16 count, depth;
    u64 size, blocks, rdev;
    s64 atime, mtime, ctime, btime;
    u32 entries, zero;
    union {
        u8 data[MNFS_PAYLOAD];
        struct mnfs_extent extents[MNFS_INODE_ENTRIES];
        struct mnfs_index index[MNFS_INODE_ENTRIES];
    };
};
_Static_assert(sizeof(struct mnfs_inode) == 256, "inode layout");
#define INODES_PER_BLOCK (MNFS_BLOCK / sizeof(struct mnfs_inode))

/* First 16 bytes of every self-describing metadata block. */
struct mnfs_header { u32 magic, crc; u64 block; };

#define MNFS_EXTENT_MAGIC 0x54584e4du   /* "MNXT" */
#define MNFS_NODE_ENTRIES 254
struct mnfs_node {
    struct mnfs_header h;
    u32 ino;
    u16 count, level;
    u64 zero;
    union {
        struct mnfs_extent extents[MNFS_NODE_ENTRIES];
        struct mnfs_index index[MNFS_NODE_ENTRIES];
    };
};
_Static_assert(sizeof(struct mnfs_node) == MNFS_BLOCK, "extent node layout");

#define MNFS_DIR_MAGIC 0x52444e4du      /* "MNDR" */
#define MNFS_DIR_ENTRIES 508
#define MNFS_DIR_LEVELS 4
struct mnfs_dir_index { u32 hash, block; };
struct mnfs_dir_block {
    struct mnfs_header h;
    u32 ino;
    u16 level, count, used;
    u8 zero[6];
    union {
        struct mnfs_dir_index index[MNFS_DIR_ENTRIES];
        u8 records[MNFS_BLOCK - 32];
    };
};
_Static_assert(sizeof(struct mnfs_dir_block) == MNFS_BLOCK, "directory layout");
struct mnfs_dirent {                    /* variable length, 4-byte aligned */
    u32 hash, ino;
    u8 len, type;
    char name[2];
};
#define DIRENT_SIZE(len) (((u32)(len) + 10 + 3) & ~3u)

#define MNFS_ORPHAN_MAGIC 0x524f4e4du   /* "MNOR" */
#define MNFS_ORPHANS 1020
struct mnfs_orphans { struct mnfs_header h; u32 ino[MNFS_ORPHANS]; };
_Static_assert(sizeof(struct mnfs_orphans) == MNFS_BLOCK, "orphan layout");

#define MNFS_JHEADER_MAGIC 0x484a4e4du  /* "MNJH" */
#define MNFS_JDESC_MAGIC 0x444a4e4du    /* "MNJD" */
#define MNFS_JCOMMIT_MAGIC 0x434a4e4du  /* "MNJC" */
#define MNFS_JTAGS 508
struct mnfs_jheader { u32 magic, crc; u64 seq; u32 blocks; u8 zero[44]; };
struct mnfs_jdesc { u32 magic, crc; u64 seq; u32 count, revokes; u64 zero; u64 tags[MNFS_JTAGS]; };
struct mnfs_jcommit { u32 magic, crc; u64 seq; u32 blocks, data_crc; s64 time; u8 zero[32]; };
_Static_assert(sizeof(struct mnfs_jheader) == 64 && sizeof(struct mnfs_jcommit) == 64 &&
               sizeof(struct mnfs_jdesc) == MNFS_BLOCK, "journal layout");
