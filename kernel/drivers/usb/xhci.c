/* xHCI: the host controller interface of USB 3, which also runs USB 2 and 1.
 *
 * Software and controller share rings of 16-byte TRBs.  Whoever produces an
 * entry sets its cycle bit, whose meaning flips on every lap, so the consumer
 * sees where to stop.  There is one ring for commands, one for events and one
 * for each endpoint.  Every endpoint has at most one transfer in progress.
 *
 * Commands run in thread context, one at a time, under hc->lock.  An endpoint
 * that ran into an error needs commands to go on, so the interrupt handler
 * leaves it to a work item. */
#define LOG_CHANNEL "xhci"
#include "usb_core.h"

#include <arch/io.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/pci.h>
#include <kernel/string.h>
#include <kernel/time.h>

/* --- Registers ------------------------------------------------------------------- */
#define CAP_VERSION 0x00                /* length (8), version (16) */
#define CAP_HCSPARAMS1 0x04
#define CAP_HCSPARAMS2 0x08
#define CAP_HCCPARAMS1 0x10
#define CAP_DBOFF 0x14
#define CAP_RTSOFF 0x18

#define OP_USBCMD 0x00
#define CMD_RUN BIT(0)
#define CMD_RESET BIT(1)
#define CMD_INTERRUPTS BIT(2)
#define CMD_SYSTEM_ERRORS BIT(3)
#define OP_USBSTS 0x04
#define STS_HALTED BIT(0)
#define STS_SYSTEM_ERROR BIT(2)
#define STS_EVENT BIT(3)
#define STS_NOT_READY BIT(11)
#define STS_ERROR BIT(12)
#define OP_PAGESIZE 0x08
#define OP_CRCR 0x18
#define CRCR_ABORT BIT(2)
#define CRCR_RUNNING BIT(3)
#define OP_DCBAAP 0x30
#define OP_CONFIG 0x38
#define OP_PORTSC(n) (0x400 + 0x10 * ((n) - 1))

#define RT_IMAN 0x20
#define IMAN_PENDING BIT(0)
#define IMAN_ENABLE BIT(1)
#define RT_IMOD 0x24
#define RT_ERSTSZ 0x28
#define RT_ERSTBA 0x30
#define RT_ERDP 0x38
#define ERDP_BUSY BIT(3)

#define PORT_CONNECTED BIT(0)
#define PORT_ENABLED BIT(1)             /* writing 1 disables! */
#define PORT_OVERCURRENT BIT(3)
#define PORT_RESET BIT(4)
#define PORT_LINK(sc) ((sc) >> 5 & 15)
#define LINK_INACTIVE 6
#define LINK_COMPLIANCE 10
#define PORT_POWER BIT(9)
#define PORT_SPEED(sc) ((sc) >> 10 & 15)
#define PORT_C_CONNECTION BIT(17)
#define PORT_C_WARM_RESET BIT(19)
#define PORT_C_RESET BIT(21)
#define PORT_CHANGES (0x7fu << 17)      /* cleared by writing 1 */
#define PORT_WARM_RESET BIT(31)
/* What a write must repeat so that nothing changes by accident. */
#define PORT_KEEP (BIT(3) | 15u << 5 | BIT(9) | 15u << 10 | 3u << 14 | 7u << 25)

#define XCAP_LEGACY 1
#define XCAP_PROTOCOL 2
#define LEGACY_BIOS BIT(16)
#define LEGACY_OS BIT(24)
/* Of the control register behind it: bits to keep, events to acknowledge. */
#define LEGACY_KEEP (7u << 1 | 0xffu << 5 | 7u << 17)
#define LEGACY_EVENTS (7u << 29)

/* --- Shared memory --------------------------------------------------------------- */
struct trb {
    u64 param;
    u32 status, control;
};
#define TRB_CYCLE BIT(0)
#define TRB_TOGGLE BIT(1)               /* link: the next lap begins */
#define TRB_SHORT_EVENT BIT(2)
#define TRB_CHAIN BIT(4)
#define TRB_EVENT BIT(5)                /* interrupt on completion */
#define TRB_IMMEDIATE BIT(6)
#define TRB_BSR BIT(9)
#define TRB_IN BIT(16)
#define TRB_TYPE(t) ((u32)(t) << 10)
#define TRB_TYPE_OF(c) ((c) >> 10 & 63)
#define TRB_ENDPOINT(dci) ((u32)(dci) << 16)
#define TRB_SLOT(id) ((u32)(id) << 24)
enum {
    T_NORMAL = 1, T_SETUP, T_DATA, T_STATUS, T_LINK = 6,
    T_ENABLE_SLOT = 9, T_DISABLE_SLOT, T_ADDRESS_DEVICE, T_CONFIGURE_ENDPOINT, T_EVALUATE_CONTEXT,
    T_RESET_ENDPOINT, T_STOP_ENDPOINT, T_SET_DEQUEUE,
    T_TRANSFER_EVENT = 32, T_COMMAND_EVENT, T_PORT_EVENT, T_HOST_EVENT = 37
};
enum {                                  /* completion codes */
    C_SUCCESS = 1, C_BABBLE = 3, C_TRANSACTION = 4, C_STALL = 6, C_RESOURCES = 7, C_BANDWIDTH = 8,
    C_NO_SLOTS = 9, C_SHORT = 13, C_CONTEXT_STATE = 19, C_RING_STOPPED = 24, C_STOPPED = 26,
    C_STOPPED_INVALID = 27, C_STOPPED_SHORT = 28, C_BANDWIDTH2 = 35
};
#define RING_TRBS (PAGE_SIZE / sizeof(struct trb))
#define RING_LAST (RING_TRBS - 1)       /* always a link back to the start */
#define TRB_MAX_BYTES 65536u            /* and none may cross such a boundary */

