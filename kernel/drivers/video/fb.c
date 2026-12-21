/* Frame buffer core: selects the display and implements /dev/fb0. */
#define LOG_CHANNEL "fb"
#include <kernel/dev.h>
#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/vfs.h>
#include <kernel/vm.h>

#include "video.h"

static struct fb_device *primary;
static struct file *owner;              /* holds FBIO_ACQUIRE */
static struct mutex lock = MUTEX_INIT(lock);    /* mode, pan and ownership */

struct fb_device *fb_primary(void) { return primary; }

/* --- Modes ------------------------------------------------------------------ */
void fb_preferred_mode(u32 *width, u32 *height)
{
    char text[32], *x;
    *width = 1280, *height = 800;
    if (!cmdline_value("video", text, sizeof(text)) || !(x = strchr(text, 'x'))) return;
    *x = 0;
    u32 w, h;
    if (kstrtou32(text, 10, &w) || kstrtou32(x + 1, 10, &h) || w < 640 || h < 480 ||
        w > 8192 || h > 8192 || w % 8) {
        kwarn("ignoring video=%sx%s", text, x + 1);
        return;
    }
    *width = w, *height = h;
}
bool fb_standard_mode(u32 index, u32 max_width, u32 max_height, u64 max_bytes, struct fb_mode *out)
{
    static const u16 modes[][2] = {
        {800, 600}, {1024, 768}, {1280, 720}, {1280, 800}, {1280, 1024}, {1360, 768},
        {1440, 900}, {1600, 900}, {1600, 1200}, {1680, 1050}, {1920, 1080}, {1920, 1200},
        {2560, 1440},
    };
    for (u32 i = 0; i < ARRAY_SIZE(modes); i++) {
        u32 w = modes[i][0], h = modes[i][1];
        if (w > max_width || h > max_height || (u64)w * h * 4 > max_bytes || index--) continue;
        *out = (struct fb_mode){.width = w, .height = h, .bpp = 32, .refresh = 60};
        return true;
    }
    return false;
}

/* --- /dev/fb0 ----------------------------------------------------------------- */
static int fb_open(struct vnode *vn, struct file *f)
{
    if (!primary) return -ENODEV;
    f->priv = primary;
    return 0;
}
static int release_display(struct file *f)
{
    struct fb_device *fb = f->priv;
    if (owner != f) return -EPERM;
    owner = NULL;
    if (fb->ops->pan) fb->ops->pan(fb, 0);
    if (fb->ops->blank) fb->ops->blank(fb, false);
    console_suspend(false);
    return 0;
}
static void fb_release(struct file *f)
{
    mutex_lock(&lock);
    if (owner == f) release_display(f);
    mutex_unlock(&lock);
}
static int acquire_display(struct file *f)
{
    if (owner == f) return 0;
    if (owner) return -EBUSY;
    owner = f;
    console_suspend(true);
    return 0;
}

static int set_mode(struct fb_device *fb, const struct fb_mode *mode)
{
    if (!(fb->info.flags & FB_FLAG_MODESET)) return -EOPNOTSUPP;
    if (mode->width < 320 || mode->height < 200 || mode->width > 8192 || mode->height > 8192)
        return -EINVAL;
    if (mode->bpp && mode->bpp != 32) return -EINVAL;
    int error = fb->ops->set_mode(fb, mode->width, mode->height);
    if (!error) console_attach(fb);
    return error;
}
static int flush(struct fb_device *fb, const struct fb_rect *r)
{
    if (r->x >= fb->info.width || r->y >= fb->info.virtual_height) return -EINVAL;
    struct fb_rect clipped = {
        r->x, r->y, MIN(r->width, fb->info.width - r->x),
        MIN(r->height, fb->info.virtual_height - r->y),
    };
    if (fb->ops->flush && clipped.width && clipped.height) fb->ops->flush(fb, &clipped);
    return 0;
}

