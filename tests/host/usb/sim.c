/* See sim.h. */
#include "sim.h"

#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>

#define P_CONNECTION BIT(0)             /* wPortStatus and wPortChange */
#define P_ENABLE BIT(1)
#define P_RESET BIT(4)
#define P_POWER2 BIT(8)
#define P_LOW BIT(9)
#define P_HIGH BIT(10)
#define P_POWER3 BIT(9)

struct sim_ep {
    struct list_node node;
    struct usb_device *dev;
    struct usb_endpoint *ep;
    struct usb_xfer *active;
    u64 due;
    bool toggle;                        /* the host's idea of it */
};

/* --- The rest of the kernel --------------------------------------------------- */
extern const struct initcall __start_initcall_host[], __stop_initcall_host[];
static sysinfo_fn providers[64];
int sysinfo_register(int what, sysinfo_fn fn)
{
    providers[what] = fn;
    return 0;
}
ssize_t sim_sysinfo(int what, void *buf, size_t size)
{
    return providers[what] ? providers[what](buf, size, 0) : -ENOENT;
}
void host_setup(void)
{
    for (const struct initcall *c = __start_initcall_host; c < __stop_initcall_host; c++)
        if (c->fn()) panic("initcall %s failed", c->name);
}
u32 sim_random(u32 *seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 17;
    *seed ^= *seed << 5;
    return *seed;
}

/* --- Ports ------------------------------------------------------------------------ */
static bool is_super(const struct sim_device *d) { return d->speed >= USB_SPEED_SUPER; }
static void device_reset(struct sim_device *d)
{
    d->address = d->configuration = d->alternate = 0;
    d->halted[0] = d->halted[1] = d->toggle[0] = d->toggle[1] = 0;
    d->resets++;
    for (unsigned i = 0; i < d->ports; i++) d->port[i].status &= P_CONNECTION;
}
static void port_connect(struct sim_port *port, struct sim_device *dev)
{
    u16 power = port->status & (P_POWER2 | P_POWER3);
    port->dev = dev;
    port->change |= P_CONNECTION;
    port->status = power;
    if (!dev) return;
    port->status |= P_CONNECTION;
    if (dev->speed == USB_SPEED_LOW) port->status |= P_LOW;
    /* USB 3 links train by themselves. */
    if (is_super(dev)) port->status |= P_ENABLE;
    dev->address = 0;
}
static void port_begin_reset(struct sim_port *port)
{
    if (!port->dev) return;
    port->status = (port->status | P_RESET) & ~P_ENABLE;
    port->reset_end = ktime_ns() + 12 * NSEC_PER_MSEC;
}
static void port_update(struct sim_port *port)
{
    if (!(port->status & P_RESET) || ktime_ns() < port->reset_end) return;
    port->status &= ~P_RESET;
    port->change |= P_RESET;
    if (!port->dev) return;
    port->status |= P_ENABLE;
    if (port->dev->speed == USB_SPEED_HIGH) port->status |= P_HIGH;
    device_reset(port->dev);
}
void sim_plug(struct sim_hc *sim, struct sim_port *port, struct sim_device *dev)
{
    port_connect(port, dev);
    if (port >= sim->port && port < sim->port + ARRAY_SIZE(sim->port) && !sim->hc.poll_ms)
        usb_root_changed(&sim->hc);
}
void sim_unplug(struct sim_hc *sim, struct sim_port *port) { sim_plug(sim, port, NULL); }

