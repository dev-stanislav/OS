/* Virtio network device (virtio 1.2, section 5.1) without offloads.  Frames
 * are copied to and from fixed DMA buffers, see e1000.c. */
#define LOG_CHANNEL "virtio-net"
#include <kernel/dev.h>
#include <kernel/mm.h>
#include <kernel/net.h>
#include <kernel/virtio.h>

#define F_MAC (1ull << 5)
#define F_STATUS (1ull << 16)
#define S_LINK_UP 1

/* All fields stay zero: no checksum or segmentation offload. */
#define HDR_LEGACY 10u
#define HDR_MODERN 12u          /* one more field, num_buffers */

#define SLOTS 128u
#define SLOT_SIZE 2048u
#define DATA_OFFSET 16u         /* inside a slot, behind the header */
#define DATA_MAX (SLOT_SIZE - DATA_OFFSET)

struct vnet {
    struct netif nif;
    struct virtio_device *vd;
    struct virtqueue *rx, *tx;
    u8 *rx_buf, *tx_buf;
    paddr_t rx_pa, tx_pa;
    u32 header;
    u16 tx_free[SLOTS];
    u32 tx_nfree;
};
/* Tokens must not be NULL. */
static void *slot_token(u32 slot) { return (void *)(uintptr_t)(slot + 1); }
static u32 token_slot(void *token) { return (u32)(uintptr_t)token - 1; }

/* Two descriptors: old devices insist on a separate one for the header. */
static int give(struct vnet *v, struct virtqueue *vq, paddr_t base, u32 slot, u32 len, bool in)
{
    paddr_t pa = base + slot * SLOT_SIZE;
    struct virtio_buf bufs[2] = {{pa, v->header}, {pa + DATA_OFFSET, len}};
    return virtqueue_add(vq, bufs, in ? 0 : 2, in ? 2 : 0, slot_token(slot));
}

static void rx_done(struct virtqueue *vq)
{
    struct vnet *v = vq->priv;
    void *token;
    u32 len;
    while ((token = virtqueue_get(vq, &len))) {
        u32 slot = token_slot(token);
        len = len > v->header ? len - v->header : 0;
        if (len < ETH_HLEN || len > DATA_MAX) {
            v->nif.stats.rx_errors++;
        } else {
            struct pbuf *p = pbuf_alloc(len);
            if (p) {
                memcpy(p->data, v->rx_buf + slot * SLOT_SIZE + DATA_OFFSET, len);
                netif_rx(&v->nif, p);
            } else {
                v->nif.stats.rx_dropped++;
            }
        }
        if (give(v, vq, v->rx_pa, slot, DATA_MAX, true)) kerr("receive slot %u lost", slot);
    }
    virtqueue_kick(vq);
}

/* Sending needs no interrupt: finished slots are collected by the next frame. */
static int transmit(struct netif *nif, struct pbuf *p)
{
    struct vnet *v = nif->priv;
    void *token;
    while ((token = virtqueue_get(v->tx, NULL))) v->tx_free[v->tx_nfree++] = (u16)token_slot(token);
    int err = -ENOBUFS;
    if (v->tx_nfree && p->len <= DATA_MAX) {
        u32 slot = v->tx_free[v->tx_nfree - 1];
        memcpy(v->tx_buf + slot * SLOT_SIZE + DATA_OFFSET, p->data, p->len);
        err = give(v, v->tx, v->tx_pa, slot, p->len, false);
        if (!err) {
            v->tx_nfree--;
            virtqueue_kick(v->tx);
        }
    }
    pbuf_free(p);
    return err ? -ENOBUFS : 0;
}

static bool link_up(struct vnet *v)
{
    u16 status = S_LINK_UP;
    if (virtio_has(v->vd, F_STATUS)) virtio_config_read(v->vd, 6, &status, 2);
    return status & S_LINK_UP;
}
static void config_changed(struct virtio_device *vd)
{
    struct vnet *v = vd->priv;
    netif_set_link(&v->nif, link_up(v));
}

static int probe(struct pci_device *pdev, const struct pci_id *id)
{
    bool registered = false;
    int err = -ENOMEM;
    struct vnet *v = kzalloc(sizeof(*v));
    if (!v) return err;
    v->vd = virtio_open(pdev);
    if (IS_ERR(v->vd)) {
        err = (int)PTR_ERR(v->vd);
        kfree(v);
        return err;
    }
    v->vd->priv = v;
    v->rx_buf = dma_alloc(SLOTS * SLOT_SIZE, &v->rx_pa);
    v->tx_buf = dma_alloc(SLOTS * SLOT_SIZE, &v->tx_pa);
    if (!v->rx_buf || !v->tx_buf) goto fail;
    err = virtio_negotiate(v->vd, F_MAC | F_STATUS);
    if (err) goto fail;
    v->header = virtio_has(v->vd, VIRTIO_F_VERSION_1) ? HDR_MODERN : HDR_LEGACY;
    v->rx = virtio_queue(v->vd, 0, 2 * SLOTS, rx_done);
    v->tx = virtio_queue(v->vd, 1, 2 * SLOTS, NULL);
    if (IS_ERR(v->rx) || IS_ERR(v->tx)) {
        err = (int)PTR_ERR(IS_ERR(v->rx) ? v->rx : v->tx);
        goto fail;
    }
    v->rx->priv = v->tx->priv = v;

    if (virtio_has(v->vd, F_MAC)) {
        virtio_config_read(v->vd, 0, v->nif.mac, 6);
    } else {
        random_bytes(v->nif.mac, 6);
        v->nif.mac[0] = (v->nif.mac[0] & 0xfc) | 2;     /* locally administered */
    }
    v->nif.driver = "virtio-net";
    v->nif.priv = v;
    v->nif.transmit = transmit;
    v->nif.link = link_up(v);
    err = netif_register(&v->nif);
    if (err) goto fail;
    registered = true;

    for (u32 i = 0; i < MIN(SLOTS, v->tx->size / 2u); i++) v->tx_free[v->tx_nfree++] = (u16)i;
    v->vd->config_changed = config_changed;
    err = virtio_start(v->vd);
    if (err) goto fail;
    irqflags_t flags = irq_save();              /* rx_done() uses the queue, too */
    for (u32 i = 0; i < MIN(SLOTS, v->rx->size / 2u) && !err; i++)
        err = give(v, v->rx, v->rx_pa, i, DATA_MAX, true);
    virtqueue_kick(v->rx);
    irq_restore(flags);
    if (err) goto fail;
    pdev->priv = v;
    kinfo("%s: %s transport", v->nif.name, v->vd->modern ? "modern" : "legacy");
    return 0;
fail:
    kerr("%02x:%02x.%u: initialisation failed (%d)", pdev->bus, pdev->dev, pdev->fn, err);
    virtio_close(v->vd);                        /* first: the device stops */
    if (registered) netif_unregister(&v->nif);
    if (v->rx_buf) dma_free(v->rx_buf, SLOTS * SLOT_SIZE);
    if (v->tx_buf) dma_free(v->tx_buf, SLOTS * SLOT_SIZE);
    kfree(v);
    return err;
}

static const struct pci_id ids[] = {
    VIRTIO_ID(VIRTIO_NET),
    VIRTIO_ID_TRANSITIONAL(0x1000),
    PCI_ID_END
};
static struct pci_driver virtio_net_driver = {.name = "virtio-net", .ids = ids, .probe = probe};
PCI_DRIVER(virtio_net_driver);
