/* Hubs: the root hubs inside host controllers and external ones.  Both look
 * the same from here: ports that report changes and can be reset. */
#define LOG_CHANNEL "usb"
#include "usb_core.h"

#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/time.h>

#define MAX_LEVEL 5                     /* external hubs between root and device */
#define MAX_PORTS 127
#define ATTEMPTS 3
#define MAX_RESETS 4
#define POWER_SETTLE (100 * NSEC_PER_MSEC)
#define GIVE_UP NSEC_PER_SEC            /* without a valid status report */

/* Class requests: recipient device is the hub, "other" is a port. */
#define HUB_IN (USB_DIR_IN | USB_TYPE_CLASS | USB_RECIP_DEVICE)
#define HUB_OUT (USB_TYPE_CLASS | USB_RECIP_DEVICE)
#define PORT_IN (USB_DIR_IN | USB_TYPE_CLASS | USB_RECIP_OTHER)
#define PORT_OUT (USB_TYPE_CLASS | USB_RECIP_OTHER)
#define REQ_SET_HUB_DEPTH 12
#define HUB_TIMEOUT 1000

/* Port features */
#define F_ENABLE 1
#define F_RESET 4
#define F_POWER 8

/* wPortStatus, the bits common to USB 2 and 3 */
#define S_CONNECTION BIT(0)
#define S_ENABLE BIT(1)
#define S_OVERCURRENT BIT(3)
#define S_RESET BIT(4)
#define S_POWER2 BIT(8)                 /* USB 2 */
#define S_LOW_SPEED BIT(9)
#define S_HIGH_SPEED BIT(10)
#define S_POWER3 BIT(9)                 /* USB 3 */

struct hub_port {
    struct usb_device *dev;
    volatile bool changed;              /* needs a look */
    volatile bool reset;                /* start over with the device */
    bool failed;                        /* gave up until something else is plugged in */
    u8 resets;                          /* requested by drivers since it was plugged in */
    u8 silent;                          /* times in a row that the hub did not answer */
};
struct usb_hub {
    struct list_node node;
    struct usb_hcd *hc;
    struct usb_device *dev;             /* NULL for a root hub */
    unsigned ports;
    bool super;                         /* USB 3 port status format */
    u64 poll_at;                        /* root hubs without change interrupts */
    struct usb_xfer status;             /* external hubs: which ports changed */
    u8 *bitmap;                         /* a page that every controller reaches */
    u16 *words;                         /* in it: port status, change */
    bool idle;                          /* `status` must be submitted again */
    volatile bool self_changed;
    u64 failing_since;                  /* first of the errors in a row, or 0 */
    struct hub_port port[];             /* [ports + 1], 0 is unused */
};
static list_t hubs = LIST_INIT(hubs);

static const char *hub_path(const struct usb_hub *hub, char *buf, size_t size, unsigned port)
{
    if (hub->dev) snprintf(buf, size, "%s.%u", hub->dev->path, port);
    else snprintf(buf, size, "%u-%u", hub->hc->number, port);
    return buf;
}

/* --- Ports ----------------------------------------------------------------------- */
static int port_feature(struct usb_hub *hub, unsigned port, u8 request, u16 feature)
{
    int n = usb_control(hub->dev, PORT_OUT, request, feature, (u16)port, NULL, 0, HUB_TIMEOUT);
    return MIN(n, 0);
}
static int external_port_state(struct usb_hub *hub, unsigned port, struct usb_port_state *out)
{
    /* wPortChange bit -> the feature that clears it, 0 = none */
    static const u8 clear2[16] = {16, 17, 18, 19, 20};
    static const u8 clear3[16] = {16, 0, 0, 19, 20, 29, 25, 26};
    int n = usb_control(hub->dev, PORT_IN, USB_REQ_GET_STATUS, 0, (u16)port, hub->words, 4,
                        HUB_TIMEOUT);
    if (n < 0) return n;
    if (n < 4) return -EPROTO;
    u16 status = hub->words[0], change = hub->words[1];
    for (unsigned bit = 0; bit < 16; bit++) {
        u8 feature = hub->super ? clear3[bit] : clear2[bit];
        if (!(change & BIT(bit)) || !feature) continue;
        int error = port_feature(hub, port, USB_REQ_CLEAR_FEATURE, feature);
        if (error) return error;
    }
    /* The hub cuts the power after an overload; the port stays off until told. */
    if (!(status & (S_OVERCURRENT | (hub->super ? S_POWER3 : S_POWER2))))
        port_feature(hub, port, USB_REQ_SET_FEATURE, F_POWER);
    out->connected = status & S_CONNECTION;
    out->enabled = status & S_ENABLE;
    out->overcurrent = status & S_OVERCURRENT;
    out->resetting = status & S_RESET;
    out->changed = change & S_CONNECTION;
    out->speed = hub->super ? USB_SPEED_SUPER
               : status & S_LOW_SPEED ? USB_SPEED_LOW
               : status & S_HIGH_SPEED ? USB_SPEED_HIGH : USB_SPEED_FULL;
    return 0;
}
static int port_state(struct usb_hub *hub, unsigned port, struct usb_port_state *out)
{
    memset(out, 0, sizeof(*out));
    if (hub->hc->dead) return -ENODEV;
    return hub->dev ? external_port_state(hub, port, out)
                    : hub->hc->ops->port_state(hub->hc, port, out);
}
static int port_reset(struct usb_hub *hub, unsigned port)
{
    struct usb_port_state st;
    if (!hub->dev) return hub->hc->ops->port_reset(hub->hc, port);
    int error = port_feature(hub, port, USB_REQ_SET_FEATURE, F_RESET);
    for (int ms = 0; !error && ms < 800; ms += 10) {
        msleep(10);
        error = port_state(hub, port, &st);
        if (error || st.resetting) continue;
        if (!st.connected) return -ENODEV;
        if (!st.enabled) continue;
        msleep(10);                     /* the device recovers from the reset */
        return 0;
    }
    return error ? error : -ETIMEDOUT;
}
/* A device that failed must not stay reachable under the default address. */
static void port_disable(struct usb_hub *hub, unsigned port)
{
    if (!hub->dev) hub->hc->ops->port_disable(hub->hc, port);
    else if (!hub->super) port_feature(hub, port, USB_REQ_CLEAR_FEATURE, F_ENABLE);
}