/* --- Devices ------------------------------------------------------------------------ */
static struct sim_device *by_address(struct sim_port *ports, unsigned n, u8 address,
                                     unsigned *found)
{
    struct sim_device *result = NULL;
    for (unsigned i = 0; i < n; i++) {
        struct sim_device *d = ports[i].dev;
        if (!d || !(ports[i].status & P_ENABLE)) continue;
        if (d->address == address) {
            result = d;
            ++*found;
        }
        struct sim_device *below = d->ports ? by_address(d->port, d->ports, address, found) : NULL;
        if (below) result = below;
    }
    return result;
}
static struct sim_device *by_route(struct sim_hc *sim, const struct usb_device *dev)
{
    struct sim_port *port = &sim->port[dev->root_port - 1];
    for (unsigned i = 0; i < dev->level; i++) {
        unsigned n = dev->route >> 4 * i & 15;
        if (!port->dev || !n || n > port->dev->ports) return NULL;
        port = &port->dev->port[n - 1];
    }
    return port->dev;
}
static int string_descriptor(const struct sim_device *d, u8 index, u8 *out)
{
    const char *s = index < ARRAY_SIZE(d->strings) ? d->strings[index] : NULL;
    if (!index) {
        memcpy(out, (const u8[]){4, USB_DT_STRING, 0x09, 0x04}, 4);
        return 4;
    }
    if (!s) return -EPIPE;
    u8 n = 2;
    for (; *s && n < 254; s++) out[n++] = (u8)*s, out[n++] = 0;
    out[0] = n, out[1] = USB_DT_STRING;
    return n;
}
static int hub_control(struct sim_device *d, const struct usb_setup *s, u8 *data);
static int reply(u8 *out, const void *data, u32 size)
{
    memcpy(out, data, size);
    return (int)size;
}
static int control(struct sim_device *d, const struct usb_setup *s, u8 *data)
{
    u8 index = s->value & 0xff, ep = s->index & 15, in = s->index >> 7 & 1;
    if (!(s->type & 0x60)) {
        switch (s->request) {
        case USB_REQ_SET_ADDRESS: d->address = index; return 0;
        case USB_REQ_SET_CONFIGURATION:
            d->configuration = index;
            d->toggle[0] = d->toggle[1] = d->halted[0] = d->halted[1] = 0;
            return 0;
        case USB_REQ_SET_INTERFACE:
            d->alternate = index;
            d->toggle[0] = d->toggle[1] = d->halted[0] = d->halted[1] = 0;
            return 0;
        case USB_REQ_CLEAR_FEATURE:
            if ((s->type & 31) != USB_RECIP_ENDPOINT) return -EPIPE;
            d->halted[in] &= (u16)~BIT(ep);
            d->toggle[in] &= (u16)~BIT(ep);
            return 0;
        case USB_REQ_GET_DESCRIPTOR:
            if ((s->type & 31) != USB_RECIP_DEVICE) break;
            if (s->value >> 8 == USB_DT_DEVICE) return reply(data, d->desc, d->desc_size);
            if (s->value >> 8 == USB_DT_CONFIG && !index)
                return reply(data, d->config, d->config_size);
            if (s->value >> 8 == USB_DT_STRING) return string_descriptor(d, index, data);
            break;
        }
    }
    if (d->ports) return hub_control(d, s, data);
    return d->control ? d->control(d, s, data) : -EPIPE;
}

/* --- Hubs ------------------------------------------------------------------------------ */
static const u8 hub_desc[18] = {18, 1, 0, 2, 9, 0, 1, 64, 0x34, 0x12, 1, 0, 0, 1, 0, 1, 0, 1};
static const u8 hub3_desc[18] = {18, 1, 0, 3, 9, 0, 3, 9, 0x34, 0x12, 2, 0, 0, 1, 0, 1, 0, 1};
static const u8 hub_config[25] = {9, 2, 25, 0, 1, 1, 0, 0xe0, 0, 9, 4, 0, 0, 1, 9, 0, 0, 0,
                                  7, 5, 0x81, 3, 1, 0, 12};
static const u8 hub3_config[31] = {9, 2, 31, 0, 1, 1, 0, 0xe0, 0, 9, 4, 0, 0, 1, 9, 0, 0, 0,
                                   7, 5, 0x81, 3, 2, 0, 8, 6, 0x30, 0, 0, 2, 0};
