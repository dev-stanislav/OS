/* UHCI: Intel's host controller interface for USB 1.1.
 *
 * Once per millisecond the controller follows one entry of the frame list
 * through a chain of queue heads (QHs) and carries out the transfer
 * descriptors (TDs, one packet each) that hang below them:
 *
 *     frame list -> every 128 ms -> 64 ms -> ... -> 1 ms -> control -> bulk
 *
 * These are permanent, empty QHs that mark places in the chain.  Each endpoint
 * has a QH of its own, linked behind one of them for as long as the endpoint
 * exists, and an array of TDs.  A long transfer runs in several rounds, each
 * as large as that array; the interrupt handler starts the next one. */
#define LOG_CHANNEL "uhci"
#include "usb_core.h"

#include <arch/io.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/pci.h>
#include <kernel/string.h>
#include <kernel/time.h>

/* --- Registers (I/O ports) ------------------------------------------------------- */
#define USBCMD 0x00
#define CMD_RUN BIT(0)
#define CMD_RESET BIT(1)
#define CMD_CONFIGURED BIT(6)
#define CMD_MAX_PACKET BIT(7)           /* 64 bytes at the end of a frame */
#define USBSTS 0x02
#define STS_INTERRUPT BIT(0)
#define STS_TRANSFER_ERROR BIT(1)
#define STS_RESUME BIT(2)
#define STS_SYSTEM_ERROR BIT(3)
#define STS_PROCESS_ERROR BIT(4)
#define STS_HALTED BIT(5)
#define USBINTR 0x04
#define INTR_ALL 0x0f                   /* errors, resume, completion, short packet */
#define FRNUM 0x06
#define FRBASE 0x08
#define PORTSC(n) (0x10 + 2 * ((n) - 1))
#define PORT_CONNECTED BIT(0)
#define PORT_C_CONNECTION BIT(1)        /* cleared by writing 1 */
#define PORT_ENABLED BIT(2)
#define PORT_C_ENABLED BIT(3)
#define PORT_PRESENT BIT(7)             /* always 1: there is such a port */
#define PORT_LOW_SPEED BIT(8)
#define PORT_RESET BIT(9)
#define PORT_CHANGES (PORT_C_CONNECTION | PORT_C_ENABLED)

#define PCI_LEGACY 0xc0                 /* keyboard emulation by the firmware */

/* --- Shared memory --------------------------------------------------------------- */
#define LINK_END BIT(0)                 /* of link and element pointers */
#define LINK_QH BIT(1)
#define LINK_DEPTH BIT(2)               /* the next TD of this queue in the same frame */

#define TD_LENGTH(status) (((status) + 1) & 0x7ff)      /* 0x7ff means 0 */
#define TD_BITSTUFF BIT(17)
#define TD_TIMEOUT BIT(18)              /* or bad checksum */
#define TD_BABBLE BIT(20)
#define TD_BUFFER BIT(21)
#define TD_STALLED BIT(22)
#define TD_ERRORS (TD_BITSTUFF | TD_TIMEOUT | TD_BABBLE | TD_BUFFER | TD_STALLED)
#define TD_ACTIVE BIT(23)
#define TD_INTERRUPT BIT(24)
#define TD_LOW_SPEED BIT(26)
#define TD_RETRIES (3u << 27)
#define TD_SHORT_PACKET BIT(29)         /* less data than expected ends the queue */
#define PID_IN 0x69u
#define PID_OUT 0xe1u
#define PID_SETUP 0x2du
struct td {
    volatile u32 link, status;
    u32 token, buffer;
};
struct qh {
    volatile u32 link, element;
    u32 __pad[2];
};
_Static_assert(sizeof(struct td) == 16 && sizeof(struct qh) == 16, "hardware format");

#define FRAMES 1024
enum { INTERVALS = 8, SKEL_CONTROL = INTERVALS, SKEL_BULK, SKELS };     /* 1, 2, ... 128 ms */
struct schedule {
    u32 frame[FRAMES];
    struct qh skel[SKELS];
};

