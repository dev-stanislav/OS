/* Realtek RTL8139 fast Ethernet.
 *
 * Reception uses one 32 KiB byte ring.  Every frame starts at a multiple of 4
 * with a header {status, length including the 4-byte CRC}.  With RCR.WRAP the
 * chip does not split a frame at the end of the ring but writes on behind it
 * (hence the extra space), and the next frame starts as if it had wrapped.
 * CAPR, the read pointer, must be written 16 less than the real offset. */
#define LOG_CHANNEL "rtl8139"
#include <arch/io.h>
#include <kernel/irq.h>
#include <kernel/mm.h>
#include <kernel/net.h>
#include <kernel/pci.h>
#include <kernel/time.h>

enum {
    IDR0 = 0x00, MAR0 = 0x08, TSD0 = 0x10, TSAD0 = 0x20, RBSTART = 0x30, CR = 0x37, CAPR = 0x38,
    CBR = 0x3a, IMR = 0x3c, ISR = 0x3e, TCR = 0x40, RCR = 0x44, MPC = 0x4c, CONFIG1 = 0x52,
    MSR = 0x58
};
#define CR_BUFE 1               /* receive ring is empty */
#define CR_TE 4
#define CR_RE 8
#define CR_RST 0x10
#define INT_ROK BIT(0)
#define INT_RER BIT(1)
#define INT_TOK BIT(2)
#define INT_TER BIT(3)
#define INT_RXOVW BIT(4)
#define INT_LINK BIT(5)
#define INT_FOVW BIT(6)
#define INT_ALL (INT_ROK | INT_RER | INT_TOK | INT_TER | INT_RXOVW | INT_LINK | INT_FOVW)
#define TSD_OWN BIT(13)         /* set by the chip when its DMA is finished */
#define MSR_NO_LINK 4
#define RX_ROK 1
/* Broadcast + our address, WRAP, unlimited DMA burst, 32 KiB, no threshold. */
#define RCR_VALUE (BIT(3) | BIT(1) | BIT(7) | 7u << 8 | 2u << 11 | 7u << 13)
#define TCR_VALUE (6u << 8 | 3u << 24)  /* 1 KiB bursts, standard gap */

#define RING_SIZE 32768u
#define RING_BYTES (RING_SIZE + 16 + 2048)
#define TX_SLOTS 4u
#define TX_BUF 2048u
#define TXQ_MAX 128u

struct rtl8139 {
    struct netif nif;
    struct spinlock lock;       /* transmit state */
    u16 io;
    u8 *ring, *tx_buf;
    paddr_t ring_pa, tx_pa;
    u32 offset;                 /* next frame in the ring */
    u32 tx_next;
    list_t txq;                 /* four slots are few: frames wait here */
    u32 txq_len;
};

static void set_receive_mode(struct rtl8139 *r)
{
    outl((u16)(r->io + RCR), RCR_VALUE);
    outl((u16)(r->io + MAR0), 0);
    outl((u16)(r->io + MAR0 + 4), 0);
}
static void enable(struct rtl8139 *r)
{
    /* RCR and TCR can only be written while the units are enabled. */
    r->offset = 0;
    outl((u16)(r->io + RBSTART), (u32)r->ring_pa);
    outb((u16)(r->io + CR), CR_TE | CR_RE);
    set_receive_mode(r);
    outl((u16)(r->io + TCR), TCR_VALUE);
    outl((u16)(r->io + MPC), 0);
}
static void restart_receiver(struct rtl8139 *r)
{
    outb((u16)(r->io + CR), CR_TE);
    r->offset = 0;
    outl((u16)(r->io + RBSTART), (u32)r->ring_pa);
    outb((u16)(r->io + CR), CR_TE | CR_RE);
    set_receive_mode(r);
}

static void receive(struct rtl8139 *r)
{
    for (u32 budget = 512; budget && !(inb((u16)(r->io + CR)) & CR_BUFE); budget--) {
        rmb();
        u32 header;
        memcpy(&header, r->ring + r->offset, 4);
        u32 status = header & 0xffff, len = header >> 16;
        if (len == 0xfff0) return;      /* the chip is still copying this frame */
        if (!(status & RX_ROK) || len < ETH_HLEN + 4 || len > ETH_MAX_FRAME + 8) {
            /* The header cannot be trusted, so the next one cannot be found. */
            r->nif.stats.rx_errors++;
            restart_receiver(r);
            return;
        }
        struct pbuf *p = pbuf_alloc(len - 4);
        if (p) {
            memcpy(p->data, r->ring + r->offset + 4, p->len);
            netif_rx(&r->nif, p);
        } else {
            r->nif.stats.rx_dropped++;
        }
        r->offset = ALIGN_UP(r->offset + 4 + len, 4u) % RING_SIZE;
        outw((u16)(r->io + CAPR), (u16)(r->offset - 16));
    }
}