static int hub_control(struct sim_device *d, const struct usb_setup *s, u8 *data)
{
    bool super = is_super(d);
    if (!(s->type & USB_TYPE_CLASS)) return -EPIPE;
    if ((s->type & 31) == USB_RECIP_DEVICE) {
        if (s->request == USB_REQ_GET_DESCRIPTOR) {
            u8 desc[12] = {super ? 12 : 9, super ? USB_DT_SS_HUB : USB_DT_HUB, (u8)d->ports, 9, 0,
                           25, 0, 0, 0xff};
            return s->value >> 8 == desc[1] ? reply(data, desc, desc[0]) : -EPIPE;
        }
        if (s->request == USB_REQ_GET_STATUS) return reply(data, (const u8[4]){0}, 4);
        return s->request == USB_REQ_CLEAR_FEATURE || s->request == 12 ? 0 : -EPIPE;
    }
    if (s->index < 1 || s->index > d->ports) return -EPIPE;
    struct sim_port *port = &d->port[s->index - 1];
    port_update(port);
    u16 power = super ? P_POWER3 : P_POWER2;
    switch (s->request) {
    case USB_REQ_GET_STATUS: {
        u16 words[2] = {port->status, port->change};
        return reply(data, words, 4);
    }
    case USB_REQ_SET_FEATURE:
        if (s->value == 8) port->status |= power;
        else if (s->value == 4 && port->status & power) port_begin_reset(port);
        else return -EPIPE;
        return 0;
    case USB_REQ_CLEAR_FEATURE:
        if (s->value == 1) port->status &= ~P_ENABLE;
        else if (s->value >= 16 && s->value <= 20) port->change &= ~BIT(s->value - 16);
        else if (!super || (s->value != 25 && s->value != 26 && s->value != 29)) return -EPIPE;
        return 0;
    }
    return -EPIPE;
}
static int hub_transfer(struct sim_device *d, u8 ep, u8 *data, u32 length)
{
    u16 bits = 0;
    if (ep != 0x81 || length < 1) return -EPIPE;
    for (unsigned i = 0; i < d->ports; i++) {
        port_update(&d->port[i]);
        if (d->port[i].change) bits |= (u16)BIT(i + 1);
    }
    if (!bits) return -EAGAIN;
    data[0] = (u8)bits;
    return 1;
}
void sim_hub(struct sim_device *d, enum usb_speed speed, unsigned ports)
{
    memset(d, 0, sizeof(*d));
    bool super = speed >= USB_SPEED_SUPER;
    d->speed = speed;
    d->desc = super ? hub3_desc : hub_desc;
    d->config = super ? hub3_config : hub_config;
    d->desc_size = 18;
    d->config_size = super ? sizeof(hub3_config) : sizeof(hub_config);
    d->strings[1] = "Simulated Hub";
    d->ports = ports;
    d->transfer = hub_transfer;
}

/* --- A device with a loop-back pipe ------------------------------------------------------- */
static const u8 widget_config[] = {
    9, 2, 55, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 3, 0xff, 1, 2, 0,
    7, 5, 0x81, 2, 64, 0, 0,
    7, 5, 0x02, 2, 64, 0, 0,
    7, 5, 0x83, 3, 8, 0, 4,
    9, 4, 0, 1, 1, 0xff, 1, 2, 0,       /* another setting */
    7, 5, 0x81, 3, 16, 0, 4,
};
static const u8 widget_desc[18] = {18, 1, 0, 2, 0, 0, 0, 64, 0xfe, 0xca, 0x01, 0, 0, 1, 1, 2, 3, 1};
static const u8 widget3_desc[18] = {18, 1, 0, 3, 0, 0, 0, 9, 0xfe, 0xca, 0x01, 0, 0, 1, 1, 2, 3, 1};
static int widget_transfer(struct sim_device *d, u8 ep, u8 *data, u32 length)
{
    struct sim_widget *w = container_of(d, struct sim_widget, d);
    if (ep == 0x02) {
        if (w->length) return -EAGAIN;
        if (length > sizeof(w->data)) return -EPIPE;
        memcpy(w->data, data, length);
        w->length = length;
        return (int)length;
    }
    if (ep == 0x81 && !d->alternate) {
        u32 n = MIN(length, w->length);
        if (!w->length) return -EAGAIN;
        memcpy(data, w->data, n);
        w->length -= n;
        memmove(w->data, w->data + n, w->length);
        return (int)n;
    }
    if (!w->events) return -EAGAIN;
    data[0] = (u8)w->events--;
    return 1;
}
void sim_widget(struct sim_widget *w, enum usb_speed speed)
{
    memset(w, 0, sizeof(*w));
    w->d.speed = speed;
    w->d.desc = speed >= USB_SPEED_SUPER ? widget3_desc : widget_desc;
    w->d.desc_size = 18;
    w->d.config = widget_config;
    w->d.config_size = sizeof(widget_config);
    w->d.strings[1] = "Example";
    w->d.strings[2] = "Widget";
    w->d.strings[3] = "0001";
    w->d.transfer = widget_transfer;
}

/* --- Transfers -------------------------------------------------------------------------------- */
static struct sim_hc *to_sim(struct usb_hcd *hc) { return container_of(hc, struct sim_hc, hc); }

