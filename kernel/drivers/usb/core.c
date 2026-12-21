/* USB core: transfers, enumeration, driver binding and the "usb" thread.
 *
 * Only that thread adds and removes devices, so the topology needs no lock.
 * Transfers come from any thread and from completion functions; each endpoint
 * has a queue whose first entry is with the host controller. */
#define LOG_CHANNEL "usb"
#include "usb_core.h"

#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/sched.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>

enum { XFER_IDLE, XFER_QUEUED, XFER_ACTIVE, XFER_DONE };

static list_t buses = LIST_INIT(buses), devices = LIST_INIT(devices);
static struct usb_driver *drivers;
static bool drivers_changed;

static struct waitq thread_wait = WAITQ_INIT(thread_wait), idle_wait = WAITQ_INIT(idle_wait);
static struct thread *thread;
static bool thread_idle;
static u32 busy;                        /* usb_busy_begin() without _end() */

static struct spinlock notify_lock = SPINLOCK_INIT;
static list_t notified = LIST_INIT(notified);

const char *usb_speed_name(enum usb_speed speed)
{
    static const char *const names[] = {"low", "full", "high", "super", "super+"};
    return (unsigned)speed < ARRAY_SIZE(names) ? names[speed] : "unknown";
}

/* --- Transfers ------------------------------------------------------------------- */
void usb_xfer_init(struct usb_xfer *x, struct usb_device *dev, struct usb_endpoint *ep,
                   void *buf, u32 length, void (*complete)(struct usb_xfer *x), void *ctx)
{
    memset(x, 0, sizeof(*x));
    x->dev = dev;
    x->ep = ep;
    x->buf = buf;
    x->length = length;
    x->complete = complete;
    x->ctx = ctx;
    list_init(&x->node);
}
bool usb_dma_ok(const struct usb_device *dev, const void *buf, u32 length)
{
    if (!length) return true;
    if (!is_direct_mapped(buf)) return false;
    return dev->hc->dma64 || virt_to_phys(buf) + length <= 1ull << 32;
}

/* queue_lock held. */
static void finish(struct usb_xfer *x, int status)
{
    x->status = status;
    x->state = XFER_DONE;
    list_remove(&x->node);
    list_push_back(&x->dev->hc->done, &x->node);
}
void usb_done(struct usb_xfer *x, int status)
{
    struct usb_endpoint *ep = x->ep;
    finish(x, status);
    while (!list_empty(&ep->queue)) {
        x = list_first(&ep->queue, struct usb_xfer, node);
        x->state = XFER_ACTIVE;
        int error = x->dev->gone ? -ENODEV : x->dev->hc->ops->submit(x);
        if (!error) break;
        finish(x, error);
    }
}
/* Runs the completion functions of finished transfers. */
void usb_giveback(struct usb_hcd *hc)
{
    for (;;) {
        irqflags_t flags = spin_lock(&hc->queue_lock);
        struct list_node *node = list_pop_front(&hc->done);
        struct usb_xfer *x = node ? list_entry(node, struct usb_xfer, node) : NULL;
        if (x) x->state = XFER_IDLE;
        spin_unlock(&hc->queue_lock, flags);
        if (!x) return;
        if (x->status == -ECANCELED && x->dev->gone) x->status = -ENODEV;
        /* No answer usually means that the plug was pulled: look right away. */
        if (x->status == -EIO && !x->dev->gone)
            usb_hub_port_changed(x->dev->hub, x->dev->port, false);
        flags = irq_save();
        if (x->complete) x->complete(x);
        irq_restore(flags);
    }
}

