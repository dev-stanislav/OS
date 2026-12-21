/* Directory entries. */
#define LOG_CHANNEL "fat"
#include "fat.h"

#include <kernel/string.h>

#define FREE_MARK 0xe5
#define UNITS 13                        /* of a long name in one entry */

void fat_node_for_dir(struct fatfs *fs, struct fnode *fn, u32 first)
{
    memset(fn, 0, sizeof(*fn));
    fn->root = first == fs->root_cluster;
    fn->first = first;
    fat_node_forget_chain(fn);
}

/* Entry `index` in its buffer; 0 = behind the last cluster. */
static int entry_at(struct fatfs *fs, struct fnode *dir, u32 index, struct buf **b,
                    struct fat_dirent **de, u64 *pos)
{
    if (!fs->wide && dir->root) {
        if (index >= fs->root_entries) return 0;
        *pos = fs->root_start + index * 32ull;
    } else {
        u32 cluster, per_cluster = fs->cluster_size / 32;
        if (index >= FAT_DIR_MAX) return 0;
        int error = fat_node_cluster(fs, dir, index / per_cluster, &cluster);
        if (error || !cluster) return error;
        *pos = cluster_pos(fs, cluster) + index % per_cluster * 32;
    }
    *b = bread(fs->bd, *pos / BLOCK_SIZE);
    if (IS_ERR(*b)) return (int)PTR_ERR(*b);
    *de = (struct fat_dirent *)((*b)->data + *pos % BLOCK_SIZE);
    return 1;
}

/* --- Reading ------------------------------------------------------------------------------ */
struct long_name {
    u16 units[20 * UNITS];
    u32 slot;
    u8 expect, checksum;                /* expect: number of the next part, 0 = complete */
    bool any;
};
/* Positions of the characters in a long name entry. */
static const u8 unit_at[UNITS] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};

static void add_part(struct long_name *l, const u8 *raw, u32 index)
{
    u8 number = raw[0] & 0x3f;
    if (raw[0] & 0x40) {
        l->any = number >= 1 && number <= 20;
        l->slot = index;
        l->expect = number;
        l->checksum = raw[13];
        memset(l->units, 0, sizeof(l->units));
    }
    if (!l->any || !number || number != l->expect || raw[13] != l->checksum) {
        l->any = false;
        return;
    }
    l->expect--;
    for (u32 i = 0; i < UNITS; i++)
        memcpy(&l->units[(number - 1) * UNITS + i], raw + unit_at[i], 2);
}
static bool finish_name(const struct long_name *l, struct found *out)
{
    u32 units = 0;
    if (!l->any || l->expect || l->checksum != fat_checksum(out->de.name)) return false;
    while (units < ARRAY_SIZE(l->units) && l->units[units]) units++;
    out->len = fat_utf16_to_utf8(l->units, units, out->name, sizeof(out->name));
    return out->len != 0;
}

int fat_dir_next(struct fatfs *fs, struct fnode *dir, u32 *index, struct found *out)
{
    struct long_name l;
    l.any = false;
    l.slot = 0;
    for (;; ++*index) {
        struct buf *b;
        struct fat_dirent *de;
        int result = entry_at(fs, dir, *index, &b, &de, &out->pos);
        if (result <= 0) return result;
        memcpy(&out->de, de, sizeof(*de));
        brelse(b);
        de = &out->de;
        if (!de->name[0]) return 0;
        if (de->name[0] == FREE_MARK) {
            l.any = false;
        } else if ((de->attr & 0x3f) == FAT_ATTR_LONG) {
            add_part(&l, (const u8 *)de, *index);
        } else if ((de->attr & FAT_ATTR_VOLUME) ||
                   (de->name[0] == '.' && (de->attr & FAT_ATTR_DIR))) {
            l.any = false;              /* the label, "." and ".." */
        } else {
            out->index = *index;
            out->slot = l.slot;
            if (!finish_name(&l, out)) {
                out->slot = *index;
                out->len = fat_short_to_utf8(de, out->name, sizeof(out->name));
            }
            ++*index;
            return 1;
        }
    }
}
int fat_dir_find(struct fatfs *fs, struct fnode *dir, const char *name, size_t len, struct found *out)
{
    u32 index = 0;
    int result;
    while ((result = fat_dir_next(fs, dir, &index, out)) == 1)
        if (out->len == len && !memcmp(out->name, name, len)) return 0;
    return result ? result : -ENOENT;
}
int fat_dir_empty(struct fatfs *fs, struct fnode *dir)
{
    struct found f;
    u32 index = 0;
    int result = fat_dir_next(fs, dir, &index, &f);
    return result == 1 ? -ENOTEMPTY : result;
}
int fat_find_label(struct fatfs *fs, struct fnode *root, char *out, size_t size)
{
    char text[40];
    for (u32 index = 0;; index++) {
        struct buf *b;
        struct fat_dirent *de, copy;
        u64 pos;
        int result = entry_at(fs, root, index, &b, &de, &pos);
        if (result <= 0) return result;
        memcpy(&copy, de, sizeof(copy));
        brelse(b);
        if (!copy.name[0]) return 0;
        if (copy.name[0] == FREE_MARK || (copy.attr & (FAT_ATTR_VOLUME | FAT_ATTR_DIR)) !=
            FAT_ATTR_VOLUME || (copy.attr & 0x3f) == FAT_ATTR_LONG)
            continue;
        fat_label_to_utf8(copy.name, text);
        strlcpy(out, text, size);
        return 1;
    }
}

