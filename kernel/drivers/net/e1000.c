/* Intel gigabit Ethernet: 8254x (QEMU "e1000") and 82574L ("e1000e"), which
 * understands the same legacy descriptors.
 *
 * Frames are copied between fixed DMA buffers and packet buffers.  The device
 * never sees kernel heap memory and a full heap only costs received frames. */
#define LOG_CHANNEL "e1000"
#include <arch/io.h>
#include <kernel/irq.h>
#include <kernel/mm.h>
#include <kernel/net.h>
#include <kernel/pci.h>
#include <kernel/time.h>

enum {
    CTRL = 0x0000, STATUS = 0x0008, EERD = 0x0014, FCAL = 0x0028, FCAH = 0x002c, FCT = 0x0030,
    ICR = 0x00c0, ITR = 0x00c4, IMS = 0x00d0, IMC = 0x00d8, RCTL = 0x0100, FCTTV = 0x0170,
    TCTL = 0x0400, TIPG = 0x0410, RDBAL = 0x2800, RDBAH = 0x2804, RDLEN = 0x2808,
    RDH = 0x2810, RDT = 0x2818, RDTR = 0x2820, RADV = 0x282c, TDBAL = 0x3800, TDBAH = 0x3804,
    TDLEN = 0x3808, TDH = 0x3810, TDT = 0x3818, MTA = 0x5200, RAL0 = 0x5400, RAH0 = 0x5404
};
#define CTRL_LRST BIT(3)
#define CTRL_ASDE BIT(5)
#define CTRL_SLU BIT(6)
#define CTRL_ILOS BIT(7)
#define CTRL_RST BIT(26)
#define CTRL_VME BIT(30)
#define CTRL_PHY_RST BIT(31)
#define STATUS_LU BIT(1)
#define RAH_VALID BIT(31)
#define INT_LSC BIT(2)
#define INT_RXDMT0 BIT(4)
#define INT_RXO BIT(6)
#define INT_RXT0 BIT(7)
#define INT_ALL (INT_LSC | INT_RXDMT0 | INT_RXO | INT_RXT0)
#define RCTL_EN BIT(1)
#define RCTL_BAM BIT(15)        /* broadcast */
#define RCTL_SECRC BIT(26)      /* strip the frame check sequence */
#define TCTL_EN BIT(1)
#define TCTL_PSP BIT(3)         /* pad short frames */

struct rx_desc {
    u64 addr;
    u16 length, csum;
    u8 status, errors;
    u16 special;
} __packed;
struct tx_desc {
    u64 addr;
    u16 length;
    u8 cso, cmd, status, css;
    u16 special;
} __packed;
#define DESC_DD 1
#define RX_EOP 2
#define RX_ERRORS 0x97          /* CRC, symbol, sequence, carrier, data */
#define TX_EOP 1
#define TX_IFCS 2
#define TX_RS 8

#define RING 128u               /* descriptors, a multiple of 8 */
#define BUF_SIZE 2048u

struct e1000 {
    struct netif nif;
    volatile u8 *regs;
    volatile struct rx_desc *rx;
    volatile struct tx_desc *tx;
    paddr_t rx_pa, tx_pa, rx_buf_pa, tx_buf_pa;
    u8 *rx_buf, *tx_buf;
    u32 rx_next, tx_next;
    bool rx_skip;               /* inside a frame that is too long */
};

static u32 rd(struct e1000 *e, u32 reg) { return mmio_read32(e->regs + reg); }
static void wr(struct e1000 *e, u32 reg, u32 v) { mmio_write32(e->regs + reg, v); }

static void receive(struct e1000 *e)
{
    u32 budget = RING;
    while (budget-- && (e->rx[e->rx_next].status & DESC_DD)) {
        rmb();
        volatile struct rx_desc *d = &e->rx[e->rx_next];
        bool last = d->status & RX_EOP;
        if (e->rx_skip || !last) {
            if (!e->rx_skip) e->nif.stats.rx_errors++;
            e->rx_skip = !last;
        } else if ((d->errors & RX_ERRORS) || d->length < ETH_HLEN || d->length > BUF_SIZE) {
            e->nif.stats.rx_errors++;
        } else {
            struct pbuf *p = pbuf_alloc(d->length);
            if (p) {
                memcpy(p->data, e->rx_buf + e->rx_next * BUF_SIZE, p->len);
                netif_rx(&e->nif, p);
            } else {
                e->nif.stats.rx_dropped++;
            }
        }
        d->status = 0;
        wmb();
        wr(e, RDT, e->rx_next);         /* the slot belongs to the device again */
        e->rx_next = (e->rx_next + 1) % RING;
    }
}
static bool interrupt(int irq, void *ctx)
{
    struct e1000 *e = ctx;
    u32 cause = rd(e, ICR);             /* reading acknowledges */
    if (!cause || cause == 0xffffffff) return false;
    if (cause & INT_LSC) netif_set_link(&e->nif, rd(e, STATUS) & STATUS_LU);
    if (cause & (INT_RXT0 | INT_RXDMT0 | INT_RXO)) receive(e);
    return true;
}