int usb_submit(struct usb_xfer *x)
{
    struct usb_endpoint *ep = x->ep;
    struct usb_hcd *hc = x->dev->hc;
    if (ep->type == USB_EP_CONTROL) x->length = x->setup.length;
    int error = 0;
    irqflags_t flags = spin_lock(&hc->queue_lock);
    if (x->state != XFER_IDLE) error = -EBUSY;
    else if (x->dev->gone || hc->dead) error = -ENODEV;
    else if (x->reject) error = -ECANCELED;
    else if (!ep->enabled || !usb_dma_ok(x->dev, x->buf, x->length)) error = -EINVAL;
    if (!error) {
        x->actual = 0;
        x->status = -EINPROGRESS;
        bool first = list_empty(&ep->queue);
        list_push_back(&ep->queue, &x->node);
        x->state = first ? XFER_ACTIVE : XFER_QUEUED;
        if (first && (error = hc->ops->submit(x))) {
            list_remove(&x->node);
            x->state = XFER_IDLE;
            x->status = error;
        }
    }
    spin_unlock(&hc->queue_lock, flags);
    return error;
}

/* Take x off its endpoint; its completion is due afterwards.  While this waits
 * for the lock x may end by itself and even cease to exist, so look only at the
 * queue afterwards. */
static void withdraw(struct usb_hcd *hc, struct usb_endpoint *ep, struct usb_xfer *x)
{
    irqflags_t flags = spin_lock(&hc->queue_lock);
    bool active = usb_xfer_active(ep, x);
    if (!active && x->state == XFER_QUEUED) finish(x, -ECANCELED);
    spin_unlock(&hc->queue_lock, flags);
    if (!active) return;
    mutex_lock(&hc->lock);
    if (usb_xfer_active(ep, x)) hc->ops->cancel(x);
    mutex_unlock(&hc->lock);
}
void usb_cancel(struct usb_xfer *x)
{
    struct usb_hcd *hc = x->dev->hc;
    x->reject = true;
    withdraw(hc, x->ep, x);
    usb_giveback(hc);
    x->reject = false;
}
/* End every transfer of an endpoint that accepts no new ones. */
static void flush_endpoint(struct usb_device *dev, struct usb_endpoint *ep)
{
    while (!list_empty(&ep->queue)) {
        withdraw(dev->hc, ep, list_last(&ep->queue, struct usb_xfer, node));
        usb_giveback(dev->hc);
    }
}

struct waiter {
    struct waitq wait;
    bool done;
};
static void wake_waiter(struct usb_xfer *x)
{
    struct waiter *w = x->ctx;
    w->done = true;
    waitq_wake_all(&w->wait);
}
/* Submit and wait, through a copy if the controller cannot reach the buffer. */
static int run(struct usb_xfer *x, bool in, u32 timeout_ms)
{
    struct usb_device *dev = x->dev;
    void *buf = x->buf, *copy = NULL;
    u32 length = x->length;
    if (!usb_dma_ok(dev, buf, length)) {
        paddr_t pa;
        copy = dma_alloc(length, &pa);
        if (!copy) return -ENOMEM;
        if (!in) memcpy(copy, buf, length);
        x->buf = copy;
    }
    struct waiter w = {.done = false};
    waitq_init(&w.wait);
    x->complete = wake_waiter;
    x->ctx = &w;
    usb_get(dev);
    int error = usb_submit(x);
    if (!error) {
        if (wait_event_timeout_nointr(&w.wait, w.done, timeout_ms * NSEC_PER_MSEC)) {
            usb_cancel(x);              /* unless it ends at the last moment */
            if (x->status == -ECANCELED) x->status = -ETIMEDOUT;
        }
        error = x->status;
    }
    if (copy) {
        if (in) memcpy(buf, copy, MIN(x->actual, length));
        dma_free(copy, length);
    }
    usb_put(dev);
    return error;
}
int usb_control(struct usb_device *dev, u8 type, u8 request, u16 value, u16 index,
                void *data, u16 length, u32 timeout_ms)
{
    struct usb_xfer x;
    usb_xfer_init(&x, dev, &dev->ep0, data, length, NULL, NULL);
    x.setup = (struct usb_setup){type, request, value, index, length};
    int error = run(&x, type & USB_DIR_IN, timeout_ms);
    return error ? error : (int)x.actual;
}
int usb_transfer(struct usb_device *dev, struct usb_endpoint *ep, void *buf, u32 length,
                 u32 *actual, u32 timeout_ms)
{
    struct usb_xfer x;
    usb_xfer_init(&x, dev, ep, buf, length, NULL, NULL);
    int error = run(&x, usb_ep_in(ep), timeout_ms);
    if (actual) *actual = x.actual;
    return error;
}
int usb_get_descriptor(struct usb_device *dev, u8 type, u8 index, void *buf, u16 size)
{
    int n = -EIO;
    for (int attempt = 0; attempt < 3; attempt++) {
        n = usb_control(dev, USB_DIR_IN, USB_REQ_GET_DESCRIPTOR, (u16)(type << 8 | index), 0, buf,
                        size, USB_TIMEOUT / 5);
        if (n > 0 || n == -EPIPE || n == -ENODEV || n == -ENOMEM) break;
    }
    return n ? n : -EIO;
}

