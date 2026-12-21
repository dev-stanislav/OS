/* Virtio block devices.  The block layer serialises requests, so there is at
 * most one in flight. */
#define LOG_CHANNEL "virtio-blk"
#include <kernel/blk.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/time.h>
#include <kernel/virtio.h>

#define F_SIZE_MAX (1ull << 1)
#define F_READ_ONLY (1ull << 5)
#define F_BLOCK_SIZE (1ull << 6)
#define F_FLUSH (1ull << 9)

#define CONFIG_CAPACITY 0
#define CONFIG_SIZE_MAX 8
#define CONFIG_BLOCK_SIZE 20

enum { REQUEST_READ = 0, REQUEST_WRITE = 1, REQUEST_FLUSH = 4 };
#define MAX_SECTORS 2048u
#define TIMEOUT (30 * NSEC_PER_SEC)

struct request {                        /* read by the device, except status */
    u32 type, reserved;
    u64 sector;
    volatile u8 status;
};
struct vblk {
    struct block_device bd;
    struct virtio_device *vdev;         /* NULL after a fatal timeout */
    struct virtqueue *queue;
    struct spinlock lock;
    struct waitq wait;
    struct request *request;
    paddr_t request_pa;
    bool done;
};

static void on_done(struct virtqueue *vq)
{
    struct vblk *b = vq->priv;
    irqflags_t flags = spin_lock(&b->lock);
    while (virtqueue_get(vq, NULL)) b->done = true;
    spin_unlock(&b->lock, flags);
    waitq_wake_all(&b->wait);
}

static int submit(struct vblk *b, u32 type, u64 sector, void *buf, u32 bytes)
{
    if (!b->vdev) return -EIO;
    struct request *r = b->request;
    r->type = type;
    r->sector = sector;
    r->status = 0xff;
    struct virtio_buf bufs[3];
    unsigned n = 0;
    bufs[n++] = (struct virtio_buf){b->request_pa, 16};
    if (bytes) bufs[n++] = (struct virtio_buf){virt_to_phys(buf), bytes};
    bufs[n++] = (struct virtio_buf){b->request_pa + offsetof(struct request, status), 1};
    unsigned out = type == REQUEST_READ ? 1 : n - 1;

    irqflags_t flags = spin_lock(&b->lock);
    b->done = false;
    int error = virtqueue_add(b->queue, bufs, out, n - out, b);
    if (!error) virtqueue_kick(b->queue);
    spin_unlock(&b->lock, flags);
    if (error) return error;

    if (wait_event_timeout_nointr(&b->wait, b->done, TIMEOUT)) {
        /* The device may still write to the buffer: only a reset stops it. */
        kerr("%s: no answer, giving up on the device", b->bd.name);
        virtio_close(b->vdev);
        b->vdev = NULL;
        return -EIO;
    }
    return r->status == 0 ? 0 : r->status == 2 ? -EOPNOTSUPP : -EIO;
}
static int transfer(struct block_device *bd, u32 type, u64 lba, u32 count, void *buf)
{
    if (lba >= bd->sectors || count > bd->sectors - lba) return -EINVAL;
    u8 *p = buf;
    while (count) {
        u32 part = MIN(count, bd->max_sectors);
        int error = submit(bd->priv, type, lba, p, part * 512);
        if (error) return error;
        p += part * 512, lba += part, count -= part;
    }
    return 0;
}
static int vblk_read(struct block_device *bd, u64 lba, u32 count, void *buf)
{
    return transfer(bd, REQUEST_READ, lba, count, buf);
}
static int vblk_write(struct block_device *bd, u64 lba, u32 count, const void *buf)
{
    if (bd->flags & BLK_READONLY) return -EROFS;
    return transfer(bd, REQUEST_WRITE, lba, count, (void *)buf);
}
static int vblk_flush(struct block_device *bd)
{
    struct vblk *b = bd->priv;
    if (!b->vdev) return -EIO;
    /* Without the feature the device writes through. */
    return virtio_has(b->vdev, F_FLUSH) ? submit(b, REQUEST_FLUSH, 0, NULL, 0) : 0;
}
static const struct block_ops vblk_ops = {.read = vblk_read, .write = vblk_write, .flush = vblk_flush};

static int vblk_probe(struct pci_device *pdev, const struct pci_id *id)
{
    struct vblk *b = kzalloc(sizeof(*b));
    if (!b) return -ENOMEM;
    waitq_init(&b->wait);
    int error;
    b->vdev = virtio_open(pdev);
    if (IS_ERR(b->vdev)) {
        error = (int)PTR_ERR(b->vdev);
        kfree(b);
        return error;
    }
    error = -ENOMEM;
    b->request = dma_alloc(sizeof(*b->request), &b->request_pa);
    if (!b->request) goto fail;
    error = virtio_negotiate(b->vdev, F_SIZE_MAX | F_READ_ONLY | F_BLOCK_SIZE | F_FLUSH);
    if (error) goto fail;
    b->queue = virtio_queue(b->vdev, 0, 64, on_done);
    if (IS_ERR(b->queue)) {
        error = (int)PTR_ERR(b->queue);
        goto fail;
    }
    b->queue->priv = b;

    u64 capacity = 0;
    u32 size_max = 0, block_size = 512;
    virtio_config_read(b->vdev, CONFIG_CAPACITY, &capacity, sizeof(capacity));
    if (virtio_has(b->vdev, F_SIZE_MAX)) virtio_config_read(b->vdev, CONFIG_SIZE_MAX, &size_max, 4);
    if (virtio_has(b->vdev, F_BLOCK_SIZE)) virtio_config_read(b->vdev, CONFIG_BLOCK_SIZE, &block_size, 4);
    error = -EOPNOTSUPP;
    if (block_size != 512 || !capacity || (size_max && size_max < 4096)) goto fail;
    if ((error = virtio_start(b->vdev))) goto fail;

    b->bd = (struct block_device){
        .driver = "virtio-blk", .sector_size = 512, .sectors = capacity, .ops = &vblk_ops, .priv = b,
        .flags = virtio_has(b->vdev, F_READ_ONLY) ? BLK_READONLY : 0,
        .max_sectors = size_max ? MIN(size_max / 512, MAX_SECTORS) : MAX_SECTORS,
    };
    strlcpy(b->bd.model, "Virtio disk", sizeof(b->bd.model));
    blk_alloc_name("vd", b->bd.name, sizeof(b->bd.name));
    kinfo("%s: %llu MiB", b->bd.name, (unsigned long long)(capacity >> 11));
    if ((error = blk_register(&b->bd))) goto fail;
    pdev->priv = b;
    return 0;
fail:
    virtio_close(b->vdev);
    if (b->request) dma_free(b->request, sizeof(*b->request));
    kfree(b);
    return error;
}
static const struct pci_id vblk_ids[] = {VIRTIO_ID(VIRTIO_BLK), VIRTIO_ID_TRANSITIONAL(0x1001), PCI_ID_END};
static struct pci_driver vblk_driver = {.name = "virtio-blk", .ids = vblk_ids, .probe = vblk_probe};
PCI_DRIVER(vblk_driver);