struct event_segment {
    u64 base;
    u32 size, reserved;
};
enum { EP_DISABLED, EP_RUNNING, EP_HALTED, EP_STOPPED, EP_ERROR };

struct ring {
    struct trb *trb;
    paddr_t pa;
    u32 next, cycle;
};
struct xhci_slot;
struct xhci_ep {
    struct xhci_slot *slot;
    struct usb_endpoint *ep;
    u32 dci;                            /* device context index: 1, 2 * n + in */
    struct ring ring;
    struct usb_xfer *active;
    u32 first, last;                    /* its TRBs */
    u32 data;                           /* the first one with data */
    bool data_ended;                    /* control: `actual` is known */
    int error;                          /* it failed, the endpoint needs help */
    struct list_node broken;
};
struct xhci_slot {
    struct xhci *x;
    struct usb_device *dev;
    u8 id;
    u8 *context;
    paddr_t context_pa;
    struct xhci_ep *ep[32];             /* by DCI */
};
struct xhci {
    struct usb_hcd hc;
    struct pci_device *pdev;
    u8 *cap, *op, *rt, *db;
    u32 version, slots, context_size;
    bool port_usb3[256];
    u8 port_type[256];                  /* slot type for devices there */
    u64 *contexts;                      /* DCBAA: device contexts by slot */
    paddr_t contexts_pa;
    struct ring commands;
    struct trb *events;
    paddr_t events_pa;
    u32 event_next, event_cycle;
    struct event_segment *segment;
    paddr_t segment_pa;
    u8 *input;                          /* input context, under hc.lock */
    paddr_t input_pa;
    struct waitq command_wait;
    paddr_t command_pa;                 /* the one that is running */
    volatile u32 command_code;          /* 0 = not yet */
    u32 command_slot;
    struct xhci_slot *slot[256];
    list_t broken;                      /* xhci_ep, under queue_lock */
    struct work recovery;
};

static u32 rd(const u8 *base, u32 offset) { return mmio_read32(base + offset); }
static void wr(u8 *base, u32 offset, u32 v) { mmio_write32(base + offset, v); }
static void wr64(u8 *base, u32 offset, u64 v)
{
    wr(base, offset, (u32)v);
    wr(base, offset + 4, (u32)(v >> 32));
}
/* Polls until (register & mask) == value. */
static bool wait_for(const u8 *base, u32 offset, u32 mask, u32 value, u32 ms)
{
    u64 deadline = ktime_ns() + ms * NSEC_PER_MSEC;
    while ((rd(base, offset) & mask) != value) {
        if (ktime_ns() >= deadline) return (rd(base, offset) & mask) == value;
        msleep(1);
    }
    return true;
}
static void doorbell(struct xhci *x, u32 slot, u32 target)
{
    mb();                               /* the ring first */
    wr(x->db, slot * 4, target);
}
/* The controller cannot be trusted any more: cut it off from memory. */
static void died(struct xhci *x)
{
    wr(x->op, OP_USBCMD, 0);
    pci_write16(x->pdev, 4, pci_read16(x->pdev, 4) & ~PCI_CMD_MASTER);
    usb_hcd_died(&x->hc);
    waitq_wake_all(&x->command_wait);
}

/* --- Rings ----------------------------------------------------------------------- */
static int ring_init(struct ring *r)
{
    if (!r->trb) r->trb = dma_alloc(PAGE_SIZE, &r->pa);
    if (!r->trb) return -ENOMEM;
    memset(r->trb, 0, PAGE_SIZE);
    r->next = 0;
    r->cycle = 1;
    return 0;
}
static void ring_free(struct ring *r)
{
    if (r->trb) dma_free(r->trb, PAGE_SIZE);
    r->trb = NULL;
}
static paddr_t ring_position(const struct ring *r) { return r->pa + r->next * sizeof(struct trb); }
static void link_back(struct ring *r, u32 index)
{
    r->trb[index].param = r->pa;
    r->trb[index].status = 0;
    wmb();
    r->trb[index].control = TRB_TYPE(T_LINK) | TRB_TOGGLE | r->cycle;
}

/* --- Commands -------------------------------------------------------------------- */
/* Returns the completion code or a negative error; hc.lock held. */
static int command(struct xhci *x, u32 type, u64 param, u32 control)
{
    struct ring *r = &x->commands;
    if (x->hc.dead) return -ENODEV;
    struct trb *t = &r->trb[r->next];
    x->command_pa = ring_position(r);
    x->command_code = 0;
    t->param = param;
    t->status = 0;
    wmb();
    t->control = TRB_TYPE(type) | control | r->cycle;
    if (++r->next == RING_LAST) {
        link_back(r, RING_LAST);
        r->next = 0;
        r->cycle ^= 1;
    }
    doorbell(x, 0, 0);
    if (!wait_event_timeout_nointr(&x->command_wait, x->command_code || x->hc.dead,
                                   5 * NSEC_PER_SEC))
        return x->command_code ? (int)x->command_code : -ENODEV;
    /* Usually a device that does not answer to "set address". */
    kdebug("command %u timed out", type);
    wr64(x->op, OP_CRCR, CRCR_ABORT);
    if (!wait_for(x->op, OP_CRCR, CRCR_RUNNING, 0, 5000)) {
        died(x);
        return -ENODEV;
    }
    return -ETIMEDOUT;
}
static int to_errno(int code)
{
    switch (code) {
    case C_SUCCESS: case C_SHORT: return 0;
    case C_STALL: return -EPIPE;
    case C_BABBLE: return -EOVERFLOW;
    case C_RESOURCES: case C_NO_SLOTS: case C_BANDWIDTH: case C_BANDWIDTH2: return -ENOSPC;
    default: return code < 0 ? code : -EIO;
    }
}