/* --- Endpoints ------------------------------------------------------------------- */
static struct usb_endpoint *enabled_endpoint(struct usb_device *dev, u8 address)
{
    const struct usb_config *c = dev->config;
    for (u32 i = 0; i < c->interface_count; i++) {
        struct usb_altsetting *alt = c->interface[i].alt;
        for (u8 e = 0; e < alt->endpoint_count; e++)
            if (alt->endpoint[e].enabled && alt->endpoint[e].address == address)
                return &alt->endpoint[e];
    }
    return NULL;
}
static void disable_endpoints(struct usb_interface *intf)
{
    struct usb_device *dev = intf->dev;
    for (u8 i = 0; i < intf->alt->endpoint_count; i++) {
        struct usb_endpoint *ep = &intf->alt->endpoint[i];
        if (!ep->enabled) continue;
        ep->enabled = false;
        flush_endpoint(dev, ep);
        mutex_lock(&dev->hc->lock);
        dev->hc->ops->ep_remove(dev, ep);
        mutex_unlock(&dev->hc->lock);
    }
}
static int enable_endpoints(struct usb_interface *intf)
{
    struct usb_device *dev = intf->dev;
    for (u8 i = 0; i < intf->alt->endpoint_count; i++) {
        struct usb_endpoint *ep = &intf->alt->endpoint[i];
        int error = enabled_endpoint(dev, ep->address) ? -EPROTO : 0;
        mutex_lock(&dev->hc->lock);
        if (!error) error = dev->gone ? -ENODEV : dev->hc->ops->ep_add(dev, ep);
        mutex_unlock(&dev->hc->lock);
        if (error) {
            disable_endpoints(intf);
            return error;
        }
        ep->enabled = true;
    }
    return 0;
}

int usb_clear_halt(struct usb_device *dev, struct usb_endpoint *ep)
{
    int error = usb_control(dev, USB_RECIP_ENDPOINT, USB_REQ_CLEAR_FEATURE,
                            USB_FEATURE_ENDPOINT_HALT, ep->address, NULL, 0, USB_TIMEOUT);
    if (error < 0) return error;
    mutex_lock(&dev->hc->lock);
    if (dev->gone || !ep->enabled) error = -ENODEV;
    else if (!list_empty(&ep->queue)) error = -EBUSY;
    else error = dev->hc->ops->ep_reset(dev, ep);
    mutex_unlock(&dev->hc->lock);
    return error;
}
int usb_set_interface(struct usb_interface *intf, u8 alternate)
{
    struct usb_altsetting *alt = intf->alts;
    while (alt && alt->number != alternate) alt = alt->next;
    if (!alt) return -EINVAL;
    disable_endpoints(intf);
    int error = usb_control(intf->dev, USB_RECIP_INTERFACE, USB_REQ_SET_INTERFACE, alternate,
                            intf->number, NULL, 0, USB_TIMEOUT);
    /* Devices with a single setting may refuse the request. */
    if (error == -EPIPE && !intf->alts->next) error = 0;
    if (error >= 0) {
        intf->alt = alt;
        error = 0;
    }
    int enabled = enable_endpoints(intf);
    return error ? error : enabled;
}

