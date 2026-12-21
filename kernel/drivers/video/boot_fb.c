/* The mode set by the boot loader (GRUB, UEFI GOP): works on any adapter, but
 * cannot be changed. */
#define LOG_CHANNEL "bootfb"
#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>

#include "video.h"

static const struct fb_ops boot_fb_ops;
static struct fb_device device = {.ops = &boot_fb_ops, .priority = FB_PRIORITY_BOOT};

static int boot_fb_init(void)
{
    const struct boot_framebuffer *b = &boot_fb;
    /* A native driver, once found, drives the same screen. */
    if (!b->valid || fb_primary()) return 0;
    if ((b->bpp != 32 && b->bpp != 24 && b->bpp != 16) || b->width < 320 || b->height < 200 ||
        b->width > 16384 || b->height > 16384 || b->pitch < b->width * (b->bpp / 8) ||
        b->pitch > 1u << 20 || b->red_shift > 24 || b->green_shift > 24 || b->blue_shift > 24) {
        kwarn("unusable frame buffer %ux%u, %u bpp", b->width, b->height, b->bpp);
        return -EINVAL;
    }
    size_t offset = (size_t)(b->phys & (PAGE_SIZE - 1));
    size_t size = (size_t)b->pitch * b->height;
    if (offset) {
        kwarn("frame buffer is not page aligned");
        return -EINVAL;
    }
    device.virt = ioremap(b->phys, size, IOMAP_WC);
    if (!device.virt) return -ENOMEM;
    device.phys = b->phys;
    device.info = (struct fb_info){
        .width = b->width, .height = b->height, .pitch = b->pitch, .bpp = b->bpp,
        .red_shift = b->red_shift, .green_shift = b->green_shift, .blue_shift = b->blue_shift,
        .map_size = size, .virtual_height = b->height,
    };
    strlcpy(device.info.driver, "bootfb", sizeof(device.info.driver));
    return fb_register(&device);
}
INITCALL_DRIVER(boot_fb_init);