/* The hub did not tell the state of a port.  Either it was unplugged, which
 * its own port will show, or it is worth asking again. */
static void look_again(struct usb_hub *hub, unsigned port)
{
    struct hub_port *p = &hub->port[port];
    if (!hub->dev || hub->dev->gone) return;
    if (++p->silent > 5) {
        p->silent = 0;
        usb_reset_later(hub->dev);
    } else {
        msleep(20);
        p->changed = true;
    }
}
/* Contacts bounce while a plug goes in: wait for 100 ms of quiet.  Returns
 * whether something is there or an error. */
static int port_settled(struct usb_hub *hub, unsigned port)
{
    bool connected = true;
    for (int quiet = 0, ms = 0; ms < 1500; ms += 25) {
        struct usb_port_state st;
        msleep(25);
        int error = port_state(hub, port, &st);
        if (error) return error;
        if (st.changed || st.connected != connected) quiet = 0;
        else if ((quiet += 25) >= 100) return connected;
        connected = st.connected;
    }
    return connected;
}
static void attach(struct usb_hub *hub, unsigned port)
{
    struct hub_port *p = &hub->port[port];
    struct usb_port_state st;
    char path[32];
    int error = port_settled(hub, port);
    if (error < 0) look_again(hub, port);
    if (error <= 0) return;
    for (int attempt = 0; attempt < ATTEMPTS; attempt++) {
        if (attempt) msleep(100);
        error = port_reset(hub, port);
        if (!error) error = port_state(hub, port, &st);
        if (!error && !st.enabled) error = -EIO;
        if (!error) {
            struct usb_device *dev = usb_enumerate(hub, hub->hc, hub->dev, port, st.speed);
            if (!IS_ERR(dev)) {
                p->dev = dev;
                return;
            }
            error = (int)PTR_ERR(dev);
        }
        port_disable(hub, port);
        if (port_state(hub, port, &st)) return look_again(hub, port);
        if (!st.connected) return;      /* pulled out again */
    }
    p->failed = true;
    kwarn("%s: device does not work: error %d", hub_path(hub, path, sizeof(path), port), -error);
}
static void check_port(struct usb_hub *hub, unsigned port)
{
    struct hub_port *p = &hub->port[port];
    struct usb_port_state st;
    char path[32];
    bool reset = p->reset;
    p->changed = p->reset = false;
    if (port_state(hub, port, &st)) {
        p->reset = reset;
        return look_again(hub, port);
    }
    p->silent = 0;
    if (st.overcurrent) {
        kwarn("%s: device draws too much current", hub_path(hub, path, sizeof(path), port));
        st.connected = false;
    }
    if (p->dev && (reset || st.changed || !st.connected || !st.enabled)) {
        struct usb_device *dev = p->dev;
        p->dev = NULL;
        usb_disconnect(dev);
    }
    if (st.changed || !st.connected) {
        p->failed = false;
        p->resets = 0;
    } else if (reset && ++p->resets > MAX_RESETS) {
        p->failed = true;
        kwarn("%s: giving up on the device", hub_path(hub, path, sizeof(path), port));
    }
    if (st.connected && !p->dev && !p->failed) attach(hub, port);
}