/* --- Drivers --------------------------------------------------------------------- */
static const struct usb_id *match(const struct usb_driver *driver, const struct usb_interface *intf)
{
    const struct usb_device_desc *d = &intf->dev->desc;
    const struct usb_altsetting *alt = intf->alt;
    for (const struct usb_id *id = driver->ids; id->vendor || id->product || id->class_code; id++)
        if ((id->vendor == USB_ANY_ID || id->vendor == d->vendor) &&
            (id->product == USB_ANY_ID || id->product == d->product) &&
            (id->class_code == USB_ANY_CLASS || id->class_code == alt->class_code) &&
            (id->subclass == USB_ANY_CLASS || id->subclass == alt->subclass) &&
            (id->protocol == USB_ANY_CLASS || id->protocol == alt->protocol))
            return id;
    return NULL;
}
static void bind(struct usb_interface *intf)
{
    for (struct usb_driver *driver = drivers; driver && !intf->driver; driver = driver->next) {
        const struct usb_id *id = match(driver, intf);
        if (!id) continue;
        int error = enable_endpoints(intf);
        for (int attempt = 0; !error; attempt++) {
            intf->driver = driver;      /* probe() may already use usb_notify() */
            error = driver->probe(intf, id);
            if (!error) return;
            intf->driver = NULL;
            intf->priv = NULL;
            /* A transfer that failed may have been disturbed: try again. */
            bool transfer = error == -EIO || error == -ETIMEDOUT || error == -EPIPE ||
                            error == -EOVERFLOW;
            if (transfer && attempt < 2 && !intf->dev->gone) error = 0;
        }
        disable_endpoints(intf);
        if (error != -ENODEV)
            kwarn("%s: driver %s failed on interface %u: error %d", intf->dev->path, driver->name,
                  intf->number, -error);
    }
}
static void bind_all(struct usb_device *dev)
{
    for (u32 i = 0; i < dev->config->interface_count && !dev->gone; i++)
        if (!dev->config->interface[i].driver) bind(&dev->config->interface[i]);
}
int usb_register_driver(struct usb_driver *driver)
{
    if (!driver->ids || !driver->probe || !driver->disconnect) return -EINVAL;
    driver->next = drivers;
    drivers = driver;
    drivers_changed = true;
    usb_wake_thread();
    return 0;
}
void usb_notify(struct usb_interface *intf)
{
    irqflags_t flags = spin_lock(&notify_lock);
    if (!list_linked(&intf->event_node)) list_push_back(&notified, &intf->event_node);
    spin_unlock(&notify_lock, flags);
    usb_wake_thread();
}
static struct usb_interface *next_notified(void)
{
    irqflags_t flags = spin_lock(&notify_lock);
    struct list_node *node = list_pop_front(&notified);
    spin_unlock(&notify_lock, flags);
    return node ? list_entry(node, struct usb_interface, event_node) : NULL;
}

/* --- Enumeration ----------------------------------------------------------------- */
void usb_get(struct usb_device *dev) { dev->refcount++; }
void usb_put(struct usb_device *dev)
{
    ASSERT(dev->refcount > 0);
    if (--dev->refcount) return;
    usb_free_config(dev->config);
    kfree(dev);
}