/* --- Contexts -------------------------------------------------------------------- */
static u32 *input_context(struct xhci *x, u32 index)    /* 0: control, 1: slot, 1 + dci */
{
    return (u32 *)(x->input + index * x->context_size);
}
static u32 *device_context(struct xhci_slot *s, u32 index)      /* 0: slot, dci */
{
    return (u32 *)(s->context + index * s->x->context_size);
}
static u32 endpoint_state(struct xhci_ep *e)
{
    rmb();
    return *(volatile u32 *)device_context(e->slot, e->dci) & 7;
}
/* Starts an input context that changes the slot (it must always be there when
 * endpoints come and go) and says how many contexts are valid afterwards. */
static u32 *begin_input(struct xhci_slot *s, u32 drop, u32 add)
{
    struct xhci *x = s->x;
    memset(x->input, 0, 33 * x->context_size);
    input_context(x, 0)[0] = drop;
    input_context(x, 0)[1] = add | BIT(0);
    u32 *slot = input_context(x, 1), entries = 1;
    memcpy(slot, device_context(s, 0), 32);
    for (u32 dci = 2; dci < 32; dci++)
        if (s->ep[dci] && (!(drop & BIT(dci)) || (add & BIT(dci)))) entries = dci;
    slot[0] = (slot[0] & 0x07ffffff) | entries << 27;
    slot[3] = 0;
    return slot;
}
static u32 interval_code(const struct usb_device *dev, const struct usb_endpoint *ep)
{
    if (ep->type != USB_EP_INTERRUPT && ep->type != USB_EP_ISOCHRONOUS) return 0;
    if (dev->speed >= USB_SPEED_HIGH) return ep->interval - 1u;         /* 2^n * 125 us */
    if (ep->type == USB_EP_ISOCHRONOUS) return ep->interval + 2u;
    u32 code = 3;                       /* 2^3 * 125 us = 1 ms */
    while (code < 10 && 2u << (code - 3) <= ep->interval) code++;
    return code;
}
static void fill_endpoint(struct xhci_ep *e)
{
    const struct usb_endpoint *ep = e->ep;
    u32 *c = input_context(e->slot->x, 1 + e->dci);
    u32 type = ep->type == USB_EP_CONTROL ? 4 : ep->type + (usb_ep_in(ep) ? 4 : 0);
    bool periodic = ep->type == USB_EP_INTERRUPT || ep->type == USB_EP_ISOCHRONOUS;
    u32 payload = periodic ? ep->bytes_per_interval : 0;
    paddr_t dequeue = ring_position(&e->ring);
    c[0] = interval_code(e->slot->dev, ep) << 16;
    c[1] = (ep->type == USB_EP_ISOCHRONOUS ? 0 : 3u << 1) | type << 3 | (u32)ep->burst << 8 |
           (u32)ep->max_packet << 16;
    c[2] = (u32)dequeue | e->ring.cycle;
    c[3] = (u32)((u64)dequeue >> 32);
    c[4] = (ep->type == USB_EP_CONTROL ? 8 : periodic ? payload : 3072) | payload << 16;
}

/* --- Endpoints that stop --------------------------------------------------------- */
static u32 target(const struct xhci_ep *e) { return TRB_SLOT(e->slot->id) | TRB_ENDPOINT(e->dci); }
/* Afterwards the controller leaves the ring alone until the next doorbell. */
static int stop(struct xhci_ep *e)
{
    struct xhci *x = e->slot->x;
    int code = -EIO;
    for (int i = 0; i < 4; i++) {
        u32 state = endpoint_state(e);
        if (state != EP_RUNNING && state != EP_HALTED) return 0;
        code = command(x, state == EP_HALTED ? T_RESET_ENDPOINT : T_STOP_ENDPOINT, 0, target(e));
        if (code == C_SUCCESS) return 0;
        if (code != C_CONTEXT_STATE) break;     /* else it just changed: look again */
    }
    return code < 0 ? code : -EIO;
}
/* Forget everything on the ring and go on behind it. */
static int skip(struct xhci_ep *e)
{
    int error = stop(e);
    if (error) return error;
    return to_errno(command(e->slot->x, T_SET_DEQUEUE, ring_position(&e->ring) | e->ring.cycle,
                            target(e)));
}
/* End the active transfer whatever the endpoint is doing; hc.lock held. */
static void abandon(struct xhci_ep *e, struct usb_xfer *x, int status)
{
    struct xhci *xhci = e->slot->x;
    int error = skip(e);
    if (error && !xhci->hc.dead) {
        kerr("cannot stop endpoint %u of slot %u: error %d", e->dci, e->slot->id, -error);
        died(xhci);
    }
    irqflags_t flags = spin_lock(&xhci->hc.queue_lock);
    list_remove(&e->broken);
    e->error = 0;
    if (e->active == x) {
        e->active = NULL;
        usb_done(x, status);
    }
    spin_unlock(&xhci->hc.queue_lock, flags);
}
static void recover(struct work *work)
{
    struct xhci *x = container_of(work, struct xhci, recovery);
    mutex_lock(&x->hc.lock);
    for (;;) {
        irqflags_t flags = spin_lock(&x->hc.queue_lock);
        struct list_node *node = list_pop_front(&x->broken);
        spin_unlock(&x->hc.queue_lock, flags);
        if (!node) break;
        struct xhci_ep *e = list_entry(node, struct xhci_ep, broken);
        abandon(e, e->active, e->error);
    }
    mutex_unlock(&x->hc.lock);
    usb_giveback(&x->hc);
}
static void xhci_cancel(struct usb_xfer *x)
{
    struct xhci_ep *e = x->ep->hc_priv;
    struct xhci *xhci = e->slot->x;
    if (e->error) {                     /* before recover() came round to it */
        abandon(e, x, e->error);
        return;
    }
    int error = stop(e);
    irqflags_t flags = spin_lock(&xhci->hc.queue_lock);
    bool ended = e->active != x;
    /* It ended by itself.  Stopping hit the next transfer: let that go on. */
    if (ended && e->active && !e->error && !error) doorbell(xhci, e->slot->id, e->dci);
    spin_unlock(&xhci->hc.queue_lock, flags);
    if (!ended) abandon(e, x, -ECANCELED);
}

