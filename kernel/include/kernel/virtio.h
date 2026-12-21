/* Virtio over PCI: legacy ("0.9", I/O ports) and modern (1.x, MMIO
 * capabilities) transports with split virtqueues.  Typical driver:
 *
 *     struct virtio_device *vd = virtio_open(pdev);           (or ERR_PTR)
 *     int err = virtio_negotiate(vd, WANTED_FEATURES);        vd->features
 *     struct virtqueue *vq = virtio_queue(vd, 0, 256, on_done);   (or ERR_PTR)
 *     err = virtio_start(vd);                                 interrupts, DRIVER_OK
 *     ... virtqueue_add(); virtqueue_kick(); ... virtqueue_get() ...
 *     virtio_close(vd);                                       also after errors
 *
 * Queue functions do not lock: serialise them with a spinlock shared with the
 * callback, which runs in interrupt context.  Buffers must be physically
 * contiguous (kmalloc, dma_alloc); pass virt_to_phys() or dma_alloc's address.
 * A buffer belongs to the device from virtqueue_add() to virtqueue_get(). */
#pragma once

#include <kernel/pci.h>
#include <kernel/types.h>

#define VIRTIO_PCI_VENDOR 0x1af4
enum virtio_type {
    VIRTIO_NET = 1, VIRTIO_BLK = 2, VIRTIO_CONSOLE = 3, VIRTIO_RNG = 4,
    VIRTIO_BALLOON = 5, VIRTIO_SCSI = 8, VIRTIO_GPU = 16, VIRTIO_INPUT = 18
};
/* Entries of a pci_id table.  Transitional devices have their own numbers:
 * net 0x1000, blk 0x1001, balloon 0x1002, console 0x1003, scsi 0x1004,
 * rng 0x1005; gpu and input exist only as modern devices. */
#define VIRTIO_ID(type) PCI_ID(VIRTIO_PCI_VENDOR, 0x1040 + (type))
#define VIRTIO_ID_TRANSITIONAL(device) PCI_ID(VIRTIO_PCI_VENDOR, (device))

/* Feature bits common to all devices. */
#define VIRTIO_F_VERSION_1 (1ull << 32) /* negotiated automatically */

struct virtio_device;
struct virtqueue;
typedef void (*virtqueue_fn)(struct virtqueue *vq);

struct virtio_buf {
    paddr_t addr;
    u32 len;
};

struct virtqueue {
    struct virtio_device *vdev;
    virtqueue_fn callback;      /* interrupt context; NULL = never interrupt */
    void *priv;                 /* for the driver */
    u16 index, size;
    u16 num_free;               /* free descriptors */
    /* --- private --- */
    u16 free_head, avail_idx, last_used, kicked_idx;
    volatile struct vring_desc *desc;
    volatile struct vring_avail *avail;
    volatile struct vring_used *used;
    void **tokens;              /* by head descriptor */
    size_t ring_bytes;
    volatile u16 *notify;       /* modern transport */
};

#define VIRTIO_MAX_QUEUES 8
struct virtio_device {
    struct pci_device *pdev;
    bool modern;
    u64 offered, features;      /* by the device; negotiated */
    void *priv;                 /* for the driver */
    /* Interrupt context: device configuration (link state, ...) changed. */
    void (*config_changed)(struct virtio_device *vdev);
    struct virtqueue *queues[VIRTIO_MAX_QUEUES];
    /* --- private --- */
    bool irq_requested;
    u16 io;                             /* legacy */
    void *bar_map[6];                   /* modern */
    volatile u8 *common, *isr, *notify, *config;
    u32 notify_multiplier, notify_len, config_len;
};

/* Maps and resets the device, sets ACKNOWLEDGE | DRIVER. */
struct virtio_device *virtio_open(struct pci_device *pdev) __must_check;
/* vdev->features = offered & wanted.  Call exactly once, before queues. */
int virtio_negotiate(struct virtio_device *vdev, u64 wanted) __must_check;
static inline bool virtio_has(const struct virtio_device *vdev, u64 feature)
{
    return (vdev->features & feature) == feature;
}
/* At most max_size descriptors; legacy devices dictate the size, so always
 * use vq->size.  -ENOENT when the device has no such queue. */
struct virtqueue *virtio_queue(struct virtio_device *vdev, unsigned index,
                               unsigned max_size, virtqueue_fn callback) __must_check;
/* Requests the interrupt and sets DRIVER_OK. */
int virtio_start(struct virtio_device *vdev) __must_check;
/* Resets the device (it stops using all buffers) and frees everything. */
void virtio_close(struct virtio_device *vdev);
/* Acknowledges the device and runs callbacks; the interrupt handler, also
 * usable for polling (with interrupts disabled).  Returns "was it us?". */
bool virtio_poll(struct virtio_device *vdev);
bool virtio_broken(struct virtio_device *vdev); /* device asks for a reset */

/* Device-specific configuration space; read() is consistent. */
void virtio_config_read(struct virtio_device *vdev, u32 offset, void *buf, u32 len);
void virtio_config_write(struct virtio_device *vdev, u32 offset, const void *buf, u32 len);

/* Queue `out` device-readable buffers followed by `in` device-writable ones as
 * one chain.  `token` (not NULL) comes back from virtqueue_get().  -ENOSPC
 * when there are not enough descriptors. */
int virtqueue_add(struct virtqueue *vq, const struct virtio_buf *bufs,
                  unsigned out, unsigned in, void *token) __must_check;
/* Tell the device about new buffers (when it wants to know). */
void virtqueue_kick(struct virtqueue *vq);
/* Next completed chain or NULL; *len = bytes the device wrote (may be NULL). */
void *virtqueue_get(struct virtqueue *vq, u32 *len);
bool virtqueue_pending(const struct virtqueue *vq);     /* get() would succeed */
/* Suppress completion interrupts while polling.  enable() returns true when
 * completions arrived meanwhile and the caller must look again. */
void virtqueue_disable_irq(struct virtqueue *vq);
bool virtqueue_enable_irq(struct virtqueue *vq);
