/* Virtio GPU in 2D mode.  The screen lives in main memory; a flush copies the
 * damaged rectangle to the host.  Flushes are asynchronous: while one is on
 * its way, further damage accumulates and is sent when it completes. */
#define LOG_CHANNEL "virtio-gpu"
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/time.h>
#include <kernel/virtio.h>

#include "video.h"

enum {
    CMD_RESOURCE_CREATE_2D = 0x101, CMD_RESOURCE_UNREF, CMD_SET_SCANOUT, CMD_RESOURCE_FLUSH,
    CMD_TRANSFER_TO_HOST_2D, CMD_ATTACH_BACKING, CMD_DETACH_BACKING,
    RESP_OK_FIRST = 0x1100, RESP_ERR_FIRST = 0x1200
};
#define FORMAT_B8G8R8X8 2
#define TIMEOUT (5 * NSEC_PER_SEC)
#define CHUNK_ORDER MAX_ORDER           /* 4 MiB: largest page_alloc() block */
#define CHUNK_SIZE (PAGE_SIZE << CHUNK_ORDER)
#define MAX_CHUNKS 4

struct header {
    u32 type, flags;
    u64 fence;
    u32 context, padding;
};
struct rect {
    u32 x, y, width, height;
};
union command {
    struct header h;
    struct { struct header h; u32 resource, format, width, height; } create;
    struct { struct header h; u32 resource, padding; } unref;
    struct { struct header h; struct rect r; u32 scanout, resource; } scanout;
    struct { struct header h; struct rect r; u32 resource, padding; } flush;
    struct { struct header h; struct rect r; u64 offset; u32 resource, padding; } transfer;
    struct { struct header h; u32 resource, entries; u64 address; u32 length, padding; } attach;
};
/* Shared with the device: a pair of commands for flushes, one for the rest. */
enum { SLOT_TRANSFER, SLOT_FLUSH, SLOT_SYNC, SLOTS };
struct shared {
    union command command[SLOTS];
    struct header response[SLOTS];
};

struct vgpu {
    struct fb_device fb;
    struct virtio_device *vdev;
    struct virtqueue *queue;
    struct spinlock lock;
    struct waitq wait;
    struct shared *shared;
    paddr_t shared_pa;
    struct page *chunks[MAX_CHUNKS];
    u32 chunk_count;
    u32 resource;                       /* shown now; 0 = none */
    u32 in_flight;                      /* flush commands under way */
    bool sync_done;
    struct rect pending;                /* damage not yet sent */
};

/* --- Commands ---------------------------------------------------------------- */
static int send(struct vgpu *g, unsigned slot, size_t size)
{
    paddr_t command = g->shared_pa + offsetof(struct shared, command) + slot * sizeof(union command);
    paddr_t response = g->shared_pa + offsetof(struct shared, response) + slot * sizeof(struct header);
    struct virtio_buf bufs[2] = {{command, (u32)size}, {response, sizeof(struct header)}};
    g->shared->response[slot].type = 0;
    return virtqueue_add(g->queue, bufs, 1, 1, &g->shared->command[slot]);
}
static void start_flush(struct vgpu *g)         /* lock held */
{
    if (g->in_flight || !g->pending.width || !g->resource) return;
    struct rect r = g->pending;
    g->pending.width = 0;
    union command *t = &g->shared->command[SLOT_TRANSFER], *f = &g->shared->command[SLOT_FLUSH];
    memset(t, 0, sizeof(*t));
    memset(f, 0, sizeof(*f));
    t->transfer.h.type = CMD_TRANSFER_TO_HOST_2D;
    t->transfer.r = r;
    t->transfer.offset = (u64)r.y * g->fb.info.pitch + r.x * 4;
    t->transfer.resource = g->resource;
    f->flush.h.type = CMD_RESOURCE_FLUSH;
    f->flush.r = r;
    f->flush.resource = g->resource;
    if (send(g, SLOT_TRANSFER, sizeof(t->transfer)) == 0) g->in_flight++;
    if (send(g, SLOT_FLUSH, sizeof(f->flush)) == 0) g->in_flight++;
    virtqueue_kick(g->queue);
}
static void on_done(struct virtqueue *vq)
{
    struct vgpu *g = vq->priv;
    irqflags_t flags = spin_lock(&g->lock);
    union command *done;
    while ((done = virtqueue_get(vq, NULL))) {
        if (done == &g->shared->command[SLOT_SYNC]) g->sync_done = true;
        else g->in_flight--;
    }
    start_flush(g);
    spin_unlock(&g->lock, flags);
    waitq_wake_all(&g->wait);
}
/* With interrupts off (panic) the answer has to be polled for. */
static bool wait_for(struct vgpu *g, volatile bool *flag)
{
    if (irqs_enabled()) return wait_event_timeout_nointr(&g->wait, *flag, TIMEOUT) == 0;
    for (u32 i = 0; i < 100000 && !*flag; i++) {
        virtio_poll(g->vdev);
        udelay(5);
    }
    return *flag;
}
static int sync_command(struct vgpu *g, const union command *command, size_t size)
{
    irqflags_t flags = spin_lock(&g->lock);
    g->shared->command[SLOT_SYNC] = *command;
    g->sync_done = false;
    int error = send(g, SLOT_SYNC, size);
    if (!error) virtqueue_kick(g->queue);
    spin_unlock(&g->lock, flags);
    if (error) return error;
    if (!wait_for(g, &g->sync_done)) return -ETIMEDOUT;
    u32 type = g->shared->response[SLOT_SYNC].type;
    if (type >= RESP_OK_FIRST && type < RESP_ERR_FIRST) return 0;
    kwarn("command 0x%x failed: 0x%x", command->h.type, type);
    return -EIO;
}