struct uhci_ep {
    struct list_node node;              /* behind a skeleton, in schedule order */
    struct usb_device *dev;
    struct usb_endpoint *ep;
    unsigned skel;
    size_t size;                        /* of the memory: a QH, a request, TDs */
    struct qh *qh;
    struct usb_setup *setup;
    struct td *td;
    paddr_t pa;
    u32 capacity;                       /* TDs */
    struct usb_xfer *active;
    bool toggle;                        /* of the next packet */
    bool status_stage;                  /* the last TD of this round is that */
    u32 used, data;                     /* TDs in this round; the first with data */
    u32 offset;                         /* bytes of the transfer in earlier rounds */
};
struct uhci {
    struct usb_hcd hc;
    struct pci_device *pdev;
    u16 io;
    struct schedule *s;
    paddr_t pa;
    list_t endpoints[SKELS];            /* uhci_ep; queue_lock */
};

static void died(struct uhci *u)
{
    outw(u->io + USBCMD, 0);
    outw(u->io + USBINTR, 0);
    pci_write16(u->pdev, 4, pci_read16(u->pdev, 4) & ~PCI_CMD_MASTER);
    usb_hcd_died(&u->hc);
}

/* --- The schedule ---------------------------------------------------------------- */
static paddr_t skel_pa(const struct uhci *u, unsigned i)
{
    return u->pa + offsetof(struct schedule, skel) + i * sizeof(struct qh);
}
static struct qh *previous(struct uhci *u, struct uhci_ep *e)
{
    return e->node.prev == &u->endpoints[e->skel]
               ? &u->s->skel[e->skel] : list_entry(e->node.prev, struct uhci_ep, node)->qh;
}
static void link_queue(struct uhci *u, struct uhci_ep *e)
{
    irqflags_t flags = spin_lock(&u->hc.queue_lock);
    list_push_back(&u->endpoints[e->skel], &e->node);
    struct qh *prev = previous(u, e);
    e->qh->link = prev->link;
    wmb();
    prev->link = (u32)e->pa | LINK_QH;
    spin_unlock(&u->hc.queue_lock, flags);
}
/* Afterwards the controller has no idea of the queue any more. */
static void unlink_queue(struct uhci *u, struct uhci_ep *e)
{
    irqflags_t flags = spin_lock(&u->hc.queue_lock);
    previous(u, e)->link = e->qh->link;
    list_remove(&e->node);
    spin_unlock(&u->hc.queue_lock, flags);
    if (u->hc.dead) return;
    /* It may be working on it in this very frame. */
    u16 frame = inw(u->io + FRNUM);
    for (int i = 0; i < 20 && inw(u->io + FRNUM) == frame; i++) msleep(1);
    if (inw(u->io + FRNUM) == frame && !u->hc.dead) {
        kerr("the frame counter stands still");
        died(u);
    }
}

/* --- Transfers ------------------------------------------------------------------- */
static void put_td(struct uhci_ep *e, u32 pid, bool toggle, paddr_t buffer, u32 length, u32 flags)
{
    struct td *t = &e->td[e->used];
    bool low = e->dev->speed == USB_SPEED_LOW;
    u32 next = (u32)(e->pa + (u32)((u8 *)(t + 1) - (u8 *)e->qh));
    t->link = next | (low || e->ep->type == USB_EP_INTERRUPT ? 0 : LINK_DEPTH);
    t->status = TD_ACTIVE | TD_RETRIES | (low ? TD_LOW_SPEED : 0) | flags;
    t->token = pid | (u32)e->dev->address << 8 | (e->ep->address & 15u) << 15 | (u32)toggle << 19 |
               ((length - 1) & 0x7ff) << 21;
    t->buffer = (u32)buffer;
    e->used++;
}
/* Fill the TDs with as much of the transfer as they hold and start them. */
static void start_round(struct uhci_ep *e, bool setup, bool only_status)
{
    struct usb_xfer *x = e->active;
    bool control = e->ep->type == USB_EP_CONTROL;
    bool in = control ? x->setup.type & USB_DIR_IN : usb_ep_in(e->ep);
    u32 max = e->ep->max_packet, left = x->length - e->offset;
    paddr_t pa = x->length ? virt_to_phys(x->buf) + e->offset : 0;
    e->used = 0;
    if (setup) {
        *e->setup = x->setup;
        put_td(e, PID_SETUP, false, e->pa + (u32)((u8 *)e->setup - (u8 *)e->qh), 8, 0);
        e->toggle = true;
    }
    e->data = e->used;
    if (!only_status && (left || !control)) {
        do {                            /* a transfer of 0 bytes is one packet */
            u32 n = MIN(left, max);
            put_td(e, in ? PID_IN : PID_OUT, e->toggle, pa, n, in ? TD_SHORT_PACKET : 0);
            e->toggle = !e->toggle;
            pa += n, left -= n;
        } while (left && e->used < e->capacity - 1);
    }
    e->status_stage = control && (only_status || !left);
    if (e->status_stage) put_td(e, in && x->length ? PID_OUT : PID_IN, true, 0, 0, 0);
    e->td[e->used - 1].status |= TD_INTERRUPT;
    e->td[e->used - 1].link = LINK_END;
    wmb();
    e->qh->element = (u32)(e->pa + (u32)((u8 *)e->td - (u8 *)e->qh));
}
static int uhci_submit(struct usb_xfer *x)
{
    struct uhci_ep *e = x->ep->hc_priv;
    e->active = x;
    e->offset = 0;
    start_round(e, x->ep->type == USB_EP_CONTROL, false);
    return 0;
}

