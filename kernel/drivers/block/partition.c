/* Partition tables: MBR with logical partitions, GPT with its backup. */
#define LOG_CHANNEL "blk"
#include "blk_internal.h"

#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>

struct mbr_entry {
    u8 status, chs_first[3], type, chs_last[3];
    u32 start, sectors;
} __packed;
struct mbr {
    u8 code[446];
    struct mbr_entry entry[4];
    u16 signature;
} __packed;
_Static_assert(sizeof(struct mbr) == 512, "MBR is one sector");

struct gpt_header {
    char signature[8];
    u32 revision, header_size, header_crc, reserved;
    u64 this_lba, other_lba, first_usable, last_usable;
    u8 disk_guid[16];
    u64 entries_lba;
    u32 entry_count, entry_size, entries_crc;
} __packed;
struct gpt_entry {
    u8 type[16], id[16];
    u64 first, last, attributes;
    u16 name[36];
} __packed;
#define GPT_MAX_BYTES (256 * 1024)

struct scan {
    struct block_device *bd;
    struct part_entry *out;
    u32 max, count;
};

static bool is_extended(u8 type) { return type == 0x05 || type == 0x0f || type == 0x85; }

static bool add(struct scan *s, u32 number, u64 start, u64 sectors, u8 type)
{
    if (s->count >= s->max) return false;
    if (!start || !sectors || start >= s->bd->sectors) return false;
    if (sectors > s->bd->sectors - start) {
        kwarn("%s: partition %u reaches past the end of the disk", s->bd->name, number);
        return false;
    }
    s->out[s->count++] = (struct part_entry){number, start, sectors, type};
    return true;
}

/* Extended partition: a linked list of tables, each with one logical partition
 * (relative to that table) and a link (relative to the first table). */
static int scan_logical(struct scan *s, u64 base, u64 length, void *sector)
{
    u64 offset = 0;
    u32 number = 5;
    for (int hops = 0; hops < MAX_PARTITIONS; hops++) {
        const struct mbr *table = sector;
        int error = blk_read(s->bd, base + offset, 1, sector);
        if (error) return error;
        if (table->signature != 0xaa55) return 0;
        const struct mbr_entry *e = &table->entry[0], *link = &table->entry[1];
        if (e->type && !is_extended(e->type) &&
            add(s, number, base + offset + e->start, e->sectors, e->type))
            number++;
        /* Links only ever go forward here; a cycle ends the walk. */
        if (!is_extended(link->type) || link->start <= offset || link->start >= length) return 0;
        offset = link->start;
    }
    return 0;
}

static u8 gpt_type(const u8 *guid)
{
    static const struct { u8 guid[16]; u8 type; } known[] = {
        /* C12A7328-F81F-11D2-BA4B-00A0C93EC93B: EFI system */
        {{0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11, 0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e,
          0xc9, 0x3b}, 0xef},
        /* EBD0A0A2-B9E5-4433-87C0-68B6B72699C7: FAT, exFAT, NTFS */
        {{0xa2, 0xa0, 0xd0, 0xeb, 0xe5, 0xb9, 0x33, 0x44, 0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26,
          0x99, 0xc7}, 0x07},
        /* 0FC63DAF-8483-4772-8E79-3D69D8477DE4: Linux */
        {{0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84, 0x72, 0x47, 0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47,
          0x7d, 0xe4}, 0x83},
        /* 4D4E4653-0002-4D69-6E69-4F5320323032: MNFS 2 */
        {{0x53, 0x46, 0x4e, 0x4d, 0x02, 0x00, 0x69, 0x4d, 0x6e, 0x69, 0x4f, 0x53, 0x20, 0x32,
          0x30, 0x32}, 0x7f},
    };
    for (size_t i = 0; i < ARRAY_SIZE(known); i++)
        if (!memcmp(known[i].guid, guid, 16)) return known[i].type;
    return 0xff;
}

static int scan_gpt(struct scan *s, u64 lba)
{
    static const u8 empty[16];
    u8 *sector = kmalloc(512), *entries = NULL;
    if (!sector) return -ENOMEM;
    struct gpt_header h;
    int error = blk_read(s->bd, lba, 1, sector);
    if (error) goto out;

    error = -EUCLEAN;
    memcpy(&h, sector, sizeof(h));
    if (memcmp(h.signature, "EFI PART", 8) || h.header_size < sizeof(h) || h.header_size > 512)
        goto out;
    memset(sector + offsetof(struct gpt_header, header_crc), 0, 4);
    if (crc32(0, sector, h.header_size) != h.header_crc || h.this_lba != lba) goto out;
    if (h.entry_size < sizeof(struct gpt_entry) || h.entry_size > 4096 || h.entry_size % 8 ||
        !h.entry_count || h.entry_count > GPT_MAX_BYTES / h.entry_size)
        goto out;
    u32 bytes = h.entry_count * h.entry_size, sectors = DIV_ROUND_UP(bytes, 512u);
    entries = kmalloc((size_t)sectors * 512);
    error = entries ? blk_read(s->bd, h.entries_lba, sectors, entries) : -ENOMEM;
    if (error) goto out;
    if (crc32(0, entries, bytes) != h.entries_crc) {
        error = -EUCLEAN;
        goto out;
    }
    s->count = 0;
    for (u32 i = 0; i < h.entry_count; i++) {
        struct gpt_entry e;
        memcpy(&e, entries + i * h.entry_size, sizeof(e));
        if (!memcmp(e.type, empty, 16)) continue;
        if (e.first < h.first_usable || e.last < e.first || e.last > h.last_usable) continue;
        add(s, i + 1, e.first, e.last - e.first + 1, gpt_type(e.type));
    }
out:
    kfree(entries);
    kfree(sector);
    return error;
}

int partition_scan(struct block_device *bd, struct part_entry *out, u32 max)
{
    struct scan s = {.bd = bd, .out = out, .max = max};
    if (bd->sectors < 8) return 0;
    u8 *sector = kmalloc(512);
    if (!sector) return -ENOMEM;
    struct mbr mbr;
    int error = blk_read(bd, 0, 1, sector);
    if (error) goto out;
    memcpy(&mbr, sector, sizeof(mbr));
    if (mbr.signature != 0xaa55) goto out;

    /* The same signature marks the boot sector of an unpartitioned FAT volume,
     * where these bytes are program code: believe only a plausible table. */
    bool gpt = false;
    for (int i = 0; i < 4; i++) {
        const struct mbr_entry *e = &mbr.entry[i];
        if (e->status & 0x7f) goto out;
        if (e->type && (!e->start || e->start >= bd->sectors)) goto out;
        if (e->type == 0xee) gpt = true;
    }
    if (gpt) {
        error = scan_gpt(&s, 1);
        if (error == -EUCLEAN || error == -EIO) {
            kwarn("%s: primary GPT is damaged, using the backup", bd->name);
            error = scan_gpt(&s, bd->sectors - 1);
        }
        goto out;
    }
    for (u32 i = 0; i < 4; i++) {
        const struct mbr_entry *e = &mbr.entry[i];
        if (e->type && !is_extended(e->type)) add(&s, i + 1, e->start, e->sectors, e->type);
    }
    for (u32 i = 0; i < 4 && !error; i++)
        if (is_extended(mbr.entry[i].type))
            error = scan_logical(&s, mbr.entry[i].start, mbr.entry[i].sectors, sector);
out:
    kfree(sector);
    return error ? error : (int)s.count;
}