/* --- Frame buffer operations --------------------------------------------------- */
static void vgpu_flush(struct fb_device *fb, const struct fb_rect *rect)
{
    struct vgpu *g = fb->priv;
    u32 x1 = MIN(rect->x + rect->width, fb->info.width);
    u32 y1 = MIN(rect->y + rect->height, fb->info.height);
    if (rect->x >= x1 || rect->y >= y1) return;
    irqflags_t flags = spin_lock(&g->lock);
    struct rect *p = &g->pending;
    u32 x0 = rect->x, y0 = rect->y;
    if (p->width) {
        x1 = MAX(x1, p->x + p->width), y1 = MAX(y1, p->y + p->height);
        x0 = MIN(x0, p->x), y0 = MIN(y0, p->y);
    }
    *p = (struct rect){x0, y0, x1 - x0, y1 - y0};
    start_flush(g);
    spin_unlock(&g->lock, flags);
    if (!irqs_enabled())
        for (u32 i = 0; i < 100000 && g->in_flight; i++) {
            virtio_poll(g->vdev);
            udelay(5);
        }
}
static int show(struct vgpu *g, u32 resource, u32 width, u32 height)
{
    union command c = {.h = {.type = CMD_SET_SCANOUT}};
    c.scanout.r = (struct rect){0, 0, width, height};
    c.scanout.resource = resource;
    return sync_command(g, &c, sizeof(c.scanout));
}
static void destroy(struct vgpu *g, u32 resource)
{
    union command c = {.h = {.type = CMD_RESOURCE_UNREF}};
    c.unref.resource = resource;
    sync_command(g, &c, sizeof(c.unref));
}
static int vgpu_set_mode(struct fb_device *fb, u32 width, u32 height)
{
    struct vgpu *g = fb->priv;
    u64 bytes = (u64)width * height * 4;
    if (width % 8 || bytes > fb->info.map_size) return -EINVAL;
    u32 old = g->resource, fresh = old == 1 ? 2 : 1;

    union command c = {.h = {.type = CMD_RESOURCE_CREATE_2D}};
    c.create.resource = fresh, c.create.format = FORMAT_B8G8R8X8;
    c.create.width = width, c.create.height = height;
    int error = sync_command(g, &c, sizeof(c.create));
    if (error) return error;
    c = (union command){.h = {.type = CMD_ATTACH_BACKING}};
    c.attach.resource = fresh, c.attach.entries = 1;
    c.attach.address = fb->phys, c.attach.length = (u32)ALIGN_UP(bytes, PAGE_SIZE);
    error = sync_command(g, &c, sizeof(c.attach));
    if (!error) error = show(g, fresh, width, height);
    if (error) {
        destroy(g, fresh);
        return error;
    }
    irqflags_t flags = spin_lock(&g->lock);
    g->resource = fresh;
    g->pending.width = 0;
    fb->info.width = width, fb->info.height = height;
    fb->info.virtual_height = height;
    fb->info.pitch = width * 4;
    spin_unlock(&g->lock, flags);
    if (old) destroy(g, old);
    return 0;
}
static int vgpu_get_mode(struct fb_device *fb, u32 index, struct fb_mode *out)
{
    return fb_standard_mode(index, 8192, 8192, fb->info.map_size, out) ? 0 : -ENOENT;
}
static int vgpu_blank(struct fb_device *fb, bool blank)
{
    struct vgpu *g = fb->priv;
    return show(g, blank ? 0 : g->resource, fb->info.width, fb->info.height);
}
static const struct fb_ops vgpu_ops = {
    .set_mode = vgpu_set_mode, .get_mode = vgpu_get_mode, .flush = vgpu_flush, .blank = vgpu_blank,
};