/* --- All hubs -------------------------------------------------------------------- */
static struct usb_hub *hub_alloc(struct usb_hcd *hc, unsigned ports)
{
    struct usb_hub *hub = kzalloc(sizeof(*hub) + (ports + 1) * sizeof(hub->port[0]));
    if (!hub) return NULL;
    hub->hc = hc;
    hub->ports = ports;
    return hub;
}
static void mark_all(struct usb_hub *hub)
{
    for (unsigned i = 1; i <= hub->ports; i++) hub->port[i].changed = true;
}
static bool hub_pending(const struct usb_hub *hub)
{
    for (unsigned i = 1; i <= hub->ports; i++)
        if (hub->port[i].changed) return true;
    return false;
}
bool usb_hubs_pending(void)
{
    struct usb_hub *hub;
    list_for_each(hub, &hubs, node)
        if (hub_pending(hub)) return true;
    return false;
}
void usb_hub_port_changed(struct usb_hub *hub, unsigned port, bool reset)
{
    if (reset) hub->port[port].reset = true;
    hub->port[port].changed = true;
    usb_wake_thread();
}

/* Looking at a port may add and remove any number of hubs, so start over from
 * the beginning after each one. */
static bool check_one(void)
{
    struct usb_hub *hub;
    list_for_each(hub, &hubs, node) {
        for (unsigned i = 1; i <= hub->ports; i++) {
            if (!hub->port[i].changed) continue;
            check_port(hub, i);
            return true;
        }
    }
    return false;
}
u64 usb_hubs_work(void)
{
    u64 now = ktime_ns(), wait = WAIT_FOREVER;
    struct usb_hub *hub;
    list_for_each(hub, &hubs, node) {
        if (hub->dev || !hub->hc->poll_ms || now < hub->poll_at) continue;
        hub->poll_at = now + hub->hc->poll_ms * NSEC_PER_MSEC;
        mark_all(hub);
    }
    while (check_one()) {}
    now = ktime_ns();
    list_for_each(hub, &hubs, node) {
        /* An external hub repeats its report until every change is
         * acknowledged, so listen again only now. */
        if (hub->idle) {
            hub->idle = false;
            if (usb_submit(&hub->status)) kdebug("%s: hub does not report changes", hub->dev->path);
        }
        if (!hub->dev && hub->hc->poll_ms)
            wait = MIN(wait, hub->poll_at > now ? hub->poll_at - now : 1);
    }
    return wait;
}

/* --- Root hubs ------------------------------------------------------------------- */
int usb_root_hub_create(struct usb_hcd *hc)
{
    struct usb_hub *hub = hub_alloc(hc, hc->ports);
    if (!hub) return -ENOMEM;
    /* Devices need a moment after power-on before they show up. */
    u64 now = ktime_ns(), ready = hc->registered_ns + POWER_SETTLE;
    if (now < ready) thread_sleep_ns(ready - now);
    mark_all(hub);
    list_push_back(&hubs, &hub->node);
    hc->root = hub;
    return 0;
}
void usb_root_hub_clear(struct usb_hcd *hc)
{
    struct usb_hub *hub = hc->root;
    hc->root = NULL;
    list_remove(&hub->node);
    for (unsigned i = 1; i <= hub->ports; i++)
        if (hub->port[i].dev) usb_disconnect(hub->port[i].dev);
    kfree(hub);
}
void usb_root_changed(struct usb_hcd *hc)
{
    if (hc->root) mark_all(hc->root);
    usb_wake_thread();
}

/* --- External hubs --------------------------------------------------------------- */
static void status_complete(struct usb_xfer *x)
{
    struct usb_hub *hub = x->ctx;
    if (x->status == -ENODEV || x->status == -ECANCELED) return;
    if (x->status) {
        if (!hub->failing_since) hub->failing_since = ktime_ns();
        usb_notify(hub->dev->config->interface);
        return;
    }
    hub->failing_since = 0;
    if (x->actual && (hub->bitmap[0] & 1)) hub->self_changed = true;
    for (unsigned i = 1; i <= hub->ports && i / 8 < x->actual; i++)
        if (hub->bitmap[i / 8] >> (i % 8) & 1) hub->port[i].changed = true;
    hub->idle = true;
    if (hub->self_changed) usb_notify(hub->dev->config->interface);
    else usb_wake_thread();
}
/* Thread context: errors of the status endpoint, changes of the hub itself. */
static void hub_event(struct usb_interface *intf)
{
    struct usb_hub *hub = intf->priv;
    struct usb_device *dev = hub->dev;
    if (hub->self_changed) {
        hub->self_changed = false;
        int n = usb_control(dev, HUB_IN, USB_REQ_GET_STATUS, 0, 0, hub->words, 4, HUB_TIMEOUT);
        if (n == 4 && hub->words[1] & 2) kwarn("%s: hub reports too much current", dev->path);
        for (u16 bit = 0; n == 4 && bit < 2; bit++)
            if (hub->words[1] & BIT(bit))
                usb_control(dev, HUB_OUT, USB_REQ_CLEAR_FEATURE, bit, 0, NULL, 0, HUB_TIMEOUT);
        mark_all(hub);
        usb_wake_thread();
    }
    if (!hub->failing_since || dev->gone) return;
    if (ktime_ns() - hub->failing_since > GIVE_UP) {
        kwarn("%s: hub does not answer, starting it again", dev->path);
        hub->failing_since = 0;
        usb_reset_later(dev);
        return;
    }
    msleep(20);
    usb_clear_halt(dev, hub->status.ep);
    mark_all(hub);                      /* changes may have been missed */
    hub->idle = true;
    usb_wake_thread();
}