/* How far has the round come?  Adds up the bytes and corrects the data toggle.
 * Returns -EINPROGRESS, 0 (all of it), 1 (a short packet) or an error. */
static int look(struct uhci_ep *e, u32 *bytes)
{
    *bytes = 0;
    for (u32 i = 0; i < e->used; i++) {
        const struct td *t = &e->td[i];
        u32 status = t->status, n = TD_LENGTH(status);
        bool data = i >= e->data && !(e->status_stage && i == e->used - 1);
        int result = status & TD_ACTIVE ? -EINPROGRESS
                   : status & TD_BABBLE ? -EOVERFLOW
                   : status & (TD_TIMEOUT | TD_BITSTUFF | TD_BUFFER) ? -EIO
                   : status & TD_STALLED ? -EPIPE : 0;
        if (!result && data) {
            *bytes += n;
            result = n < TD_LENGTH(t->token >> 21);
        }
        if (!result) continue;
        /* This packet (unless it was a short one) and all later ones have not
         * been transferred: the next one uses their toggle. */
        if (data) e->toggle = (t->token >> 19 & 1) ^ (result == 1);
        return result;
    }
    return 0;
}
/* queue_lock held. */
static void check(struct uhci *u, struct uhci_ep *e)
{
    struct usb_xfer *x = e->active;
    bool control = e->ep->type == USB_EP_CONTROL, toggle = e->toggle;
    u32 bytes;
    int result = look(e, &bytes);
    if (result == -EINPROGRESS) {
        e->toggle = toggle;
        return;
    }
    if (result == 0) {
        /* The controller writes the QH after the TD: do not get in between. */
        for (int i = 0; i < 100 && !(e->qh->element & LINK_END); i++) udelay(1);
    }
    e->qh->element = LINK_END;
    e->offset += bytes;
    x->actual = e->offset;
    if (result >= 0) {
        bool finished = control ? !result && e->status_stage : result || e->offset >= x->length;
        if (!finished) {
            start_round(e, false, result == 1);
            return;
        }
        result = 0;
    }
    e->active = NULL;
    usb_done(x, result);
}
static bool uhci_irq(int irq, void *ctx)
{
    struct uhci *u = ctx;
    u16 status = inw(u->io + USBSTS);
    if (!(status & ~STS_HALTED) || u->hc.dead) return false;
    outw(u->io + USBSTS, status);
    if (status & (STS_SYSTEM_ERROR | STS_PROCESS_ERROR)) {
        kerr("fatal error, status %04x", status);
        died(u);
        return true;
    }
    irqflags_t flags = spin_lock(&u->hc.queue_lock);
    for (unsigned i = 0; i < SKELS; i++) {
        struct uhci_ep *e;
        list_for_each(e, &u->endpoints[i], node)
            if (e->active) check(u, e);
    }
    spin_unlock(&u->hc.queue_lock, flags);
    usb_giveback(&u->hc);
    return true;
}
static void uhci_cancel(struct usb_xfer *x)
{
    struct uhci_ep *e = x->ep->hc_priv;
    struct uhci *u = x->dev->hc->priv;
    unlink_queue(u, e);
    irqflags_t flags = spin_lock(&u->hc.queue_lock);
    if (e->active) check(u, e);         /* it may have ended just now */
    if (e->active == x) {
        u32 bytes;
        look(e, &bytes);                /* for the data toggle */
        e->qh->element = LINK_END;
        x->actual = e->offset + bytes;
        e->active = NULL;
        usb_done(x, -ECANCELED);
    }
    spin_unlock(&u->hc.queue_lock, flags);
    link_queue(u, e);
}