static u8 address_alloc(struct usb_hcd *hc)
{
    for (u8 a = 1; a < 128; a++) {
        if (hc->addresses[a / 32] & BIT(a % 32)) continue;
        hc->addresses[a / 32] |= BIT(a % 32);
        return a;
    }
    return 0;
}
static int assign_address(struct usb_device *dev)
{
    struct usb_hcd *hc = dev->hc;
    int error;
    if (hc->ops->device_address) {
        mutex_lock(&hc->lock);
        error = hc->ops->device_address(dev);
        mutex_unlock(&hc->lock);
    } else {
        u8 address = address_alloc(hc);
        if (!address) return -ENOSPC;
        error = usb_control(dev, 0, USB_REQ_SET_ADDRESS, address, 0, NULL, 0, USB_TIMEOUT / 5);
        if (error < 0) hc->addresses[address / 32] &= ~BIT(address % 32);
        else dev->address = address;
    }
    msleep(10);                         /* at least 2 ms for the device to follow */
    return MIN(error, 0);
}

static int read_device_desc(struct usb_device *dev)
{
    struct usb_hcd *hc = dev->hc;
    struct usb_device_desc *d = &dev->desc;
    /* The first eight bytes arrive whatever the size of endpoint 0 is. */
    int n = usb_get_descriptor(dev, USB_DT_DEVICE, 0, d, 8);
    if (n < 0) return n;
    if (n < 8 || d->type != USB_DT_DEVICE) return -EPROTO;
    u16 size = dev->speed >= USB_SPEED_SUPER ? (d->max_packet0 == 9 ? 512 : 0) : d->max_packet0;
    if (size != dev->ep0.max_packet) {
        if (size != 8 && size != 16 && size != 32 && size != 64) return -EPROTO;
        dev->ep0.max_packet = size;
        mutex_lock(&hc->lock);
        int error = hc->ops->ep0_update ? hc->ops->ep0_update(dev) : 0;
        mutex_unlock(&hc->lock);
        if (error) return error;
    }
    n = usb_get_descriptor(dev, USB_DT_DEVICE, 0, d, sizeof(*d));
    if (n < 0) return n;
    return n < (int)sizeof(*d) ? -EPROTO : usb_check_device_desc(d, dev->speed);
}

static struct usb_config *read_config(struct usb_device *dev, u8 index)
{
    u8 head[9];
    int n = usb_get_descriptor(dev, USB_DT_CONFIG, index, head, sizeof(head));
    if (n < 0) return ERR_PTR(n);
    u32 total = head[2] | (u32)head[3] << 8;
    if (n < (int)sizeof(head) || head[1] != USB_DT_CONFIG || total < sizeof(head))
        return ERR_PTR(-EPROTO);
    total = MIN(total, (u32)USB_MAX_CONFIG_BYTES);
    u8 *raw = kmalloc(total);
    if (!raw) return ERR_PTR(-ENOMEM);
    n = usb_get_descriptor(dev, USB_DT_CONFIG, index, raw, (u16)total);
    struct usb_config *c = n < 0 ? ERR_PTR(n) : usb_parse_config(raw, (u32)n, dev->speed);
    if (IS_ERR(c)) {
        kfree(raw);
        return c;
    }
    for (u32 i = 0; i < c->interface_count; i++) c->interface[i].dev = dev;
    return c;
}
static bool has_driver(const struct usb_config *c)
{
    for (u32 i = 0; i < c->interface_count; i++)
        for (struct usb_driver *driver = drivers; driver; driver = driver->next)
            if (match(driver, &c->interface[i])) return true;
    return false;
}
/* The first configuration that a driver wants, else simply the first. */
static int choose_config(struct usb_device *dev)
{
    int error = -EPROTO;
    for (u8 i = 0; i < MIN(dev->desc.configurations, 8); i++) {
        struct usb_config *c = read_config(dev, i);
        if (IS_ERR(c)) {
            error = (int)PTR_ERR(c);
            if (error == -ENODEV) break;
            continue;
        }
        bool wanted = has_driver(c);
        if (!dev->config || wanted) {
            usb_free_config(dev->config);
            dev->config = c;
        } else {
            usb_free_config(c);
        }
        if (wanted) break;
    }
    return dev->config ? 0 : error;
}