/* --- Changing --------------------------------------------------------------------------------- */
int fat_entry_write(struct fatfs *fs, u64 pos, const struct fat_dirent *de)
{
    ssize_t n = blk_pwrite(fs->bd, de, sizeof(*de), pos);
    return n == sizeof(*de) ? 0 : n < 0 ? (int)n : -EIO;
}
int fat_entry_store(struct fatfs *fs, const struct fnode *fn)
{
    return fn->root || fn->deleted ? 0 : fat_entry_write(fs, fn->pos, &fn->de);
}
int fat_dir_erase(struct fatfs *fs, struct fnode *dir, u32 slot, u32 slots)
{
    /* The 8.3 entry goes first: without it the long name means nothing. */
    for (u32 i = slots; i-- > 0;) {
        struct buf *b;
        struct fat_dirent *de;
        u64 pos;
        int result = entry_at(fs, dir, slot + i, &b, &de, &pos);
        if (result <= 0) return result ? result : -EUCLEAN;
        de->name[0] = FREE_MARK;
        bdirty(b);
        brelse(b);
    }
    return 0;
}

/* The number in "LONGFI~2TXT", or 0. */
static u32 alias_number(const u8 *name)
{
    u32 at = 8, value = 0, digit = 1;
    while (at && name[at - 1] == ' ') at--;
    for (; at && name[at - 1] >= '0' && name[at - 1] <= '9'; at--, digit *= 10)
        value += (name[at - 1] - '0') * digit;
    return at && name[at - 1] == '~' ? value : 0;
}
/* Look for names that differ only by case, and for "~n" numbers in use. */
static int check_names(struct fatfs *fs, struct fnode *dir, const char *name, size_t len,
                       u64 except, const u8 *basis, bool *basis_used, u32 *numbers)
{
    struct found f;
    u32 index = 0;
    int result;
    while ((result = fat_dir_next(fs, dir, &index, &f)) == 1) {
        if (f.pos != except) {
            if (!memcmp(f.de.name, basis, 11)) *basis_used = true;
            if (fat_same_name(f.name, f.len, name, len)) return -EEXIST;
            char alias[40];
            u32 n = fat_short_to_utf8(&f.de, alias, sizeof(alias));
            if (fat_same_name(alias, n, name, len)) return -EEXIST;
        }
        u32 n = alias_number(f.de.name);
        if (n && n < 100) {
            u8 numbered[11];
            memcpy(numbered, basis, 11);
            fat_number_name(numbered, n);
            if (!memcmp(numbered, f.de.name, 11)) numbers[n / 32] |= BIT(n % 32);
        }
    }
    return result;
}
static int choose_short(struct fatfs *fs, struct fnode *dir, const char *name, size_t len,
                        u64 except, u8 *out, bool *plain)
{
    u8 basis[11];
    *plain = fat_plain_short(name, len, out);
    if (*plain) memcpy(basis, out, 11);
    else fat_short_basis(name, len, basis);
    u32 salt = fat_checksum((const u8 *)basis);
    for (size_t i = 0; i < len; i++) salt = salt * 31 + (u8)name[i];
    for (u32 round = 0; round < 64; round++) {
        u32 numbers[4] = {1, 0, 0, 0};
        bool used = false;
        int error = check_names(fs, dir, name, len, except, basis, &used, numbers);
        if (error) return error;
        if (*plain) return used ? -EEXIST : 0;
        for (u32 n = 1; n < 100; n++) {
            if (numbers[n / 32] & BIT(n % 32)) continue;
            memcpy(out, basis, 11);
            fat_number_name(out, n);
            return 0;
        }
        /* Many similar names: "LONGFI" becomes "LO3FA2" like on Windows. */
        char hex[8];
        salt = salt * 1103515245u + 12345u;
        snprintf(hex, sizeof(hex), "%04X", salt >> 16);
        u32 at = basis[1] == ' ' ? 1 : 2;
        memcpy(basis + at, hex, 4);
        memset(basis + at + 4, ' ', 4 - at);
    }
    return -ENOSPC;
}