/* --- Devices and endpoints ------------------------------------------------------- */
static int uhci_ep_add(struct usb_device *dev, struct usb_endpoint *ep)
{
    struct uhci *u = dev->hc->priv;
    if (ep->type == USB_EP_ISOCHRONOUS) return -EOPNOTSUPP;
    struct uhci_ep *e = kzalloc(sizeof(*e));
    if (!e) return -ENOMEM;
    e->size = ep->type == USB_EP_BULK ? 2 * PAGE_SIZE : PAGE_SIZE;
    e->qh = dma_alloc(e->size, &e->pa);
    if (!e->qh) {
        kfree(e);
        return -ENOMEM;
    }
    e->setup = (struct usb_setup *)(e->qh + 1);
    e->td = (struct td *)(e->qh + 2);
    e->capacity = (u32)(e->size / sizeof(struct td)) - 2;
    e->dev = dev;
    e->ep = ep;
    e->qh->element = LINK_END;
    e->skel = ep->type == USB_EP_CONTROL ? SKEL_CONTROL : SKEL_BULK;
    if (ep->type == USB_EP_INTERRUPT)
        for (e->skel = 0; e->skel < INTERVALS - 1 && 2u << e->skel <= ep->interval;) e->skel++;
    ep->hc_priv = e;
    link_queue(u, e);
    return 0;
}
static void uhci_ep_remove(struct usb_device *dev, struct usb_endpoint *ep)
{
    struct uhci_ep *e = ep->hc_priv;
    unlink_queue(dev->hc->priv, e);
    dma_free(e->qh, e->size);
    kfree(e);
    ep->hc_priv = NULL;
}
static int uhci_ep_reset(struct usb_device *dev, struct usb_endpoint *ep)
{
    ((struct uhci_ep *)ep->hc_priv)->toggle = false;
    return 0;
}
static int uhci_device_add(struct usb_device *dev) { return uhci_ep_add(dev, &dev->ep0); }
static void uhci_device_remove(struct usb_device *dev) { uhci_ep_remove(dev, &dev->ep0); }

/* --- Root hub -------------------------------------------------------------------- */
static int uhci_port_state(struct usb_hcd *hc, unsigned port, struct usb_port_state *out)
{
    struct uhci *u = hc->priv;
    u16 sc = inw(u->io + PORTSC(port));
    if (sc & PORT_CHANGES) outw(u->io + PORTSC(port), sc);
    out->connected = sc & PORT_CONNECTED;
    out->enabled = sc & PORT_ENABLED;
    out->resetting = sc & PORT_RESET;
    out->changed = sc & PORT_C_CONNECTION;
    out->speed = sc & PORT_LOW_SPEED ? USB_SPEED_LOW : USB_SPEED_FULL;
    return 0;
}
static int uhci_port_reset(struct usb_hcd *hc, unsigned port)
{
    struct uhci *u = hc->priv;
    outw(u->io + PORTSC(port), PORT_RESET);
    msleep(50);
    outw(u->io + PORTSC(port), 0);
    udelay(10);
    for (int i = 0; i < 10; i++) {      /* enabling may take several attempts */
        outw(u->io + PORTSC(port), PORT_ENABLED | PORT_CHANGES);
        msleep(10);                     /* also the time the device needs */
        u16 sc = inw(u->io + PORTSC(port));
        if (!(sc & PORT_CONNECTED)) return -ENODEV;
        if ((sc & PORT_ENABLED) && !(sc & PORT_CHANGES)) return 0;
    }
    return -EIO;
}
static void uhci_port_disable(struct usb_hcd *hc, unsigned port)
{
    outw(((struct uhci *)hc->priv)->io + PORTSC(port), 0);
}
static const struct usb_hcd_ops uhci_ops = {
    .port_state = uhci_port_state,
    .port_reset = uhci_port_reset,
    .port_disable = uhci_port_disable,
    .device_add = uhci_device_add,
    .device_remove = uhci_device_remove,
    .ep_add = uhci_ep_add,
    .ep_remove = uhci_ep_remove,
    .ep_reset = uhci_ep_reset,
    .submit = uhci_submit,
    .cancel = uhci_cancel,
};