/* --- Transfers ------------------------------------------------------------------- */
/* Pieces needed for a buffer: none may cross a 64 KiB boundary. */
static u32 pieces(paddr_t pa, u32 length)
{
    u32 offset = (u32)pa & (TRB_MAX_BYTES - 1);
    return length ? (offset + length + TRB_MAX_BYTES - 1) / TRB_MAX_BYTES : 1;
}
/* Packets (1.0: after this piece; before: KiB from here on) still to come. */
static u32 td_size(const struct xhci *x, u32 left, u32 piece, u32 max_packet)
{
    u32 n = x->version >= 0x100 ? DIV_ROUND_UP(left - piece, max_packet) : left >> 10;
    return left == piece ? 0 : MIN(n, 31u) << 17;
}
static int xhci_submit(struct usb_xfer *x)
{
    struct xhci_ep *e = x->ep->hc_priv;
    struct xhci *xhci = e->slot->x;
    struct ring *r = &e->ring;
    bool control = x->ep->type == USB_EP_CONTROL;
    bool in = control ? x->setup.type & USB_DIR_IN : usb_ep_in(x->ep);
    paddr_t pa = x->length ? virt_to_phys(x->buf) : 0;
    u32 parts = control && !x->length ? 0 : pieces(pa, x->length);
    u32 count = parts + (control ? 2 : 0);
    if (xhci->hc.dead) return -ENODEV;
    if (count > RING_LAST) return -EINVAL;

    /* A transfer never wraps: when it does not fit, the lap ends early.  Give
     * the entries that are skipped the cycle bit of this lap, or they would
     * look valid in the next one. */
    u32 link = RING_TRBS;
    if (r->next + count > RING_LAST) {
        link = r->next;
        for (u32 i = link + 1; i < RING_TRBS; i++) r->trb[i] = (struct trb){.control = r->cycle};
        r->next = 0;
        r->cycle ^= 1;
    }
    struct trb *first = &r->trb[r->next], *t = first;
    u32 cycle = r->cycle, hold = r->cycle ^ 1;  /* the first entry becomes valid last */
    e->first = r->next;
    e->data = r->next + (control ? 1 : 0);
    if (control) {
        u32 stage = !x->length ? 0 : in ? 3u << 16 : 2u << 16;
        memcpy(&t->param, &x->setup, 8);
        t->status = 8;
        t++->control = TRB_TYPE(T_SETUP) | TRB_IMMEDIATE | stage | hold;
        hold = cycle;
    }
    for (u32 left = x->length, i = 0; i < parts; i++) {
        u32 n = MIN(left, TRB_MAX_BYTES - (u32)(pa & (TRB_MAX_BYTES - 1)));
        bool last = i == parts - 1;
        t->param = pa;
        t->status = n | td_size(xhci, left, n, x->ep->max_packet);
        u32 type = control && !i ? TRB_TYPE(T_DATA) | (in ? TRB_IN : 0) : TRB_TYPE(T_NORMAL);
        t++->control = type | (in ? TRB_SHORT_EVENT : 0) | (last ? 0 : TRB_CHAIN) |
                       (last && !control ? TRB_EVENT : 0) | hold;
        hold = cycle;
        pa += n, left -= n;
    }
    if (control) {
        t->param = 0;
        t->status = 0;
        t++->control = TRB_TYPE(T_STATUS) | (in && x->length ? 0 : TRB_IN) | TRB_EVENT | cycle;
    }
    r->next += count;
    e->last = r->next - 1;
    e->data_ended = false;
    e->active = x;
    wmb();
    first->control ^= TRB_CYCLE;
    if (link < RING_TRBS) {
        wmb();
        r->cycle ^= 1;                  /* the link still belongs to the old lap */
        link_back(r, link);
        r->cycle ^= 1;
    }
    if (r->next == RING_LAST) {
        link_back(r, RING_LAST);
        r->next = 0;
        r->cycle ^= 1;
    }
    doorbell(xhci, e->slot->id, e->dci);
    return 0;
}