static void read_strings(struct usb_device *dev)
{
    const struct {
        u8 index;
        char *out;
        size_t size;
    } want[] = {
        {dev->desc.manufacturer_string, dev->manufacturer, sizeof(dev->manufacturer)},
        {dev->desc.product_string, dev->product, sizeof(dev->product)},
        {dev->desc.serial_string, dev->serial, sizeof(dev->serial)},
    };
    if (!want[0].index && !want[1].index && !want[2].index) return;
    u8 *buf = kmalloc(255);
    if (!buf) return;
    /* String 0 lists the languages; without a usable list assume US English. */
    u16 language = 0x0409;
    int n = usb_control(dev, USB_DIR_IN, USB_REQ_GET_DESCRIPTOR, USB_DT_STRING << 8, 0, buf, 255,
                        USB_TIMEOUT / 5);
    if (n >= 4 && buf[1] == USB_DT_STRING && buf[0] >= 4) language = (u16)(buf[2] | buf[3] << 8);
    for (size_t i = 0; i < ARRAY_SIZE(want) && n != -ETIMEDOUT && n != -ENODEV; i++) {
        if (!want[i].index) continue;
        n = usb_control(dev, USB_DIR_IN, USB_REQ_GET_DESCRIPTOR,
                        (u16)(USB_DT_STRING << 8 | want[i].index), language, buf, 255,
                        USB_TIMEOUT / 5);
        if (n > 0) usb_parse_string(buf, (size_t)n, want[i].out, want[i].size);
    }
    kfree(buf);
}

const char *usb_device_name(const struct usb_device *dev, char *buf, size_t size)
{
    static const struct { u8 class_code; const char *name; } kinds[] = {
        {0x01, "Audio device"}, {0x02, "Communication device"}, {USB_CLASS_HID, "Input device"},
        {0x06, "Camera"}, {0x07, "Printer"}, {USB_CLASS_STORAGE, "Storage device"},
        {USB_CLASS_HUB, "Hub"}, {0x0b, "Smart card reader"}, {0x0e, "Video device"},
        {0xe0, "Wireless adapter"},
    };
    if (dev->product[0]) {
        bool repeated = !strncmp(dev->product, dev->manufacturer, strlen(dev->manufacturer));
        snprintf(buf, size, "%s%s%s", repeated ? "" : dev->manufacturer, repeated ? "" : " ",
                 dev->product);
        return buf;
    }
    u8 class_code = dev->desc.class_code;
    if (!class_code && dev->config) class_code = dev->config->interface[0].alt->class_code;
    const char *kind = "Device";
    for (size_t i = 0; i < ARRAY_SIZE(kinds); i++)
        if (kinds[i].class_code == class_code) kind = kinds[i].name;
    snprintf(buf, size, "%s%s%s", dev->manufacturer, dev->manufacturer[0] ? " " : "", kind);
    return buf;
}

static void place(struct usb_device *dev, struct usb_device *parent, unsigned port)
{
    dev->parent = parent;
    dev->port = (u8)port;
    if (!parent) {
        dev->root_port = (u8)port;
        snprintf(dev->path, sizeof(dev->path), "%u-%u", dev->hc->number, port);
        return;
    }
    dev->level = parent->level + 1;
    dev->root_port = parent->root_port;
    dev->route = parent->route | MIN(port, 15u) << 4 * (dev->level - 1);
    snprintf(dev->path, sizeof(dev->path), "%s.%u", parent->path, port);
    if (dev->speed > USB_SPEED_FULL) return;
    if (parent->speed == USB_SPEED_HIGH) dev->tt = parent, dev->tt_port = (u8)port;
    else dev->tt = parent->tt, dev->tt_port = parent->tt_port;
}

