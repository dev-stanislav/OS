/* Virtio PCI transports and split virtqueues (virtio 1.2, chapters 2 and 4).
 *
 * The device is not trusted blindly: ring indices it writes are checked, so a
 * misbehaving device cannot make the kernel access foreign memory. */
#define LOG_CHANNEL "virtio"
#include <arch/io.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/time.h>
#include <kernel/virtio.h>

struct vring_desc {
    u64 addr;
    u32 len;
    u16 flags, next;
};
struct vring_avail {
    u16 flags, idx;
    u16 ring[];
};
struct vring_used {
    u16 flags, idx;
    struct { u32 id, len; } ring[];
};
#define DESC_NEXT 1
#define DESC_WRITE 2
#define AVAIL_NO_INTERRUPT 1
#define USED_NO_NOTIFY 1

#define STATUS_ACKNOWLEDGE 1
#define STATUS_DRIVER 2
#define STATUS_DRIVER_OK 4
#define STATUS_FEATURES_OK 8
#define STATUS_NEEDS_RESET 0x40
#define STATUS_FAILED 0x80

/* Legacy I/O registers. */
enum {
    L_HOST_FEATURES = 0, L_GUEST_FEATURES = 4, L_QUEUE_PFN = 8, L_QUEUE_SIZE = 12,
    L_QUEUE_SELECT = 14, L_QUEUE_NOTIFY = 16, L_STATUS = 18, L_ISR = 19, L_CONFIG = 20
};
/* Modern common configuration. */
enum {
    M_DEV_FEATURE_SEL = 0, M_DEV_FEATURE = 4, M_DRV_FEATURE_SEL = 8, M_DRV_FEATURE = 12,
    M_MSIX_CONFIG = 16, M_NUM_QUEUES = 18, M_STATUS = 20, M_GENERATION = 21,
    M_QUEUE_SELECT = 22, M_QUEUE_SIZE = 24, M_QUEUE_MSIX = 26, M_QUEUE_ENABLE = 28,
    M_QUEUE_NOTIFY_OFF = 30, M_QUEUE_DESC = 32, M_QUEUE_DRIVER = 40, M_QUEUE_DEVICE = 48,
    M_COMMON_SIZE = 56
};
/* PCI capability types. */
enum { CAP_COMMON = 1, CAP_NOTIFY = 2, CAP_ISR = 3, CAP_DEVICE = 4 };
#define PCI_CAP_LIST 0x34
#define PCI_CAP_VENDOR 0x09

/* --- Register access ------------------------------------------------------- */
static u8 get_status(struct virtio_device *vd)
{
    return vd->modern ? mmio_read8(vd->common + M_STATUS) : inb((u16)(vd->io + L_STATUS));
}
static void set_status(struct virtio_device *vd, u8 status)
{
    if (vd->modern) mmio_write8(vd->common + M_STATUS, status);
    else outb((u16)(vd->io + L_STATUS), status);
}
static void add_status(struct virtio_device *vd, u8 bits)
{
    set_status(vd, get_status(vd) | bits);
}
static int reset(struct virtio_device *vd)
{
    set_status(vd, 0);
    for (int i = 0; i < 1000; i++) {
        if (get_status(vd) == 0) return 0;
        udelay(100);
    }
    return -EIO;
}
static void write64(volatile u8 *reg, u64 v)
{
    mmio_write32(reg, (u32)v);
    mmio_write32(reg + 4, (u32)(v >> 32));
}
bool virtio_broken(struct virtio_device *vd)
{
    return (get_status(vd) & (STATUS_NEEDS_RESET | STATUS_FAILED)) != 0;
}

/* The device may change multi-byte fields while we read them; modern devices
 * expose a generation counter, legacy ones have to be read twice. */