/* Bytes that arrived when the controller stopped in entry `index`. */
static u32 transferred(const struct xhci_ep *e, u32 index, u32 residue)
{
    u32 n = 0;
    for (u32 i = e->data; i <= index; i++) n += e->ring.trb[i].status & 0x1ffff;
    return n - MIN(n, residue);
}
static void transfer_event(struct xhci *x, const struct trb *event)     /* queue_lock held */
{
    u32 code = event->status >> 24, residue = event->status & 0xffffff;
    struct xhci_slot *s = x->slot[event->control >> 24];
    struct xhci_ep *e = s ? s->ep[event->control >> 16 & 31] : NULL;
    struct usb_xfer *t = e ? e->active : NULL;
    if (!t || e->error) return;
    if (code == C_STOPPED || code == C_STOPPED_INVALID || code == C_STOPPED_SHORT) return;

    u64 offset = event->param - e->ring.pa;
    u32 index = offset < PAGE_SIZE ? (u32)offset / sizeof(struct trb) : RING_TRBS;
    bool mine = index >= e->first && index <= e->last, control = e->ep->type == USB_EP_CONTROL;
    if (code == C_SUCCESS || code == C_SHORT) {
        /* Some controllers report the end of a short transfer twice. */
        if (!mine) return;
        if (control && index < e->last) {       /* the status stage follows */
            t->actual = transferred(e, index, residue);
            e->data_ended = true;
            return;
        }
        if (!control) t->actual = transferred(e, index, residue);
        else if (!e->data_ended) t->actual = t->length;
        e->active = NULL;
        usb_done(t, 0);
        return;
    }
    kdebug("slot %u endpoint %u: completion code %u", e->slot->id, e->dci, code);
    if (mine && index >= e->data && !(control && index == e->last))
        t->actual = transferred(e, index, residue);
    e->error = to_errno((int)code);
    list_push_back(&x->broken, &e->broken);
    work_queue(&x->recovery);
}

/* --- Events ---------------------------------------------------------------------- */
static void handle_events(struct xhci *x)       /* queue_lock held */
{
    for (;;) {
        const struct trb *event = &x->events[x->event_next];
        u32 control = *(const volatile u32 *)&event->control;
        if ((control & TRB_CYCLE) != x->event_cycle) break;
        rmb();
        switch (TRB_TYPE_OF(control)) {
        case T_TRANSFER_EVENT: transfer_event(x, event); break;
        case T_COMMAND_EVENT:
            if (event->status >> 24 == C_RING_STOPPED || event->param != x->command_pa) break;
            x->command_slot = control >> 24;
            x->command_code = event->status >> 24;
            waitq_wake_all(&x->command_wait);
            break;
        case T_PORT_EVENT: usb_root_changed(&x->hc); break;
        case T_HOST_EVENT: kwarn("host controller event %u", event->status >> 24); break;
        }
        if (++x->event_next == RING_TRBS) {
            x->event_next = 0;
            x->event_cycle ^= 1;
        }
    }
    wr64(x->rt, RT_ERDP, (x->events_pa + x->event_next * sizeof(struct trb)) | ERDP_BUSY);
}
static bool xhci_irq(int irq, void *ctx)
{
    struct xhci *x = ctx;
    u32 status = rd(x->op, OP_USBSTS);
    if (x->hc.dead) return false;
    if (status == ~0u || (status & (STS_SYSTEM_ERROR | STS_ERROR))) {
        kerr("fatal error, status %08x", status);
        died(x);
        return true;
    }
    u32 iman = rd(x->rt, RT_IMAN);
    if (!(status & STS_EVENT) && !(iman & IMAN_PENDING)) return false;
    wr(x->op, OP_USBSTS, STS_EVENT);
    wr(x->rt, RT_IMAN, IMAN_PENDING | IMAN_ENABLE);
    irqflags_t flags = spin_lock(&x->hc.queue_lock);
    handle_events(x);
    spin_unlock(&x->hc.queue_lock, flags);
    usb_giveback(&x->hc);
    return true;
}

/* --- Devices and endpoints ------------------------------------------------------- */
static struct xhci_ep *endpoint_alloc(struct xhci_slot *s, struct usb_endpoint *ep)
{
    struct xhci_ep *e = kzalloc(sizeof(*e));
    if (!e || ring_init(&e->ring)) {
        kfree(e);
        return NULL;
    }
    e->slot = s;
    e->ep = ep;
    e->dci = ep->type == USB_EP_CONTROL ? 1 : (ep->address & 15) * 2u + (usb_ep_in(ep) ? 1 : 0);
    list_init(&e->broken);
    return e;
}
static void endpoint_free(struct xhci_ep *e)
{
    struct xhci *x = e->slot->x;
    irqflags_t flags = spin_lock(&x->hc.queue_lock);
    e->slot->ep[e->dci] = NULL;
    e->ep->hc_priv = NULL;
    list_remove(&e->broken);
    spin_unlock(&x->hc.queue_lock, flags);
    ring_free(&e->ring);
    kfree(e);
}
/* Changes the set of endpoints: bit masks of context indexes. */
static int configure(struct xhci_slot *s, u32 drop, u32 add)
{
    begin_input(s, drop, add);
    for (u32 dci = 2; dci < 32; dci++)
        if (add & BIT(dci)) fill_endpoint(s->ep[dci]);
    return to_errno(command(s->x, T_CONFIGURE_ENDPOINT, s->x->input_pa, TRB_SLOT(s->id)));
}
static int xhci_ep_add(struct usb_device *dev, struct usb_endpoint *ep)
{
    struct xhci_slot *s = dev->hc_priv;
    struct xhci_ep *e = endpoint_alloc(s, ep);
    if (!e) return -ENOMEM;
    s->ep[e->dci] = e;
    ep->hc_priv = e;
    int error = configure(s, 0, BIT(e->dci));
    if (error) endpoint_free(e);
    return error;
}
static void xhci_ep_remove(struct usb_device *dev, struct usb_endpoint *ep)
{
    struct xhci_ep *e = ep->hc_priv;
    int error = stop(e);
    if (!error) error = configure(e->slot, BIT(e->dci), 0);
    if (error && !e->slot->x->hc.dead) {
        kerr("cannot remove endpoint %u of slot %u: error %d", e->dci, e->slot->id, -error);
        died(e->slot->x);
    }
    endpoint_free(e);
}
/* Taking the endpoint out and putting it back is the only way to have it
 * start with data toggle 0 when it was not halted. */
