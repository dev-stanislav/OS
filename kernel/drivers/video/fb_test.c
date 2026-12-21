/* /dev/fb0 as a program uses it, on the display of the machine. */
#include <kernel/arch.h>
#include <kernel/dev.h>
#include <kernel/ktest.h>
#include <kernel/mm.h>
#include <kernel/process.h>
#include <kernel/string.h>
#include <kernel/vm.h>

#include "video.h"

#define SCRATCH ((vaddr_t)0x10000000)

struct client {
    struct vmspace *vm;
    struct file *f;
};
/* ioctl() takes user pointers, so the test borrows an address space. */
static bool client_open(struct client *c)
{
    vaddr_t addr = SCRATCH;
    c->vm = vmspace_create();
    if (IS_ERR(c->vm)) return false;
    kernel_process.vm = c->vm;
    vm_activate(c->vm);
    c->f = file_alloc(&fb_file_ops, NULL, O_RDWR);
    return !IS_ERR(c->f) && !fb_file_ops.open(NULL, c->f) &&
           !vm_map_anon(c->vm, &addr, PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED);
}
static void client_close(struct client *c)
{
    file_put(c->f);
    kernel_process.vm = NULL;
    vm_activate(NULL);
    vmspace_put(c->vm);
}
/* One ioctl with a structure passed in and out through user memory. */
static long call(struct client *c, u32 cmd, void *data, size_t size)
{
    if (copy_to_user((void *)SCRATCH, data, size)) return -EFAULT;
    long result = c->f->ops->ioctl(c->f, cmd, SCRATCH);
    if (copy_from_user(data, (void *)SCRATCH, size)) return -EFAULT;
    return result;
}
static long set_mode(struct client *c, u32 width, u32 height)
{
    struct fb_mode mode = {width, height, 32, 0};
    return call(c, FBIO_SETMODE, &mode, sizeof(mode));
}

KTEST(fb_program_owns_the_display)
{
    struct fb_device *fb = fb_primary();
    if (!fb) return;                            /* text mode only */
    struct client c, other;
    struct fb_info before, info;
    KEXPECT(client_open(&c));
    KEXPECT_EQ(call(&c, FBIO_GETINFO, &before, sizeof(before)), 0);
    KEXPECT(before.width >= 320 && before.pitch >= before.width * before.bpp / 8);
    KEXPECT(before.map_size >= (u64)before.pitch * before.height);
    KEXPECT_EQ(c.f->ops->ioctl(c.f, FBIO_ACQUIRE, 0), 0);
    KEXPECT(console_is_suspended());
    KEXPECT_EQ(c.f->ops->ioctl(c.f, FBIO_GETINFO, 0), -EFAULT);
    KEXPECT_EQ(c.f->ops->ioctl(c.f, 0x4699, 0), -ENOTTY);

    /* Nobody else may touch the display meanwhile. */
    other.f = file_alloc(&fb_file_ops, NULL, O_RDWR);
    KEXPECT(!IS_ERR(other.f) && !fb_file_ops.open(NULL, other.f));
    KEXPECT_EQ(other.f->ops->ioctl(other.f, FBIO_ACQUIRE, 0), -EBUSY);
    file_put(other.f);
    KEXPECT(console_is_suspended());

    if (before.flags & FB_FLAG_MODESET) {
        KEXPECT_EQ(set_mode(&c, 1024, 768), 0);
        KEXPECT_EQ(call(&c, FBIO_GETINFO, &info, sizeof(info)), 0);
        KEXPECT(info.width == 1024 && info.height == 768);
        KEXPECT(set_mode(&c, 0, 0) < 0 && set_mode(&c, 100000, 100000) < 0);
        KEXPECT_EQ(call(&c, FBIO_GETINFO, &info, sizeof(info)), 0);
        KEXPECT(info.width == 1024 && info.height == 768);
    }
    for (u32 i = 0;; i++) {
        struct fb_mode mode = {.refresh = i};
        long error = call(&c, FBIO_GETMODE, &mode, sizeof(mode));
        if (error) {
            KEXPECT_EQ(error, -ENOENT);
            KEXPECT(i > 0);
            break;
        }
        KEXPECT(mode.width >= 320 && mode.height >= 200 && i < 100);
    }

    /* What a program draws through its mapping is what the device shows. */
    vaddr_t map = 0;
    size_t length = ALIGN_UP((size_t)fb->info.pitch * fb->info.height, PAGE_SIZE);
    KEXPECT_EQ(fb_file_ops.mmap(c.f, c.vm, &map, length, PROT_READ | PROT_WRITE, MAP_SHARED, 0), 0);
    u32 color = 0x00336699, last = (fb->info.height - 1) * fb->info.pitch;
    KEXPECT_EQ(copy_to_user((void *)map, &color, 4), 0);
    KEXPECT_EQ(copy_to_user((void *)(map + last), &color, 4), 0);
    KEXPECT_EQ(*(volatile u32 *)fb->virt, color);
    KEXPECT_EQ(*(volatile u32 *)((u8 *)fb->virt + last), color);
    struct fb_rect rect = {0, 0, fb->info.width, fb->info.height};
    KEXPECT_EQ(call(&c, FBIO_FLUSH, &rect, sizeof(rect)), 0);
    map = 0;
    KEXPECT(fb_file_ops.mmap(c.f, c.vm, &map, PAGE_SIZE, PROT_READ, MAP_SHARED,
                             ALIGN_UP(fb->info.map_size, PAGE_SIZE)) < 0);

    if (before.flags & FB_FLAG_MODESET) KEXPECT_EQ(set_mode(&c, before.width, before.height), 0);
    client_close(&c);                           /* gives the display back */
    KEXPECT(!console_is_suspended());
}