static void read_config_once(struct virtio_device *vd, u32 offset, u8 *out, u32 len)
{
    for (u32 i = 0; i < len; i++) {
        if (!vd->modern) out[i] = inb((u16)(vd->io + L_CONFIG + offset + i));
        else out[i] = offset + i < vd->config_len ? mmio_read8(vd->config + offset + i) : 0;
    }
}
void virtio_config_read(struct virtio_device *vd, u32 offset, void *buf, u32 len)
{
    if (vd->modern) {
        for (int tries = 0; tries < 16; tries++) {
            u8 generation = mmio_read8(vd->common + M_GENERATION);
            read_config_once(vd, offset, buf, len);
            if (generation == mmio_read8(vd->common + M_GENERATION)) return;
        }
        return;
    }
    u8 again[16];
    read_config_once(vd, offset, buf, len);
    for (int tries = 0; tries < 16 && len <= sizeof(again); tries++) {
        read_config_once(vd, offset, again, len);
        if (!memcmp(again, buf, len)) return;
        memcpy(buf, again, len);
    }
}
void virtio_config_write(struct virtio_device *vd, u32 offset, const void *buf, u32 len)
{
    const u8 *in = buf;
    if (!vd->modern) {
        for (u32 i = 0; i < len; i++) outb((u16)(vd->io + L_CONFIG + offset + i), in[i]);
        return;
    }
    if (offset > vd->config_len || len > vd->config_len - offset) return;
    /* Fields must be written with their natural width. */
    if (len == 4 && IS_ALIGNED(offset, 4)) {
        u32 v;
        memcpy(&v, in, 4);
        mmio_write32(vd->config + offset, v);
    } else if (len == 2 && IS_ALIGNED(offset, 2)) {
        u16 v;
        memcpy(&v, in, 2);
        mmio_write16(vd->config + offset, v);
    } else {
        for (u32 i = 0; i < len; i++) mmio_write8(vd->config + offset + i, in[i]);
    }
}

/* --- Discovery -------------------------------------------------------------- */
static volatile u8 *map_capability(struct virtio_device *vd, u8 cap, u32 min_len, u32 *out_len)
{
    struct pci_device *pdev = vd->pdev;
    u8 bar = pci_read8(pdev, cap + 4);
    u32 offset = pci_read32(pdev, cap + 8), len = pci_read32(pdev, cap + 12);
    if (bar > 5 || pdev->bar[bar].io || len < min_len) return NULL;
    if (offset > pdev->bar[bar].size || len > pdev->bar[bar].size - offset) return NULL;
    if (!vd->bar_map[bar]) vd->bar_map[bar] = pci_iomap(pdev, bar, IOMAP_UC);
    if (!vd->bar_map[bar]) return NULL;
    if (out_len) *out_len = len;
    return (volatile u8 *)vd->bar_map[bar] + offset;
}
static bool find_modern(struct virtio_device *vd)
{
    struct pci_device *pdev = vd->pdev;
    u8 cap = pci_read16(pdev, 0x06) & 0x10 ? pci_read8(pdev, PCI_CAP_LIST) & 0xfc : 0;
    for (int guard = 0; cap >= 0x40 && guard < 48; guard++) {
        if (pci_read8(pdev, cap) == PCI_CAP_VENDOR) {
            switch (pci_read8(pdev, cap + 3)) {         /* the first usable one wins */
            case CAP_COMMON:
                if (!vd->common) vd->common = map_capability(vd, cap, M_COMMON_SIZE, NULL);
                break;
            case CAP_NOTIFY:
                if (vd->notify) break;
                vd->notify = map_capability(vd, cap, 2, &vd->notify_len);
                vd->notify_multiplier = pci_read32(pdev, cap + 16);
                break;
            case CAP_ISR:
                if (!vd->isr) vd->isr = map_capability(vd, cap, 1, NULL);
                break;
            case CAP_DEVICE:
                if (!vd->config) vd->config = map_capability(vd, cap, 1, &vd->config_len);
                break;
            }
        }
        cap = pci_read8(pdev, cap + 1) & 0xfc;
    }
    return vd->common && vd->notify && vd->isr;
}
static void unmap(struct virtio_device *vd)
{
    for (int i = 0; i < 6; i++)
        if (vd->bar_map[i]) iounmap(vd->bar_map[i]);
}

struct virtio_device *virtio_open(struct pci_device *pdev)
{
    struct virtio_device *vd = kzalloc(sizeof(*vd));
    if (!vd) return ERR_PTR(-ENOMEM);
    vd->pdev = pdev;
    pci_enable(pdev, PCI_CMD_IO | PCI_CMD_MEMORY | PCI_CMD_MASTER);
    vd->modern = find_modern(vd);
    if (!vd->modern) {
        if (pdev->device >= 0x1040 || !pdev->bar[0].io || pdev->bar[0].size < L_CONFIG) {
            kerr("%02x:%02x.%u: no usable transport", pdev->bus, pdev->dev, pdev->fn);
            unmap(vd);
            kfree(vd);
            return ERR_PTR(-ENXIO);
        }
        vd->io = (u16)pdev->bar[0].base;
    }
    if (reset(vd)) {
        kerr("%02x:%02x.%u: reset timed out", pdev->bus, pdev->dev, pdev->fn);
        unmap(vd);
        kfree(vd);
        return ERR_PTR(-EIO);
    }
    add_status(vd, STATUS_ACKNOWLEDGE);
    add_status(vd, STATUS_DRIVER);
    if (vd->modern) {
        mmio_write32(vd->common + M_DEV_FEATURE_SEL, 0);
        vd->offered = mmio_read32(vd->common + M_DEV_FEATURE);
        mmio_write32(vd->common + M_DEV_FEATURE_SEL, 1);
        vd->offered |= (u64)mmio_read32(vd->common + M_DEV_FEATURE) << 32;
    } else {
        vd->offered = inl((u16)(vd->io + L_HOST_FEATURES));
    }
    return vd;
}