static long fb_ioctl(struct file *f, u32 cmd, uintptr_t arg)
{
    struct fb_device *fb = f->priv;
    void __user *user = (void __user *)arg;
    struct fb_mode mode;
    struct fb_rect rect;
    long result = 0;
    switch (cmd) {
    case FBIO_GETINFO: return copy_to_user(user, &fb->info, sizeof(fb->info));
    case FBIO_GETMODE:
        if (copy_from_user(&mode, user, sizeof(mode))) return -EFAULT;
        if (fb->ops->get_mode) {
            result = fb->ops->get_mode(fb, mode.refresh, &mode);
        } else {
            if (mode.refresh) return -ENOENT;
            mode = (struct fb_mode){fb->info.width, fb->info.height, fb->info.bpp, 60};
        }
        return result ? result : copy_to_user(user, &mode, sizeof(mode));
    case FBIO_SETMODE:
        if (copy_from_user(&mode, user, sizeof(mode))) return -EFAULT;
        break;
    case FBIO_FLUSH:
        if (copy_from_user(&rect, user, sizeof(rect))) return -EFAULT;
        break;
    case FBIO_PAN: case FBIO_ACQUIRE: case FBIO_RELEASE: case FBIO_BLANK: break;
    default: return -ENOTTY;
    }

    mutex_lock(&lock);
    if (owner && owner != f) result = -EBUSY;           /* someone else draws */
    else switch (cmd) {
    case FBIO_SETMODE: result = set_mode(fb, &mode); break;
    case FBIO_FLUSH: result = flush(fb, &rect); break;
    case FBIO_PAN:
        if (!fb->ops->pan || !(fb->info.flags & FB_FLAG_PAN)) result = -EOPNOTSUPP;
        else if (arg > fb->info.virtual_height - fb->info.height) result = -EINVAL;
        else result = fb->ops->pan(fb, (u32)arg);
        break;
    case FBIO_ACQUIRE: result = acquire_display(f); break;
    case FBIO_RELEASE: result = release_display(f); break;
    case FBIO_BLANK: result = fb->ops->blank ? fb->ops->blank(fb, arg != 0) : -EOPNOTSUPP; break;
    }
    mutex_unlock(&lock);
    return result;
}

static int fb_mmap(struct file *f, struct vmspace *vm, vaddr_t *addr, size_t len, u32 prot,
                   u32 flags, u64 offset)
{
    struct fb_device *fb = f->priv;
    u64 size = ALIGN_UP(fb->info.map_size, PAGE_SIZE);
    if (!IS_ALIGNED(offset, PAGE_SIZE) || offset >= size || len > size - offset) return -EINVAL;
    if (prot & PROT_EXEC) return -EACCES;
    /* Main memory shown by a virtual GPU must be cached like the rest. */
    unsigned cache = is_direct_mapped(fb->virt) ? IOMAP_WB : IOMAP_WC;
    return vm_map_phys(vm, addr, len, prot, flags, fb->phys + offset, cache);
}

const struct file_ops fb_file_ops = {
    .open = fb_open,
    .release = fb_release,
    .ioctl = fb_ioctl,
    .mmap = fb_mmap,
    .nonseekable = true,
};

int fb_register(struct fb_device *fb)
{
    if (!fb->virt || !fb->ops || !IS_ALIGNED(fb->phys, PAGE_SIZE) || !fb->info.width ||
        !fb->info.height)
        return -EINVAL;
    if (!fb->info.virtual_height) fb->info.virtual_height = fb->info.height;
    kinfo("%s: %ux%u, %u bpp, %llu KiB", fb->info.driver, fb->info.width, fb->info.height,
          fb->info.bpp, (unsigned long long)fb->info.map_size / 1024);
    int error = 0;
    mutex_lock(&lock);
    if (!primary) error = devfs_register("fb0", 0660, &fb_file_ops, NULL);
    /* Never pull the display away from a running client. */
    if (!error && !owner && (!primary || fb->priority > primary->priority)) {
        primary = fb;
        console_attach(fb);
    }
    mutex_unlock(&lock);
    return error;
}