static void hub_free(struct usb_hub *hub)
{
    if (hub->bitmap) dma_free(hub->bitmap, PAGE_SIZE);
    kfree(hub);
}
static int hub_probe(struct usb_interface *intf, const struct usb_id *id)
{
    struct usb_device *dev = intf->dev;
    struct usb_hcd *hc = dev->hc;
    struct usb_endpoint *ep = usb_find_endpoint(intf, USB_EP_INTERRUPT, USB_DIR_IN);
    bool super = dev->speed >= USB_SPEED_SUPER;
    /* The hub of a compound device is always its only interface. */
    if (!ep || intf != dev->config->interface) return -ENODEV;
    if (dev->level >= MAX_LEVEL) {
        kwarn("%s: too many hubs in a row", dev->path);
        return -ENODEV;
    }
    u8 d[71];
    int n = usb_control(dev, HUB_IN, USB_REQ_GET_DESCRIPTOR,
                        (u16)((super ? USB_DT_SS_HUB : USB_DT_HUB) << 8), 0, d, super ? 12 : 71,
                        USB_TIMEOUT);
    if (n < 0) return n;
    unsigned ports = n > 2 ? d[2] : 0, power_on = n > 5 ? d[5] * 2u : 0;
    if (n < 7 || !ports || ports > (super ? 15 : MAX_PORTS)) return -EPROTO;

    struct usb_hub *hub = hub_alloc(hc, ports);
    if (!hub) return -ENOMEM;
    u32 bytes = MIN((ports + 8) / 8, (unsigned)ep->max_packet);
    hub->dev = dev;
    hub->super = super;
    paddr_t pa;
    hub->bitmap = dma_alloc(PAGE_SIZE, &pa);
    hub->words = (u16 *)(hub->bitmap + PAGE_SIZE / 2);
    int error = hub->bitmap ? 0 : -ENOMEM;
    if (!error && super)
        error = MIN(usb_control(dev, HUB_OUT, REQ_SET_HUB_DEPTH, dev->level, 0, NULL, 0,
                                USB_TIMEOUT), 0);
    if (!error && hc->ops->hub_update) {
        unsigned think_time = dev->speed == USB_SPEED_HIGH ? d[3] >> 5 & 3u : 0;
        mutex_lock(&hc->lock);
        error = hc->ops->hub_update(dev, ports, think_time);
        mutex_unlock(&hc->lock);
    }
    for (unsigned i = 1; i <= ports && !error; i++) {
        error = port_feature(hub, i, USB_REQ_SET_FEATURE, F_POWER);
        if (error == -EPIPE) error = 0; /* ports that are always on */
    }
    if (error) {
        hub_free(hub);
        return error;
    }
    msleep(MAX(power_on, (unsigned)(POWER_SETTLE / NSEC_PER_MSEC)));
    kinfo("%s: hub with %u ports", dev->path, ports);
    usb_xfer_init(&hub->status, dev, ep, hub->bitmap, bytes, status_complete, hub);
    hub->idle = true;
    mark_all(hub);
    intf->priv = hub;
    list_push_back(&hubs, &hub->node);
    return 0;
}
static void hub_disconnect(struct usb_interface *intf)
{
    struct usb_hub *hub = intf->priv;
    list_remove(&hub->node);
    usb_cancel(&hub->status);
    for (unsigned i = 1; i <= hub->ports; i++)
        if (hub->port[i].dev) usb_disconnect(hub->port[i].dev);
    hub_free(hub);
}
static const struct usb_id hub_ids[] = {
    USB_INTERFACE_ID(USB_CLASS_HUB, USB_ANY_CLASS, USB_ANY_CLASS), USB_ID_END};
static struct usb_driver hub_driver = {
    .name = "hub",
    .ids = hub_ids,
    .probe = hub_probe,
    .disconnect = hub_disconnect,
    .event = hub_event,
};
USB_DRIVER(hub_driver);