int virtio_negotiate(struct virtio_device *vd, u64 wanted)
{
    if (!vd->modern) {
        vd->features = vd->offered & (u32)wanted;
        outl((u16)(vd->io + L_GUEST_FEATURES), (u32)vd->features);
        return 0;
    }
    vd->features = vd->offered & (wanted | VIRTIO_F_VERSION_1);
    if (!virtio_has(vd, VIRTIO_F_VERSION_1)) {
        add_status(vd, STATUS_FAILED);
        return -EPROTO;
    }
    mmio_write32(vd->common + M_DRV_FEATURE_SEL, 0);
    mmio_write32(vd->common + M_DRV_FEATURE, (u32)vd->features);
    mmio_write32(vd->common + M_DRV_FEATURE_SEL, 1);
    mmio_write32(vd->common + M_DRV_FEATURE, (u32)(vd->features >> 32));
    add_status(vd, STATUS_FEATURES_OK);
    if (get_status(vd) & STATUS_FEATURES_OK) return 0;
    add_status(vd, STATUS_FAILED);
    return -EPROTO;
}

/* --- Queues ------------------------------------------------------------------ */
struct virtqueue *virtio_queue(struct virtio_device *vd, unsigned index,
                               unsigned max_size, virtqueue_fn callback)
{
    if (index >= VIRTIO_MAX_QUEUES || max_size == 0) return ERR_PTR(-EINVAL);
    if (vd->queues[index]) return ERR_PTR(-EBUSY);

    u16 size;
    if (vd->modern) {
        if (index >= mmio_read16(vd->common + M_NUM_QUEUES)) return ERR_PTR(-ENOENT);
        mmio_write16(vd->common + M_QUEUE_SELECT, (u16)index);
        size = mmio_read16(vd->common + M_QUEUE_SIZE);
    } else {
        outw((u16)(vd->io + L_QUEUE_SELECT), (u16)index);
        size = inw((u16)(vd->io + L_QUEUE_SIZE));
    }
    if (size == 0) return ERR_PTR(-ENOENT);
    if (size & (size - 1)) return ERR_PTR(-EPROTO);
    if (vd->modern)
        while (size > max_size && size > 1) size /= 2;

    /* One block in the layout legacy devices require: descriptors and the
     * available ring, then the used ring on the next page. */
    size_t used_offset = ALIGN_UP(sizeof(struct vring_desc) * size +
                                  sizeof(struct vring_avail) + 2 * (size + 1u), 4096);
    size_t bytes = used_offset + sizeof(struct vring_used) + 8 * (size_t)size + 2;
    struct virtqueue *vq = kzalloc(sizeof(*vq));
    void **tokens = kcalloc(size, sizeof(void *));
    paddr_t pa = 0;
    u8 *ring = vq && tokens ? dma_alloc(bytes, &pa) : NULL;
    if (!ring) {
        kfree(tokens);
        kfree(vq);
        return ERR_PTR(-ENOMEM);
    }
    vq->vdev = vd;
    vq->callback = callback;
    vq->index = (u16)index;
    vq->size = vq->num_free = size;
    vq->desc = (void *)ring;
    vq->avail = (void *)(ring + sizeof(struct vring_desc) * size);
    vq->used = (void *)(ring + used_offset);
    vq->ring_bytes = bytes;
    vq->tokens = tokens;
    for (u16 i = 0; i < size; i++) vq->desc[i].next = (u16)(i + 1);
    if (!callback) vq->avail->flags = AVAIL_NO_INTERRUPT;

    if (vd->modern) {
        u32 offset = mmio_read16(vd->common + M_QUEUE_NOTIFY_OFF) * vd->notify_multiplier;
        if (offset > vd->notify_len - 2) {
            dma_free(ring, bytes);
            kfree(tokens);
            kfree(vq);
            return ERR_PTR(-EPROTO);
        }
        vq->notify = (volatile u16 *)(vd->notify + offset);
        mmio_write16(vd->common + M_QUEUE_SIZE, size);
        write64(vd->common + M_QUEUE_DESC, pa);
        write64(vd->common + M_QUEUE_DRIVER, pa + sizeof(struct vring_desc) * size);
        write64(vd->common + M_QUEUE_DEVICE, pa + used_offset);
        mmio_write16(vd->common + M_QUEUE_ENABLE, 1);
    } else {
        outl((u16)(vd->io + L_QUEUE_PFN), (u32)(pa >> 12));
    }
    vd->queues[index] = vq;
    return vq;
}