static bool is_super_dev(const struct usb_device *dev) { return dev->speed >= USB_SPEED_SUPER; }
/* Lets the device answer: number of bytes, -EAGAIN or an error. */
static int perform(struct sim_hc *sim, struct sim_ep *e, u8 *data)
{
    struct usb_xfer *x = e->active;
    struct usb_endpoint *ep = e->ep;
    unsigned found = 0;
    struct sim_device *d = by_address(sim->port, ARRAY_SIZE(sim->port), e->dev->address, &found);
    if (is_super_dev(e->dev)) {         /* packets are routed, not broadcast */
        d = by_route(sim, e->dev);
        if (d && d->address != e->dev->address) d = NULL;
    } else {
        if (found > 1) sim->address_conflicts++;
        if (d && by_route(sim, e->dev) != d) sim->route_errors++;
    }
    if (++sim->transfers == sim->fail_at) return sim->fail_status;
    if (!d || d->dead) return -EIO;
    if (d->mute) return -EAGAIN;
    if (ep->type == USB_EP_CONTROL) {
        if (!(x->setup.type & USB_DIR_IN)) {
            memcpy(data, x->buf, x->length);
            int n = control(d, &x->setup, data);
            return n < 0 ? n : (int)x->length;
        }
        return control(d, &x->setup, data);
    }
    u8 in = usb_ep_in(ep) ? 1 : 0, number = ep->address & 15;
    if (d->halted[in] >> number & 1) return -EPIPE;
    if (!in) memcpy(data, x->buf, x->length);
    int n = d->transfer ? d->transfer(d, ep->address, data, x->length) : -EPIPE;
    if (n == -EPIPE) d->halted[in] |= (u16)BIT(number);
    if (n < 0) return n;
    if ((d->toggle[in] >> number & 1) != e->toggle) sim->toggle_errors++;
    if (!n || (DIV_ROUND_UP((u32)n, (u32)ep->max_packet) & 1)) {        /* packets sent */
        d->toggle[in] ^= (u16)BIT(number);
        e->toggle = !e->toggle;
    }
    return n;
}
static void step(struct sim_hc *sim, struct sim_ep *e)          /* queue_lock held */
{
    static u8 data[65536 + 256];
    struct usb_xfer *x = e->active;
    int n = perform(sim, e, data);
    if (n == -EAGAIN) {
        e->due = ktime_ns() + NSEC_PER_MSEC;
        return;
    }
    int status = n < 0 ? n : 0;
    bool in = e->ep->type == USB_EP_CONTROL ? x->setup.type & USB_DIR_IN : usb_ep_in(e->ep);
    if (n > (int)x->length) {
        /* Control requests ask for a part; elsewhere that is an error. */
        if (e->ep->type != USB_EP_CONTROL) status = -EOVERFLOW;
        n = (int)x->length;
    }
    if (n > 0 && in) memcpy(x->buf, data, (size_t)n);
    x->actual = n > 0 ? (u32)n : 0;
    e->active = NULL;
    usb_done(x, status);
}
static void tick(struct ktimer *timer)
{
    struct sim_hc *sim = container_of(timer, struct sim_hc, timer);
    irqflags_t flags = spin_lock(&sim->hc.queue_lock);
    u64 next = WAIT_FOREVER, now = ktime_ns();
    struct sim_ep *e;
    list_for_each(e, &sim->endpoints, node)
        if (e->active && e->due <= now) step(sim, e);
    list_for_each(e, &sim->endpoints, node)
        if (e->active) next = MIN(next, e->due);
    if (next != WAIT_FOREVER) ktimer_start(&sim->timer, next);
    spin_unlock(&sim->hc.queue_lock, flags);
    usb_giveback(&sim->hc);
}

/* --- Operations of the host controller ------------------------------------------------- */
static int port_state(struct usb_hcd *hc, unsigned n, struct usb_port_state *out)
{
    struct sim_port *port = &to_sim(hc)->port[n - 1];
    port_update(port);
    out->connected = port->status & P_CONNECTION;
    out->enabled = port->status & P_ENABLE;
    out->resetting = port->status & P_RESET;
    out->changed = port->change & P_CONNECTION;
    out->speed = port->dev ? port->dev->speed : USB_SPEED_FULL;
    port->change = 0;
    return 0;
}
static int port_reset(struct usb_hcd *hc, unsigned n)
{
    struct sim_port *port = &to_sim(hc)->port[n - 1];
    port_begin_reset(port);
    msleep(20);
    port_update(port);
    return port->status & P_ENABLE ? 0 : -ENODEV;
}
static void port_disable(struct usb_hcd *hc, unsigned n)
{
    to_sim(hc)->port[n - 1].status &= ~P_ENABLE;
}