static int transmit(struct netif *nif, struct pbuf *p)
{
    struct e1000 *e = nif->priv;
    volatile struct tx_desc *d = &e->tx[e->tx_next];
    if (p->len > BUF_SIZE || !(d->status & DESC_DD)) {
        pbuf_free(p);
        return -ENOBUFS;
    }
    memcpy(e->tx_buf + e->tx_next * BUF_SIZE, p->data, p->len);
    d->addr = e->tx_buf_pa + e->tx_next * BUF_SIZE;
    d->length = (u16)p->len;
    d->cso = d->css = 0;
    d->special = 0;
    d->status = 0;
    d->cmd = TX_EOP | TX_IFCS | TX_RS;
    e->tx_next = (e->tx_next + 1) % RING;
    wmb();
    wr(e, TDT, e->tx_next);
    pbuf_free(p);
    return 0;
}
static int open(struct netif *nif)
{
    struct e1000 *e = nif->priv;
    u32 rctl = rd(e, RCTL);
    if (!(rctl & RCTL_EN)) wr(e, RCTL, rctl | RCTL_EN);
    return 0;
}
static void stop(struct netif *nif)
{
    struct e1000 *e = nif->priv;
    wr(e, RCTL, rd(e, RCTL) & ~RCTL_EN);
}

static bool valid_mac(const u8 *mac)
{
    static const u8 zero[6];
    return !(mac[0] & 1) && memcmp(mac, zero, 6);
}
/* The device loads its address from the EEPROM at reset; if that failed, the
 * 8254x can be asked for the words directly. */
static int read_mac(struct e1000 *e, bool is_82574)
{
    u8 *mac = e->nif.mac;
    u32 low = rd(e, RAL0), high = rd(e, RAH0);
    memcpy(mac, &low, 4);
    memcpy(mac + 4, &high, 2);
    if ((high & RAH_VALID) && valid_mac(mac)) return 0;
    for (u32 word = 0; word < 3; word++) {
        wr(e, EERD, word << (is_82574 ? 2 : 8) | 1);
        u32 v = 0, done = is_82574 ? BIT(1) : BIT(4);
        for (int i = 0; i < 1000 && !((v = rd(e, EERD)) & done); i++) udelay(10);
        if (!(v & done)) return -EIO;
        mac[word * 2] = (u8)(v >> 16);
        mac[word * 2 + 1] = (u8)(v >> 24);
    }
    return valid_mac(mac) ? 0 : -EIO;
}

