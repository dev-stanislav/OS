/* Checks that need no volume; tests/host/mnfs exercises the whole driver. */
#include "mnfs.h"

#include <kernel/ktest.h>
#include <kernel/mm.h>
#include <kernel/string.h>

/* The values come from the independent implementation in tools/mnfs.py. */
KTEST(mnfs_name_hash)
{
    static const struct { const char *name; u32 hash; } expected[] = {
        {"", 0x5814c896},
        {"a", 0xfb64f026},
        {"kernel", 0x2cd63acc},
        {"\320\277\321\200\320\270\320\262\321\226\321\202.txt", 0xeb3112e5},
    };
    struct mnfs *fs = kzalloc(sizeof(*fs));
    KEXPECT(fs);
    fs->sb.hash_seed[0] = 0x03020100;
    fs->sb.hash_seed[1] = 0x07060504;
    u32 wrong = 0;
    for (size_t i = 0; i < ARRAY_SIZE(expected); i++)
        wrong += mnfs_hash(fs, expected[i].name, strlen(expected[i].name)) != expected[i].hash;
    kfree(fs);
    KEXPECT_EQ(wrong, 0);
}

static void put_name(struct mnfs_dir_block *d, u32 hash, const char *name)
{
    struct mnfs_dirent *e = (struct mnfs_dirent *)((u8 *)d + d->used);
    e->hash = hash;
    e->ino = 12;
    e->type = 1;
    e->len = (u8)strlen(name);
    memcpy(e->name, name, e->len);
    d->used = (u16)(d->used + DIRENT_SIZE(e->len));
    d->count++;
}
/* Bit 0: the good block was accepted, higher bits: a bad one was. */
static u32 judge_directory(struct mnfs_dir_block *d)
{
    d->used = 32;
    put_name(d, 5, "one");
    put_name(d, 7, "two");
    put_name(d, 7, "three");
    u32 result = dir_block_valid(d);
    struct mnfs_dirent *first = (struct mnfs_dirent *)d->records;
    first->hash = 9;                    /* not sorted */
    result |= dir_block_valid(d) ? 2 : 0;
    first->hash = 5;
    first->len = 0;                     /* empty name */
    result |= dir_block_valid(d) ? 4 : 0;
    first->len = 255;                   /* overlaps the next */
    result |= dir_block_valid(d) ? 8 : 0;
    first->len = 3;
    first->name[1] = '/';
    result |= dir_block_valid(d) ? 16 : 0;
    first->name[1] = 'n';
    d->used = MNFS_BLOCK + 4;
    result |= dir_block_valid(d) ? 32 : 0;
    d->used = 33;
    result |= dir_block_valid(d) ? 64 : 0;
    return result;
}
KTEST(mnfs_directory_checks)
{
    struct mnfs_dir_block *d = kzalloc(sizeof(*d));
    KEXPECT(d);
    u32 result = judge_directory(d);
    kfree(d);
    KEXPECT_EQ(result, 1);
}