static void device_release(struct usb_device *dev)
{
    struct usb_hcd *hc = dev->hc;
    dev->gone = true;
    flush_endpoint(dev, &dev->ep0);
    mutex_lock(&hc->lock);
    if (dev->ep0.enabled) hc->ops->device_remove(dev);
    dev->ep0.enabled = false;
    mutex_unlock(&hc->lock);
    if (!hc->ops->device_address && dev->address)
        hc->addresses[dev->address / 32] &= ~BIT(dev->address % 32);
    usb_put(dev);
}
struct usb_device *usb_enumerate(struct usb_hub *hub, struct usb_hcd *hc,
                                 struct usb_device *parent, unsigned port, enum usb_speed speed)
{
    static const u16 first_guess[] = {8, 8, 64, 512, 512};
    struct usb_device *dev = kzalloc(sizeof(*dev));
    if (!dev) return ERR_PTR(-ENOMEM);
    dev->refcount = 1;
    dev->hc = hc;
    dev->hub = hub;
    dev->speed = speed;
    list_init(&dev->node);
    list_init(&dev->ep0.queue);
    dev->ep0.max_packet = first_guess[speed];
    place(dev, parent, port);

    mutex_lock(&hc->lock);
    int error = hc->ops->device_add(dev);
    dev->ep0.enabled = !error;
    mutex_unlock(&hc->lock);
    if (!error) error = assign_address(dev);
    if (!error) error = read_device_desc(dev);
    if (!error) error = choose_config(dev);
    if (!error) {
        read_strings(dev);
        error = MIN(usb_control(dev, 0, USB_REQ_SET_CONFIGURATION, dev->config->value, 0, NULL, 0,
                                USB_TIMEOUT), 0);
    }
    if (error) {
        kdebug("%s: enumeration failed: error %d", dev->path, -error);
        device_release(dev);
        return ERR_PTR(error);
    }
    char name[96];
    kinfo("%s: %s (%04x:%04x, %s speed)", dev->path, usb_device_name(dev, name, sizeof(name)),
          dev->desc.vendor, dev->desc.product, usb_speed_name(speed));
    list_push_back(&devices, &dev->node);
    bind_all(dev);
    return dev;
}

void usb_disconnect(struct usb_device *dev)
{
    kinfo("%s: disconnected", dev->path);
    dev->gone = true;
    list_remove(&dev->node);
    /* End all transfers first: threads inside a driver return with -ENODEV. */
    flush_endpoint(dev, &dev->ep0);
    struct usb_config *c = dev->config;
    for (u32 i = 0; i < c->interface_count; i++)
        for (u8 e = 0; e < c->interface[i].alt->endpoint_count; e++)
            flush_endpoint(dev, &c->interface[i].alt->endpoint[e]);
    for (u32 i = c->interface_count; i-- > 0;) {
        struct usb_interface *intf = &c->interface[i];
        if (intf->driver) intf->driver->disconnect(intf);
        intf->driver = NULL;
        intf->priv = NULL;
        irqflags_t flags = spin_lock(&notify_lock);
        list_remove(&intf->event_node);
        spin_unlock(&notify_lock, flags);
        disable_endpoints(intf);
    }
    device_release(dev);
}
void usb_reset_later(struct usb_device *dev)
{
    if (!dev->gone) usb_hub_port_changed(dev->hub, dev->port, true);
}

/* --- Host controllers and the thread --------------------------------------------- */
void usb_wake_thread(void) { waitq_wake_all(&thread_wait); }