/* --- Start ----------------------------------------------------------------------- */
static void build_schedule(struct uhci *u)
{
    for (unsigned i = 0; i < SKELS; i++) {
        list_init(&u->endpoints[i]);
        u->s->skel[i].element = LINK_END;
        u->s->skel[i].link = LINK_END;
    }
    /* 128 ms -> ... -> 1 ms -> control -> bulk -> end */
    for (unsigned i = 1; i < INTERVALS; i++) u->s->skel[i].link = (u32)skel_pa(u, i - 1) | LINK_QH;
    u->s->skel[0].link = (u32)skel_pa(u, SKEL_CONTROL) | LINK_QH;
    u->s->skel[SKEL_CONTROL].link = (u32)skel_pa(u, SKEL_BULK) | LINK_QH;
    for (unsigned i = 0; i < FRAMES; i++) {
        unsigned skel = MIN((unsigned)__builtin_ctz(i + 1), (unsigned)INTERVALS - 1);
        u->s->frame[i] = (u32)skel_pa(u, skel) | LINK_QH;
    }
}
static int uhci_probe(struct pci_device *pdev, const struct pci_id *id)
{
    if (cmdline_has("nousb")) return -ENODEV;
    if (!pdev->bar[4].io || pdev->bar[4].size < 0x14) return -ENODEV;
    struct uhci *u = kzalloc(sizeof(*u));
    if (!u) return -ENOMEM;
    int error = -ENOMEM;
    u->pdev = pdev;
    u->io = (u16)pdev->bar[4].base;
    u->s = dma_alloc(sizeof(*u->s), &u->pa);
    if (!u->s) goto fail;
    usb_hcd_init(&u->hc, "uhci", &uhci_ops, u);
    u->hc.poll_ms = 250;                /* ports do not raise interrupts */
    pci_enable(pdev, PCI_CMD_IO | PCI_CMD_MASTER);

    pci_write16(pdev, PCI_LEGACY, 0x8f00);      /* no more traps into the firmware */
    outw(u->io + USBINTR, 0);
    outw(u->io + USBCMD, 0);
    msleep(2);
    outw(u->io + USBCMD, CMD_RESET);
    error = -EIO;
    for (int i = 0; i < 20 && (inw(u->io + USBCMD) & CMD_RESET); i++) msleep(1);
    if (inw(u->io + USBCMD) & CMD_RESET) goto fail;
    while (u->hc.ports < 8 && PORTSC(u->hc.ports + 1) + 2u <= pdev->bar[4].size) {
        u16 sc = inw(u->io + PORTSC(u->hc.ports + 1));
        if (!(sc & PORT_PRESENT) || sc == 0xffff) break;
        u->hc.ports++;
    }
    if (!u->hc.ports) goto fail;

    build_schedule(u);
    outl(u->io + FRBASE, (u32)u->pa);
    outw(u->io + FRNUM, 0);
    outw(u->io + USBSTS, 0xffff);
    if ((error = irq_request(pdev->irq, uhci_irq, u, "uhci"))) goto fail;
    pci_write16(pdev, PCI_LEGACY, 0x2000);      /* interrupts to the PCI line */
    outw(u->io + USBINTR, INTR_ALL);
    outw(u->io + USBCMD, CMD_RUN | CMD_CONFIGURED | CMD_MAX_PACKET);
    pdev->priv = u;
    kinfo("UHCI, %u ports, irq %u", u->hc.ports, pdev->irq);
    return usb_hcd_register(&u->hc);
fail:
    kerr("%02x:%02x.%u: does not start: error %d", pdev->bus, pdev->dev, pdev->fn, -error);
    if (u->s) dma_free(u->s, sizeof(*u->s));
    kfree(u);
    return error;
}
static const struct pci_id uhci_ids[] = {PCI_CLASS(0x0c, 0x03, 0x00), PCI_ID_END};
static struct pci_driver uhci_driver = {.name = "uhci", .ids = uhci_ids, .probe = uhci_probe};
PCI_DRIVER(uhci_driver);