int virtqueue_add(struct virtqueue *vq, const struct virtio_buf *bufs,
                  unsigned out, unsigned in, void *token)
{
    unsigned total = out + in;
    if (total == 0 || !token) return -EINVAL;
    if (total > vq->num_free) return -ENOSPC;

    u16 head = vq->free_head, next = head;
    for (unsigned i = 0; i < total; i++) {
        volatile struct vring_desc *d = &vq->desc[next];
        d->addr = bufs[i].addr;
        d->len = bufs[i].len;
        d->flags = (u16)((i + 1 < total ? DESC_NEXT : 0) | (i >= out ? DESC_WRITE : 0));
        next = d->next;
    }
    vq->free_head = next;
    vq->num_free = (u16)(vq->num_free - total);
    vq->tokens[head] = token;
    vq->avail->ring[vq->avail_idx & (vq->size - 1)] = head;
    wmb();                      /* the entry before the index that publishes it */
    vq->avail->idx = ++vq->avail_idx;
    return 0;
}

void virtqueue_kick(struct virtqueue *vq)
{
    mb();                       /* publish idx before reading the flags */
    if (vq->kicked_idx == vq->avail_idx) return;
    vq->kicked_idx = vq->avail_idx;
    if (vq->used->flags & USED_NO_NOTIFY) return;
    if (vq->vdev->modern) mmio_write16(vq->notify, vq->index);
    else outw((u16)(vq->vdev->io + L_QUEUE_NOTIFY), vq->index);
}

bool virtqueue_pending(const struct virtqueue *vq)
{
    return vq->last_used != vq->used->idx;
}

void *virtqueue_get(struct virtqueue *vq, u32 *len)
{
    while (virtqueue_pending(vq)) {
        rmb();
        u16 slot = vq->last_used++ & (vq->size - 1);
        u32 id = vq->used->ring[slot].id;
        if (id >= vq->size || !vq->tokens[id]) {
            kerr("queue %u: device returned bad descriptor %u", vq->index, id);
            continue;
        }
        if (len) *len = vq->used->ring[slot].len;
        void *token = vq->tokens[id];
        vq->tokens[id] = NULL;
        /* Return the chain to the free list. */
        u16 tail = (u16)id, count = 1;
        while ((vq->desc[tail].flags & DESC_NEXT) && count < vq->size)
            tail = vq->desc[tail].next, count++;
        vq->desc[tail].next = vq->free_head;
        vq->desc[tail].flags = 0;
        vq->free_head = (u16)id;
        vq->num_free = (u16)(vq->num_free + count);
        return token;
    }
    return NULL;
}

void virtqueue_disable_irq(struct virtqueue *vq) { vq->avail->flags = AVAIL_NO_INTERRUPT; }
bool virtqueue_enable_irq(struct virtqueue *vq)
{
    vq->avail->flags = 0;
    mb();                       /* flag visible before the last look */
    return virtqueue_pending(vq);
}

/* --- Interrupts, start and stop ------------------------------------------------ */
bool virtio_poll(struct virtio_device *vd)
{
    u8 isr = vd->modern ? mmio_read8(vd->isr) : inb((u16)(vd->io + L_ISR));
    if (isr & 2 && vd->config_changed) vd->config_changed(vd);
    if (isr & 1)
        for (unsigned i = 0; i < VIRTIO_MAX_QUEUES; i++) {
            struct virtqueue *vq = vd->queues[i];
            if (vq && vq->callback && virtqueue_pending(vq)) vq->callback(vq);
        }
    return isr != 0;
}
static bool interrupt(int irq, void *ctx) { return virtio_poll(ctx); }

int virtio_start(struct virtio_device *vd)
{
    if (vd->pdev->irq == 0xff) return -ENXIO;
    int err = irq_request(vd->pdev->irq, interrupt, vd, "virtio");
    if (err) return err;
    vd->irq_requested = true;
    add_status(vd, STATUS_DRIVER_OK);
    return 0;
}

void virtio_close(struct virtio_device *vd)
{
    reset(vd);                  /* the device must forget the rings first */
    if (vd->irq_requested) irq_free(vd->pdev->irq, vd);
    for (unsigned i = 0; i < VIRTIO_MAX_QUEUES; i++) {
        struct virtqueue *vq = vd->queues[i];
        if (!vq) continue;
        dma_free((void *)vq->desc, vq->ring_bytes);
        kfree(vq->tokens);
        kfree(vq);
    }
    unmap(vd);
    kfree(vd);
}