static int start(struct e1000 *e, bool is_82574)
{
    wr(e, IMC, 0xffffffff);
    wr(e, RCTL, 0);
    wr(e, TCTL, 0);
    rd(e, STATUS);
    msleep(10);                 /* let running DMA finish */
    wr(e, CTRL, rd(e, CTRL) | CTRL_RST);
    msleep(10);
    for (int i = 0; rd(e, CTRL) & CTRL_RST; i++) {
        if (i == 100) return -EIO;
        msleep(1);
    }
    wr(e, IMC, 0xffffffff);
    rd(e, ICR);
    u32 ctrl = rd(e, CTRL) & ~(CTRL_LRST | CTRL_ILOS | CTRL_VME | CTRL_PHY_RST);
    wr(e, CTRL, ctrl | CTRL_SLU | CTRL_ASDE);
    int err = read_mac(e, is_82574);
    if (err) return err;

    /* No flow control frames, no multicast. */
    wr(e, FCAL, 0);
    wr(e, FCAH, 0);
    wr(e, FCT, 0);
    wr(e, FCTTV, 0);
    for (u32 i = 0; i < 128; i++) wr(e, MTA + 4 * i, 0);
    u32 low, high = RAH_VALID;
    memcpy(&low, e->nif.mac, 4);
    memcpy(&high, e->nif.mac + 4, 2);
    wr(e, RAL0, low);
    wr(e, RAH0, high);

    for (u32 i = 0; i < RING; i++) {
        e->rx[i].addr = e->rx_buf_pa + i * BUF_SIZE;
        e->tx[i].status = DESC_DD;
    }
    wr(e, RDBAL, (u32)e->rx_pa);
    wr(e, RDBAH, (u32)(e->rx_pa >> 32));
    wr(e, RDLEN, RING * sizeof(struct rx_desc));
    wr(e, RDH, 0);
    wr(e, RDT, RING - 1);
    wr(e, RDTR, 0);
    wr(e, RADV, 0);
    wr(e, TDBAL, (u32)e->tx_pa);
    wr(e, TDBAH, (u32)(e->tx_pa >> 32));
    wr(e, TDLEN, RING * sizeof(struct tx_desc));
    wr(e, TDH, 0);
    wr(e, TDT, 0);
    wr(e, TIPG, 10 | 8 << 10 | 6 << 20);
    wr(e, TCTL, TCTL_EN | TCTL_PSP | 0x0f << 4 | 0x40 << 12);
    /* 2 KiB buffers.  Enabled here already, the stack drops frames while the
     * interface is down: QEMU delivers nothing for a second after RCTL_EN is
     * set, which would otherwise hit the first DHCP exchange. */
    wr(e, RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC);
    wr(e, ITR, 195);            /* at most about 20000 interrupts per second */
    return 0;
}

static void destroy(struct e1000 *e)
{
    if (e->rx) dma_free((void *)e->rx, RING * sizeof(struct rx_desc));
    if (e->tx) dma_free((void *)e->tx, RING * sizeof(struct tx_desc));
    if (e->rx_buf) dma_free(e->rx_buf, RING * BUF_SIZE);
    if (e->tx_buf) dma_free(e->tx_buf, RING * BUF_SIZE);
    if (e->regs) iounmap((void *)e->regs);
    kfree(e);
}
static int probe(struct pci_device *pdev, const struct pci_id *id)
{
    if (pdev->irq == 0xff || pdev->bar[0].io || pdev->bar[0].size < 0x6000) return -ENXIO;
    struct e1000 *e = kzalloc(sizeof(*e));
    if (!e) return -ENOMEM;
    pci_enable(pdev, PCI_CMD_MEMORY | PCI_CMD_MASTER);
    e->regs = pci_iomap(pdev, 0, IOMAP_UC);
    e->rx = dma_alloc(RING * sizeof(struct rx_desc), &e->rx_pa);
    e->tx = dma_alloc(RING * sizeof(struct tx_desc), &e->tx_pa);
    e->rx_buf = dma_alloc(RING * BUF_SIZE, &e->rx_buf_pa);
    e->tx_buf = dma_alloc(RING * BUF_SIZE, &e->tx_buf_pa);
    int err = e->regs && e->rx && e->tx && e->rx_buf && e->tx_buf ? 0 : -ENOMEM;
    if (!err) err = start(e, pdev->device == 0x10d3);
    if (err) goto fail;

    e->nif.driver = "e1000";
    e->nif.priv = e;
    e->nif.transmit = transmit;
    e->nif.open = open;
    e->nif.stop = stop;
    e->nif.link = rd(e, STATUS) & STATUS_LU;
    err = netif_register(&e->nif);
    if (err) goto fail;
    err = irq_request(pdev->irq, interrupt, e, "e1000");
    if (err) {
        netif_unregister(&e->nif);
        goto fail;
    }
    pdev->priv = e;
    wr(e, IMS, INT_ALL);
    netif_set_link(&e->nif, rd(e, STATUS) & STATUS_LU);
    return 0;
fail:
    kerr("%02x:%02x.%u: initialisation failed (%d)", pdev->bus, pdev->dev, pdev->fn, err);
    if (e->regs) wr(e, CTRL, rd(e, CTRL) | CTRL_RST);
    destroy(e);
    return err;
}

static const struct pci_id ids[] = {
    PCI_ID(0x8086, 0x100e),     /* 82540EM: QEMU, VirtualBox, VMware */
    PCI_ID(0x8086, 0x100f),     /* 82545EM */
    PCI_ID(0x8086, 0x1004),     /* 82543GC */
    PCI_ID(0x8086, 0x10d3),     /* 82574L: "e1000e" */
    PCI_ID_END
};
static struct pci_driver e1000_driver = {.name = "e1000", .ids = ids, .probe = probe};
PCI_DRIVER(e1000_driver);