/* --- Scan-out memory --------------------------------------------------------------- */
/* Looks for `count` physically adjacent 4 MiB blocks.  Early at boot the
 * allocator hands them out in order, so a few attempts are enough. */
static bool allocate_screen(struct vgpu *g, u32 count)
{
    struct page *taken[MAX_CHUNKS * 3];
    u32 n = 0;
    bool found = false;
    while (n < ARRAY_SIZE(taken) && !found) {
        struct page *page = page_alloc(CHUNK_ORDER, GFP_ZERO);
        if (!page) break;
        /* Keep the list sorted by address. */
        u32 at = n++;
        for (; at > 0 && page_to_phys(taken[at - 1]) > page_to_phys(page); at--) taken[at] = taken[at - 1];
        taken[at] = page;
        for (u32 first = 0; first + count <= n && !found; first++) {
            if (page_to_phys(taken[first + count - 1]) - page_to_phys(taken[first]) !=
                (u64)(count - 1) * CHUNK_SIZE)
                continue;
            found = true;
            for (u32 i = 0; i < count; i++) {
                g->chunks[i] = taken[first + i];
                taken[first + i] = NULL;
            }
        }
    }
    for (u32 i = 0; i < n; i++)
        if (taken[i]) page_free(taken[i], CHUNK_ORDER);
    if (!found) return false;
    g->chunk_count = count;
    g->fb.phys = page_to_phys(g->chunks[0]);
    g->fb.virt = page_address(g->chunks[0]);
    g->fb.info.map_size = (u64)count * CHUNK_SIZE;
    return true;
}

static int vgpu_probe(struct pci_device *pdev, const struct pci_id *id)
{
    struct vgpu *g = kzalloc(sizeof(*g));
    if (!g) return -ENOMEM;
    waitq_init(&g->wait);
    int error;
    g->vdev = virtio_open(pdev);
    if (IS_ERR(g->vdev)) {
        error = (int)PTR_ERR(g->vdev);
        kfree(g);
        return error;
    }
    g->fb = (struct fb_device){
        .ops = &vgpu_ops, .priv = g, .priority = FB_PRIORITY_VIRTIO,
        .info = {.bpp = 32, .red_shift = 16, .green_shift = 8,
                 .flags = FB_FLAG_MODESET | FB_FLAG_NEEDS_FLUSH},
    };
    strlcpy(g->fb.info.driver, "virtio-gpu", sizeof(g->fb.info.driver));
    u32 width, height;
    fb_preferred_mode(&width, &height);

    if ((error = virtio_negotiate(g->vdev, 0))) goto fail;
    g->queue = virtio_queue(g->vdev, 0, 64, on_done);
    if (IS_ERR(g->queue)) {
        error = (int)PTR_ERR(g->queue);
        goto fail;
    }
    g->queue->priv = g;
    error = -ENOMEM;
    g->shared = dma_alloc(sizeof(*g->shared), &g->shared_pa);
    if (!g->shared) goto fail;
    /* Room for 1920x1200 when there is plenty of memory. */
    struct mm_stats stats;
    mm_get_stats(&stats);
    u32 wanted = (u32)DIV_ROUND_UP((u64)width * height * 4, (u64)CHUNK_SIZE);
    u32 count = stats.free_pages > 192u << (20 - PAGE_SHIFT) ? MAX(wanted, 3u) : wanted;
    if (count > MAX_CHUNKS) width = 1280, height = 800, count = 1;
    while (count && !allocate_screen(g, count)) count--;
    if (!count) goto fail;
    if ((u64)width * height * 4 > g->fb.info.map_size) width = 1280, height = 800;

    if ((error = virtio_start(g->vdev))) goto fail;
    if ((error = vgpu_set_mode(&g->fb, width, height))) goto fail;
    if ((error = fb_register(&g->fb))) goto fail;
    pdev->priv = g;
    return 0;
fail:
    virtio_close(g->vdev);
    if (g->shared) dma_free(g->shared, sizeof(*g->shared));
    for (u32 i = 0; i < g->chunk_count; i++) page_free(g->chunks[i], CHUNK_ORDER);
    kfree(g);
    return error;
}
static const struct pci_id vgpu_ids[] = {VIRTIO_ID(VIRTIO_GPU), PCI_ID_END};
static struct pci_driver vgpu_driver = {.name = "virtio-gpu", .ids = vgpu_ids, .probe = vgpu_probe};
PCI_DRIVER(vgpu_driver);