/* Move waiting frames into free slots.  Called with the lock. */
static void pump(struct rtl8139 *r)
{
    while (!list_empty(&r->txq)) {
        u16 slot = (u16)(r->tx_next % TX_SLOTS);
        if (!(inl((u16)(r->io + TSD0 + 4 * slot)) & TSD_OWN)) return;
        struct pbuf *p = list_entry(list_pop_front(&r->txq), struct pbuf, node);
        r->txq_len--;
        u8 *buf = r->tx_buf + slot * TX_BUF;
        u32 len = p->len;
        memcpy(buf, p->data, len);
        if (len < ETH_MIN_FRAME) {      /* the chip does not pad */
            memset(buf + len, 0, ETH_MIN_FRAME - len);
            len = ETH_MIN_FRAME;
        }
        pbuf_free(p);
        wmb();
        outl((u16)(r->io + TSAD0 + 4 * slot), (u32)(r->tx_pa + slot * TX_BUF));
        /* Clears OWN and starts sending once 256 bytes are in the FIFO. */
        outl((u16)(r->io + TSD0 + 4 * slot), len | 8u << 16);
        r->tx_next++;
    }
}
static int transmit(struct netif *nif, struct pbuf *p)
{
    struct rtl8139 *r = nif->priv;
    irqflags_t flags = spin_lock(&r->lock);
    int err = p->len > TX_BUF || r->txq_len >= TXQ_MAX ? -ENOBUFS : 0;
    if (!err) {
        list_push_back(&r->txq, &p->node);
        r->txq_len++;
        pump(r);
    }
    spin_unlock(&r->lock, flags);
    if (err) pbuf_free(p);
    return err;
}

static bool link_up(struct rtl8139 *r) { return !(inb((u16)(r->io + MSR)) & MSR_NO_LINK); }

static bool interrupt(int irq, void *ctx)
{
    struct rtl8139 *r = ctx;
    bool handled = false;
    for (int i = 0; i < 16; i++) {
        u16 status = inw((u16)(r->io + ISR));
        if (status == 0xffff || !(status & INT_ALL)) break;
        handled = true;
        outw((u16)(r->io + ISR), status);       /* before looking at the ring */
        if (status & (INT_ROK | INT_RER | INT_RXOVW | INT_FOVW)) receive(r);
        if (status & (INT_RXOVW | INT_FOVW)) {
            /* The missed-frame counter also counts what the FIFO lost. */
            r->nif.stats.rx_dropped += inl((u16)(r->io + MPC)) & 0xffffff;
            outl((u16)(r->io + MPC), 0);
        }
        if (status & (INT_TOK | INT_TER)) {
            irqflags_t flags = spin_lock(&r->lock);
            pump(r);
            spin_unlock(&r->lock, flags);
        }
        if (status & INT_LINK) netif_set_link(&r->nif, link_up(r));
    }
    return handled;
}

static int probe(struct pci_device *pdev, const struct pci_id *id)
{
    if (pdev->irq == 0xff || !pdev->bar[0].io || pdev->bar[0].size < 0x100) return -ENXIO;
    struct rtl8139 *r = kzalloc(sizeof(*r));
    if (!r) return -ENOMEM;
    int err = -ENOMEM;
    list_init(&r->txq);
    r->io = (u16)pdev->bar[0].base;
    r->ring = dma_alloc(RING_BYTES, &r->ring_pa);
    r->tx_buf = dma_alloc(TX_SLOTS * TX_BUF, &r->tx_pa);
    if (!r->ring || !r->tx_buf) goto fail;

    pci_enable(pdev, PCI_CMD_IO | PCI_CMD_MASTER);
    outb((u16)(r->io + CONFIG1), 0);            /* power on */
    outb((u16)(r->io + CR), CR_RST);
    err = -EIO;
    for (int i = 0; inb((u16)(r->io + CR)) & CR_RST; i++) {
        if (i == 100) goto fail;
        msleep(1);
    }
    for (u16 i = 0; i < 6; i++) r->nif.mac[i] = inb((u16)(r->io + IDR0 + i));
    outw((u16)(r->io + IMR), 0);
    outw((u16)(r->io + ISR), 0xffff);
    enable(r);

    r->nif.driver = "rtl8139";
    r->nif.priv = r;
    r->nif.transmit = transmit;
    r->nif.link = link_up(r);
    err = netif_register(&r->nif);
    if (err) goto stop;
    err = irq_request(pdev->irq, interrupt, r, "rtl8139");
    if (err) {
        netif_unregister(&r->nif);
        goto stop;
    }
    pdev->priv = r;
    outw((u16)(r->io + IMR), INT_ALL);
    return 0;
stop:
    outb((u16)(r->io + CR), CR_RST);
fail:
    kerr("%02x:%02x.%u: initialisation failed (%d)", pdev->bus, pdev->dev, pdev->fn, err);
    if (r->ring) dma_free(r->ring, RING_BYTES);
    if (r->tx_buf) dma_free(r->tx_buf, TX_SLOTS * TX_BUF);
    kfree(r);
    return err;
}

static const struct pci_id ids[] = {
    PCI_ID(0x10ec, 0x8139),
    PCI_ID(0x1186, 0x1300),     /* D-Link DFE-530TX+ and other relabelled boards */
    PCI_ID(0x1113, 0x1211),
    PCI_ID_END
};
static struct pci_driver rtl8139_driver = {.name = "rtl8139", .ids = ids, .probe = probe};
PCI_DRIVER(rtl8139_driver);
