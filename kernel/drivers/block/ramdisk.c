/* RAM disk over memory that already exists (init ramdisk images, tests). */
#define LOG_CHANNEL "ramdisk"
#include "blk_internal.h"

#include <kernel/mm.h>
#include <kernel/string.h>

static int ram_read(struct block_device *bd, u64 lba, u32 count, void *buf)
{
    memcpy(buf, (u8 *)bd->priv + (lba << SECTOR_SHIFT), (size_t)count << SECTOR_SHIFT);
    return 0;
}
static int ram_write(struct block_device *bd, u64 lba, u32 count, const void *buf)
{
    memcpy((u8 *)bd->priv + (lba << SECTOR_SHIFT), buf, (size_t)count << SECTOR_SHIFT);
    return 0;
}
static const struct block_ops ram_ops = {.read = ram_read, .write = ram_write};

struct block_device *ramdisk_create(void *data, size_t size, bool readonly)
{
    static u32 next_number;
    if (!data || size < BLOCK_SIZE) return ERR_PTR(-EINVAL);
    struct block_device *bd = kzalloc(sizeof(*bd));
    if (!bd) return ERR_PTR(-ENOMEM);
    snprintf(bd->name, sizeof(bd->name), "ram%u", next_number);
    strlcpy(bd->model, "RAM disk", sizeof(bd->model));
    bd->driver = "ramdisk";
    bd->sector_size = 512;
    bd->sectors = size >> SECTOR_SHIFT;
    bd->flags = readonly ? BLK_READONLY : 0;
    bd->ops = &ram_ops;
    bd->priv = data;
    int error = blk_register(bd);
    if (error) {
        kfree(bd);
        return ERR_PTR(error);
    }
    next_number++;
    return bd;
}