/* `want` free entries in a row; the directory grows if necessary. */
static int find_slots(struct fatfs *fs, struct fnode *dir, u32 want, u32 *slot)
{
    u32 run = 0, index = 0;
    bool end = false;
    while (run < want) {
        struct buf *b;
        struct fat_dirent *de;
        u64 pos;
        if (index >= FAT_DIR_MAX) return -ENOSPC;
        int result = entry_at(fs, dir, index, &b, &de, &pos);
        if (result < 0) return result;
        if (!result) {
            u32 cluster;
            result = fat_node_extend(fs, dir, index / (fs->cluster_size / 32), true, &cluster);
            if (result) return result;
            end = true;                 /* new clusters are empty */
            continue;
        }
        if (!de->name[0]) end = true;
        run = end || de->name[0] == FREE_MARK ? run + 1 : 0;
        brelse(b);
        index++;
    }
    *slot = index - want;
    /* What follows the end mark may be garbage: move the mark first. */
    if (end) {
        struct buf *b;
        struct fat_dirent *de;
        u64 pos;
        int result = entry_at(fs, dir, index, &b, &de, &pos);
        if (result < 0) return result;
        if (result) {
            if (de->name[0]) {
                de->name[0] = 0;
                bdirty(b);
            }
            brelse(b);
        }
    }
    return 0;
}

int fat_dir_add(struct fatfs *fs, struct fnode *dir, const char *name, size_t len, u64 except,
            const struct fat_dirent *template, struct found *out)
{
    u16 units[20 * UNITS];
    bool plain;
    if (!fat_name_allowed(name, len)) return -EINVAL;
    memset(units, 0xff, sizeof(units));
    int count = fat_utf8_to_utf16(name, len, units);
    if (count < 0) return count;
    if ((u32)count < ARRAY_SIZE(units)) units[count] = 0;
    out->de = *template;
    int error = choose_short(fs, dir, name, len, except, out->de.name, &plain);
    if (error) return error;
    out->de.lcase = 0;
    u32 parts = plain ? 0 : DIV_ROUND_UP((u32)count, UNITS);
    error = find_slots(fs, dir, parts + 1, &out->slot);
    if (error) return error;
    out->index = out->slot + parts;
    out->len = (u32)len;
    memcpy(out->name, name, len);
    out->name[len] = 0;

    u8 checksum = fat_checksum(out->de.name);
    for (u32 i = 0; i <= parts; i++) {
        struct buf *b;
        struct fat_dirent *de;
        u8 raw[32] = {0};
        int result = entry_at(fs, dir, out->slot + i, &b, &de, &out->pos);
        if (result <= 0) {
            error = result ? result : -EUCLEAN;
            if (i) fat_dir_erase(fs, dir, out->slot, i);
            return error;
        }
        if (i == parts) {
            memcpy(raw, &out->de, 32);
        } else {
            u32 number = parts - i;
            raw[0] = (u8)(number | (i ? 0 : 0x40));
            raw[11] = FAT_ATTR_LONG;
            raw[13] = checksum;
            for (u32 k = 0; k < UNITS; k++)
                memcpy(raw + unit_at[k], &units[(number - 1) * UNITS + k], 2);
        }
        memcpy(de, raw, 32);
        bdirty(b);
        brelse(b);
    }
    return 0;
}