static int xhci_ep_reset(struct usb_device *dev, struct usb_endpoint *ep)
{
    struct xhci_ep *e = ep->hc_priv;
    int error = stop(e);
    if (error) return error;
    ring_init(&e->ring);
    return configure(e->slot, BIT(e->dci), BIT(e->dci));
}

static int xhci_device_add(struct usb_device *dev)
{
    struct xhci *x = dev->hc->priv;
    struct xhci_slot *s = kzalloc(sizeof(*s));
    if (!s) return -ENOMEM;
    s->x = x;
    s->dev = dev;
    s->context = dma_alloc(PAGE_SIZE, &s->context_pa);
    s->ep[1] = endpoint_alloc(s, &dev->ep0);
    int error = s->context && s->ep[1] ? 0 : -ENOMEM;
    if (!error)
        error = to_errno(command(x, T_ENABLE_SLOT, 0, TRB_ENDPOINT(x->port_type[dev->root_port])));
    if (!error && (!x->command_slot || x->command_slot > x->slots || x->slot[x->command_slot]))
        error = -EIO;
    if (error) {
        if (s->context) dma_free(s->context, PAGE_SIZE);
        if (s->ep[1]) endpoint_free(s->ep[1]);
        kfree(s);
        return error;
    }
    s->id = (u8)x->command_slot;
    x->contexts[s->id] = s->context_pa;
    irqflags_t flags = spin_lock(&x->hc.queue_lock);
    x->slot[s->id] = s;
    spin_unlock(&x->hc.queue_lock, flags);
    dev->hc_priv = s;
    dev->ep0.hc_priv = s->ep[1];
    return 0;
}
static void xhci_device_remove(struct usb_device *dev)
{
    struct xhci_slot *s = dev->hc_priv;
    struct xhci *x = s->x;
    int code = command(x, T_DISABLE_SLOT, 0, TRB_SLOT(s->id));
    if (code != C_SUCCESS && !x->hc.dead) {
        kerr("cannot remove slot %u: code %d", s->id, code);
        died(x);
    }
    x->contexts[s->id] = 0;
    irqflags_t flags = spin_lock(&x->hc.queue_lock);
    x->slot[s->id] = NULL;
    spin_unlock(&x->hc.queue_lock, flags);
    endpoint_free(s->ep[1]);
    dma_free(s->context, PAGE_SIZE);
    kfree(s);
    dev->hc_priv = NULL;
}
static int xhci_device_address(struct usb_device *dev)
{
    static const u8 speeds[] = {2, 1, 3, 4, 5};         /* low, full, high, super, super+ */
    struct xhci_slot *s = dev->hc_priv;
    struct xhci *x = s->x;
    u32 *slot = begin_input(s, 0, BIT(1));
    slot[0] = (dev->route & 0xfffff) | (u32)speeds[dev->speed] << 20 | 1u << 27;
    slot[1] = (u32)dev->root_port << 16;
    if (dev->tt) {
        const struct xhci_slot *hub = dev->tt->hc_priv;
        slot[2] = hub->id | (u32)dev->tt_port << 8;
    }
    fill_endpoint(s->ep[1]);
    int error = to_errno(command(x, T_ADDRESS_DEVICE, x->input_pa, TRB_SLOT(s->id)));
    if (!error) dev->address = device_context(s, 0)[3] & 0xff;
    return error;
}
static int xhci_ep0_update(struct usb_device *dev)
{
    struct xhci_slot *s = dev->hc_priv;
    struct xhci *x = s->x;
    begin_input(s, 0, BIT(1));
    input_context(x, 0)[1] = BIT(1);    /* only the endpoint */
    fill_endpoint(s->ep[1]);
    return to_errno(command(x, T_EVALUATE_CONTEXT, x->input_pa, TRB_SLOT(s->id)));
}
static int xhci_hub_update(struct usb_device *dev, unsigned ports, unsigned think_time)
{
    struct xhci_slot *s = dev->hc_priv;
    u32 *slot = begin_input(s, 0, 0);
    slot[0] |= BIT(26);                 /* a hub; one translator for all its ports */
    slot[1] = (slot[1] & 0xffffff) | ports << 24;
    slot[2] |= think_time << 16;
    return to_errno(command(s->x, T_CONFIGURE_ENDPOINT, s->x->input_pa, TRB_SLOT(s->id)));
}