static bool buses_changed(void)
{
    struct usb_hcd *hc;
    list_for_each(hc, &buses, node)
        if ((hc->root != NULL) == hc->dead) return true;
    return false;
}
static bool work_pending(void)
{
    return drivers_changed || !list_empty(&notified) || buses_changed() || usb_hubs_pending();
}
static void usb_thread(void *arg)
{
    u64 poll = WAIT_FOREVER;
    for (;;) {
        thread_idle = true;
        waitq_wake_all(&idle_wait);
        wait_event_timeout_nointr(&thread_wait, work_pending(), poll);
        thread_idle = false;

        struct usb_hcd *hc;
        list_for_each(hc, &buses, node) {
            if (hc->dead && hc->root) {
                usb_root_hub_clear(hc);
            } else if (!hc->dead && !hc->root && usb_root_hub_create(hc)) {
                kerr("%s: out of memory", hc->name);
                hc->dead = true;
            }
        }
        if (drivers_changed) {
            struct usb_device *dev;
            drivers_changed = false;
            list_for_each(dev, &devices, node) bind_all(dev);
        }
        poll = usb_hubs_work();
        struct usb_interface *intf;
        while ((intf = next_notified()))
            if (intf->driver && intf->driver->event) intf->driver->event(intf);
    }
}

void usb_hcd_init(struct usb_hcd *hc, const char *name, const struct usb_hcd_ops *ops, void *priv)
{
    hc->name = name;
    hc->ops = ops;
    hc->priv = priv;
    mutex_init(&hc->lock);
    hc->queue_lock = (struct spinlock)SPINLOCK_INIT;
    list_init(&hc->done);
    hc->addresses[0] = 1;               /* 0 is the default address */
}
int usb_hcd_register(struct usb_hcd *hc)
{
    static unsigned next_number = 1;
    if (!thread) {
        thread = kthread_create("usb", usb_thread, NULL);
        if (!thread || IS_ERR(thread)) {
            thread = NULL;
            return -ENOMEM;
        }
    }
    hc->number = next_number++;
    hc->registered_ns = ktime_ns();
    list_push_back(&buses, &hc->node);
    usb_wake_thread();
    return 0;
}
void usb_hcd_died(struct usb_hcd *hc)
{
    if (hc->dead) return;
    hc->dead = true;
    kerr("%s: the host controller failed; its devices are lost", hc->name);
    usb_wake_thread();
}

void usb_busy_begin(void) { busy++; }
void usb_busy_end(void)
{
    ASSERT(busy > 0);
    if (!--busy) waitq_wake_all(&idle_wait);
}
/* The root filesystem may be on a USB disk: wait until everything that was
 * plugged in at power-on is there. */
static int usb_settle(void)
{
    if (thread && wait_event_timeout_nointr(&idle_wait, thread_idle && !busy && !work_pending(),
                                            8 * NSEC_PER_SEC))
        kwarn("devices are still starting");
    return 0;
}
INITCALL_LATE(usb_settle);

/* --- sysinfo(SYSINFO_USB) -------------------------------------------------------- */
static ssize_t usb_sysinfo(void *buf, size_t size, uintptr_t arg)
{
    struct si_usb *out = buf;
    size_t n = 0, room = size / sizeof(*out);
    struct usb_device *dev;
    list_for_each(dev, &devices, node) {
        if (n++ >= room) continue;
        struct si_usb *si = &out[n - 1];
        memset(si, 0, sizeof(*si));
        si->bus = (u8)dev->hc->number;
        si->addr = dev->address;
        si->speed = (u8)dev->speed;
        si->class_code = dev->desc.class_code;
        si->vendor = dev->desc.vendor;
        si->product = dev->desc.product;
        usb_device_name(dev, si->name, sizeof(si->name));
        const struct usb_config *c = dev->config;
        if (!si->class_code) si->class_code = c->interface[0].alt->class_code;
        for (u32 i = 0; i < c->interface_count; i++) {
            const struct usb_driver *driver = c->interface[i].driver;
            if (!driver || strstr(si->driver, driver->name)) continue;
            if (si->driver[0]) strlcat(si->driver, ",", sizeof(si->driver));
            strlcat(si->driver, driver->name, sizeof(si->driver));
        }
    }
    return (ssize_t)(n * sizeof(*out));
}
static int usb_init(void) { return sysinfo_register(SYSINFO_USB, usb_sysinfo); }
INITCALL_CORE(usb_init);