static int ep_add(struct usb_device *dev, struct usb_endpoint *ep)
{
    struct sim_ep *e = kzalloc(sizeof(*e));
    if (!e) return -ENOMEM;
    e->dev = dev;
    e->ep = ep;
    ep->hc_priv = e;
    irqflags_t flags = spin_lock(&dev->hc->queue_lock);
    list_push_back(&to_sim(dev->hc)->endpoints, &e->node);
    spin_unlock(&dev->hc->queue_lock, flags);
    return 0;
}
static void ep_remove(struct usb_device *dev, struct usb_endpoint *ep)
{
    struct sim_ep *e = ep->hc_priv;
    if (e->active || !list_empty(&ep->queue)) to_sim(dev->hc)->misuse++;
    irqflags_t flags = spin_lock(&dev->hc->queue_lock);
    list_remove(&e->node);
    spin_unlock(&dev->hc->queue_lock, flags);
    kfree(e);
    ep->hc_priv = NULL;
}
static int ep_reset(struct usb_device *dev, struct usb_endpoint *ep)
{
    struct sim_ep *e = ep->hc_priv;
    if (e->active) to_sim(dev->hc)->misuse++;
    e->toggle = false;
    return 0;
}
static int device_add(struct usb_device *dev)
{
    int error = ep_add(dev, &dev->ep0);
    if (!error) to_sim(dev->hc)->devices++;
    return error;
}
static void device_remove(struct usb_device *dev)
{
    struct sim_ep *e;
    ep_remove(dev, &dev->ep0);
    list_for_each(e, &to_sim(dev->hc)->endpoints, node)
        if (e->dev == dev) to_sim(dev->hc)->misuse++;
    to_sim(dev->hc)->devices--;
}
static int device_address(struct usb_device *dev)
{
    struct sim_hc *sim = to_sim(dev->hc);
    static u8 next;
    struct sim_device *d = by_route(sim, dev);
    if (!d || d->dead) return -EIO;
    if (d->mute) return -ETIMEDOUT;
    unsigned found;
    do {
        next = next % 100 + 1;
        found = 0;
        by_address(sim->port, ARRAY_SIZE(sim->port), next, &found);
    } while (found);
    d->address = dev->address = next;
    return 0;
}
static int submit(struct usb_xfer *x)
{
    struct sim_hc *sim = to_sim(x->dev->hc);
    struct sim_ep *e = x->ep->hc_priv;
    if (e->active || host_irqs_enabled) sim->misuse++;
    e->active = x;
    e->due = ktime_ns() + 50 * NSEC_PER_USEC;
    if (!list_linked(&sim->timer.node) || sim->timer.deadline > e->due)
        ktimer_start(&sim->timer, e->due);
    return 0;
}
static void cancel(struct usb_xfer *x)
{
    struct sim_hc *sim = to_sim(x->dev->hc);
    struct usb_endpoint *ep = x->ep;
    struct sim_ep *e = ep->hc_priv;
    if (sim->cancel_us) thread_sleep_ns(sim->cancel_us * NSEC_PER_USEC);
    irqflags_t flags = spin_lock(&sim->hc.queue_lock);
    if (usb_xfer_active(ep, x)) {
        if (e->active != x) sim->misuse++;
        e->active = NULL;
        usb_done(x, -ECANCELED);
    }
    spin_unlock(&sim->hc.queue_lock, flags);
}
static const struct usb_hcd_ops ops = {
    .port_state = port_state, .port_reset = port_reset, .port_disable = port_disable,
    .device_add = device_add, .device_remove = device_remove,
    .ep_add = ep_add, .ep_remove = ep_remove, .ep_reset = ep_reset,
    .submit = submit, .cancel = cancel,
};
static struct usb_hcd_ops assigning_ops;
struct sim_hc *sim_create(bool assigns, unsigned poll_ms)
{
    struct sim_hc *sim = host_malloc(sizeof(*sim), 16); /* controllers stay for ever */
    memset(sim, 0, sizeof(*sim));
    assigning_ops = ops;
    assigning_ops.device_address = device_address;
    list_init(&sim->endpoints);
    ktimer_init(&sim->timer, tick);
    sim->hc.name = "sim";
    sim->hc.ops = assigns ? &assigning_ops : &ops;
    sim->hc.ports = ARRAY_SIZE(sim->port);
    sim->hc.poll_ms = poll_ms;
    sim->hc.dma64 = true;
    return usb_hcd_register(&sim->hc) ? NULL : sim;
}
bool sim_ok(const struct sim_hc *sim)
{
    if (!sim->toggle_errors && !sim->address_conflicts && !sim->route_errors && !sim->misuse)
        return true;
    panic("bus: %u toggle errors, %u address conflicts, %u wrong routes, %u misuses",
          sim->toggle_errors, sim->address_conflicts, sim->route_errors, sim->misuse);
}