/* --- Root hub -------------------------------------------------------------------- */
/* A USB 3 link that lost its way comes back only with a warm reset. */
static bool link_stuck(const struct xhci *x, unsigned port, u32 sc)
{
    u32 link = PORT_LINK(sc);
    return x->port_usb3[port] && !(sc & PORT_RESET) &&
           (link == LINK_INACTIVE || link == LINK_COMPLIANCE);
}
static int xhci_port_state(struct usb_hcd *hc, unsigned port, struct usb_port_state *out)
{
    struct xhci *x = hc->priv;
    u32 sc = rd(x->op, OP_PORTSC(port)), speed = PORT_SPEED(sc);
    if (sc == ~0u) return -ENODEV;
    wr(x->op, OP_PORTSC(port), (sc & PORT_KEEP) | (sc & PORT_CHANGES));
    if (!(sc & PORT_CONNECTED) && link_stuck(x, port, sc))      /* the end is an event */
        wr(x->op, OP_PORTSC(port), (sc & PORT_KEEP) | PORT_WARM_RESET);
    out->connected = sc & PORT_CONNECTED;
    out->enabled = sc & PORT_ENABLED;
    out->overcurrent = sc & PORT_OVERCURRENT;
    out->resetting = sc & PORT_RESET;
    out->changed = sc & PORT_C_CONNECTION;
    out->speed = speed == 1 ? USB_SPEED_FULL : speed == 2 ? USB_SPEED_LOW
               : speed == 3 ? USB_SPEED_HIGH : speed == 4 ? USB_SPEED_SUPER : USB_SPEED_SUPER_PLUS;
    return 0;
}
static int xhci_port_reset(struct usb_hcd *hc, unsigned port)
{
    struct xhci *x = hc->priv;
    u32 sc = rd(x->op, OP_PORTSC(port));
    bool warm = link_stuck(x, port, sc);
    u32 done = PORT_C_RESET | (warm ? PORT_C_WARM_RESET : 0);
    wr(x->op, OP_PORTSC(port), (sc & PORT_KEEP) | done);
    wr(x->op, OP_PORTSC(port), (sc & PORT_KEEP) | (warm ? PORT_WARM_RESET : PORT_RESET));
    for (int ms = 0; ms < 800; ms += 10) {
        msleep(10);
        sc = rd(x->op, OP_PORTSC(port));
        if (sc == ~0u) return -ENODEV;
        if ((sc & PORT_RESET) || !(sc & done)) continue;
        wr(x->op, OP_PORTSC(port), (sc & PORT_KEEP) | done);
        if (!(sc & PORT_CONNECTED)) return -ENODEV;
        msleep(10);                     /* the device recovers */
        return sc & PORT_ENABLED ? 0 : -EIO;
    }
    return -ETIMEDOUT;
}
static void xhci_port_disable(struct usb_hcd *hc, unsigned port)
{
    struct xhci *x = hc->priv;
    /* A disabled USB 3 port would not even notice the next device. */
    if (x->port_usb3[port]) return;
    u32 sc = rd(x->op, OP_PORTSC(port));
    wr(x->op, OP_PORTSC(port), (sc & PORT_KEEP) | PORT_ENABLED);
}

static const struct usb_hcd_ops xhci_ops = {
    .port_state = xhci_port_state,
    .port_reset = xhci_port_reset,
    .port_disable = xhci_port_disable,
    .device_add = xhci_device_add,
    .device_remove = xhci_device_remove,
    .device_address = xhci_device_address,
    .ep0_update = xhci_ep0_update,
    .hub_update = xhci_hub_update,
    .ep_add = xhci_ep_add,
    .ep_remove = xhci_ep_remove,
    .ep_reset = xhci_ep_reset,
    .submit = xhci_submit,
    .cancel = xhci_cancel,
};

/* --- Start ----------------------------------------------------------------------- */
static void read_capabilities(struct xhci *x, u32 length)
{
    u32 offset = (rd(x->cap, CAP_HCCPARAMS1) >> 16) * 4;
    for (int i = 0; offset && offset + 16 <= length && i < 64; i++) {
        u32 cap = rd(x->cap, offset);
        if ((cap & 0xff) == XCAP_LEGACY) {
            wr(x->cap, offset, cap | LEGACY_OS);
            if (!wait_for(x->cap, offset, LEGACY_BIOS, 0, 1000)) {
                kwarn("the firmware does not let go of the controller");
                wr(x->cap, offset, (rd(x->cap, offset) | LEGACY_OS) & ~LEGACY_BIOS);
            }
            u32 control = rd(x->cap, offset + 4);
            wr(x->cap, offset + 4, (control & LEGACY_KEEP) | LEGACY_EVENTS);
        } else if ((cap & 0xff) == XCAP_PROTOCOL) {
            u32 ports = rd(x->cap, offset + 8), first = ports & 0xff, n = ports >> 8 & 0xff;
            for (u32 p = first; p && p < first + n && p < 256; p++) {
                x->port_usb3[p] = cap >> 24 >= 3;
                x->port_type[p] = rd(x->cap, offset + 12) & 31;
            }
        }
        offset = cap >> 8 & 0xff ? offset + (cap >> 8 & 0xff) * 4 : 0;
    }
}
/* Intel's 7 and 8 series start with their USB 2 ports at the older EHCI
 * controllers, for systems without an xHCI driver. */
static void take_intel_ports(struct pci_device *pdev)
{
    if (pdev->vendor != 0x8086) return;
    if (pdev->device != 0x1e31 && pdev->device != 0x8c31 && pdev->device != 0x9c31) return;
    pci_write32(pdev, 0xd8, pci_read32(pdev, 0xdc));
    pci_write32(pdev, 0xd0, pci_read32(pdev, 0xd4));
}
static bool reset(struct xhci *x)
{
    wr(x->op, OP_USBCMD, rd(x->op, OP_USBCMD) & ~(CMD_RUN | CMD_INTERRUPTS));
    if (!wait_for(x->op, OP_USBSTS, STS_HALTED, STS_HALTED, 100)) kwarn("does not halt");
    wr(x->op, OP_USBCMD, CMD_RESET);
    msleep(2);                          /* some need a pause before the first look */
    return wait_for(x->op, OP_USBCMD, CMD_RESET, 0, 2000) &&
           wait_for(x->op, OP_USBSTS, STS_NOT_READY, 0, 2000);
}
/* Memory that the controller wants for itself. */
static int give_scratchpads(struct xhci *x)
{
    u32 p = rd(x->cap, CAP_HCSPARAMS2), count = (p >> 21 & 31) << 5 | p >> 27;
    u32 sizes = rd(x->op, OP_PAGESIZE) & 0xffff;
    size_t size = PAGE_SIZE << (sizes ? __builtin_ctz(sizes) : 0);
    paddr_t pa;
    if (!count) return 0;
    u64 *list = dma_alloc(count * sizeof(u64), &pa);
    if (!list) return -ENOMEM;
    x->contexts[0] = pa;
    for (u32 i = 0; i < count; i++) {
        if (!dma_alloc(size, &pa)) return -ENOMEM;
        list[i] = pa;
    }
    return 0;
}
static int start(struct xhci *x)
{
    x->contexts = dma_alloc((x->slots + 1) * sizeof(u64), &x->contexts_pa);
    x->events = dma_alloc(PAGE_SIZE, &x->events_pa);
    x->segment = dma_alloc(sizeof(*x->segment), &x->segment_pa);
    x->input = dma_alloc(33 * x->context_size, &x->input_pa);
    if (!x->contexts || !x->events || !x->segment || !x->input || ring_init(&x->commands) ||
        give_scratchpads(x))
        return -ENOMEM;
    x->event_cycle = 1;
    x->segment->base = x->events_pa;
    x->segment->size = RING_TRBS;

    wr(x->op, OP_CONFIG, x->slots);
    wr64(x->op, OP_DCBAAP, x->contexts_pa);
    wr64(x->op, OP_CRCR, x->commands.pa | x->commands.cycle);
    wr(x->rt, RT_ERSTSZ, 1);
    wr64(x->rt, RT_ERDP, x->events_pa);
    wr64(x->rt, RT_ERSTBA, x->segment_pa);
    wr(x->rt, RT_IMOD, 160);            /* at most one interrupt in 40 us */
    wr(x->rt, RT_IMAN, IMAN_PENDING | IMAN_ENABLE);
    int error = irq_request(x->pdev->irq, xhci_irq, x, "xhci");
    if (error) return error;
    wr(x->op, OP_USBCMD, CMD_RUN | CMD_INTERRUPTS | CMD_SYSTEM_ERRORS);
    if (!wait_for(x->op, OP_USBSTS, STS_HALTED, 0, 100)) {
        irq_free(x->pdev->irq, x);
        return -EIO;
    }
    for (u32 p = 1; p <= x->hc.ports; p++) {
        u32 sc = rd(x->op, OP_PORTSC(p));
        if (!(sc & PORT_POWER)) wr(x->op, OP_PORTSC(p), (sc & PORT_KEEP) | PORT_POWER);
    }
    return 0;
}
static int xhci_probe(struct pci_device *pdev, const struct pci_id *id)
{
    if (cmdline_has("nousb")) return -ENODEV;
    if (pdev->bar[0].size < 0x500) return -ENODEV;
    struct xhci *x = kzalloc(sizeof(*x));
    if (!x) return -ENOMEM;
    pci_enable(pdev, PCI_CMD_MEMORY | PCI_CMD_MASTER);
    x->pdev = pdev;
    x->cap = pci_iomap(pdev, 0, IOMAP_UC);
    if (!x->cap) {
        kfree(x);
        return -ENOMEM;
    }
    u32 version = rd(x->cap, CAP_VERSION), params = rd(x->cap, CAP_HCSPARAMS1);
    u32 features = rd(x->cap, CAP_HCCPARAMS1);
    u32 doorbells = rd(x->cap, CAP_DBOFF) & ~3u, runtime = rd(x->cap, CAP_RTSOFF) & ~31u;
    x->op = x->cap + (version & 0xff);
    x->db = x->cap + doorbells;
    x->rt = x->cap + runtime;
    x->version = version >> 16;
    x->slots = params & 0xff;
    x->hc.ports = params >> 24;
    x->context_size = features & BIT(2) ? 64 : 32;
    list_init(&x->broken);
    waitq_init(&x->command_wait);
    work_init(&x->recovery, recover);
    usb_hcd_init(&x->hc, "xhci", &xhci_ops, x);
    x->hc.dma64 = features & BIT(0);

    int error = -EIO;
    u64 size = pdev->bar[0].size;
    if (version == ~0u || !x->slots || !x->hc.ports ||
        (version & 0xff) + 0x400 + x->hc.ports * 16 > size ||
        doorbells + (x->slots + 1) * 4 > size || runtime + 0x40 > size)
        goto fail;
    read_capabilities(x, (u32)MIN(size, (u64)0x100000));
    take_intel_ports(pdev);
    if (!reset(x) || (error = start(x))) goto fail;
    pdev->priv = x;
    kinfo("xHCI %x.%02x, %u ports, %u slots, irq %u", x->version >> 8, x->version & 0xff,
          x->hc.ports, x->slots, pdev->irq);
    return usb_hcd_register(&x->hc);
fail:
    /* It may still know the memory it was given: leave that alone. */
    kerr("%02x:%02x.%u: does not start: error %d", pdev->bus, pdev->dev, pdev->fn, -error);
    pci_write16(pdev, 4, pci_read16(pdev, 4) & ~PCI_CMD_MASTER);
    iounmap(x->cap);
    kfree(x);
    return error;
}
static const struct pci_id xhci_ids[] = {PCI_CLASS(0x0c, 0x03, 0x30), PCI_ID_END};
static struct pci_driver xhci_driver = {.name = "xhci", .ids = xhci_ids, .probe = xhci_probe};
PCI_DRIVER(xhci_driver);
