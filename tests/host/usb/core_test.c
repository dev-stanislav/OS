/* The USB core and the hub driver on a simulated bus. */
#include "sim.h"

#include <kernel/ktest.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <minios/sysinfo.h>

#define SECONDS(n) ((n) * NSEC_PER_SEC)

/* --- A driver for the widget --------------------------------------------------------- */
static struct usb_interface *widget;    /* bound right now */
static unsigned probes, disconnects, events;
static int probe_error;
static int widget_probe(struct usb_interface *intf, const struct usb_id *id)
{
    probes++;
    if (probe_error) return probe_error;
    widget = intf;
    intf->priv = &widget;
    return 0;
}
static void widget_disconnect(struct usb_interface *intf)
{
    disconnects++;
    widget = NULL;
}
static void widget_event(struct usb_interface *intf) { events++; }
static const struct usb_id widget_ids[] = {USB_ID(0xcafe, 0x0001), USB_ID_END};
static struct usb_driver widget_driver = {
    .name = "widget", .ids = widget_ids, .probe = widget_probe,
    .disconnect = widget_disconnect, .event = widget_event,
};
static struct sim_hc *buses[2];         /* without and with interrupts, addresses */
static bool setup(void)
{
    if (!buses[0]) {
        usb_register_driver(&widget_driver);
        buses[0] = sim_create(false, 250);
        buses[1] = sim_create(true, 0);
        if (!buses[0] || !buses[1]) return false;
        host_run_for(SECONDS(1));
    }
    for (int i = 0; i < 2; i++) {       /* a failed test may have left devices */
        buses[i]->fail_at = buses[i]->cancel_us = 0;
        for (int k = 0; k < 4; k++) {
            if (!buses[i]->port[k].dev) continue;
            sim_unplug(buses[i], &buses[i]->port[k]);
            host_run_for(SECONDS(10));
        }
    }
    probe_error = 0;
    probes = disconnects = events = 0;
    return true;
}
static struct usb_endpoint *pipe(enum usb_ep_type type, u8 direction)
{
    return usb_find_endpoint(widget, type, direction);
}
static size_t list_devices(struct si_usb *out, size_t max)
{
    ssize_t n = sim_sysinfo(SYSINFO_USB, out, max * sizeof(*out));
    return n < 0 ? 0 : (size_t)n / sizeof(*out);
}

KTEST(usb_enumeration)
{
    KEXPECT(setup());
    static struct sim_widget w[2];
    for (int bus = 0; bus < 2; bus++) {
        for (enum usb_speed speed = USB_SPEED_FULL; speed <= USB_SPEED_SUPER; speed++) {
            struct sim_hc *sim = buses[bus];
            size_t memory = host_live_allocations();
            setup();
            sim_widget(&w[bus], speed);
            sim_plug(sim, &sim->port[1], &w[bus].d);
            host_run_for(SECONDS(1));
            KEXPECT(widget && probes == 1);
            struct usb_device *dev = widget->dev;
            KEXPECT(dev->address && dev->address == w[bus].d.address);
            KEXPECT(dev->speed == speed && dev->desc.vendor == 0xcafe && dev->root_port == 2);
            KEXPECT_EQ(dev->ep0.max_packet, speed >= USB_SPEED_SUPER ? 512 : 64);
            KEXPECT(!strcmp(dev->product, "Widget") && !strcmp(dev->serial, "0001"));
            KEXPECT(!strcmp(dev->path, bus ? "2-2" : "1-2"));
            KEXPECT_EQ(w[bus].d.configuration, 1);
            KEXPECT(pipe(USB_EP_BULK, USB_DIR_IN)->address == 0x81);
            KEXPECT(pipe(USB_EP_INTERRUPT, USB_DIR_IN)->address == 0x83);
            KEXPECT(!pipe(USB_EP_INTERRUPT, USB_DIR_OUT));
            struct si_usb si[4];
            KEXPECT_EQ(list_devices(NULL, 0), 1);
            KEXPECT_EQ(list_devices(si, 4), 1);
            KEXPECT(si[0].bus == bus + 1 && si[0].addr == dev->address && si[0].class_code == 0xff);
            KEXPECT(!strcmp(si[0].name, "Example Widget") && !strcmp(si[0].driver, "widget"));

            sim_unplug(sim, &sim->port[1]);
            host_run_for(SECONDS(1));
            KEXPECT(!widget && disconnects == 1 && list_devices(NULL, 0) == 0);
            KEXPECT_EQ(sim->devices, 0);
            KEXPECT_EQ(host_live_allocations(), memory);
            KEXPECT(sim_ok(sim));
        }
    }
}

KTEST(usb_transfers)
{
    KEXPECT(setup());
    static struct sim_widget w;
    static u8 out[6000], in[6000];
    for (int bus = 0; bus < 2; bus++) {
        struct sim_hc *sim = buses[bus];
        sim_widget(&w, USB_SPEED_HIGH);
        sim_plug(sim, &sim->port[0], &w.d);
        host_run_for(SECONDS(1));
        KEXPECT(widget != NULL);
        struct usb_device *dev = widget->dev;
        struct usb_endpoint *to = pipe(USB_EP_BULK, USB_DIR_OUT);
        struct usb_endpoint *from = pipe(USB_EP_BULK, USB_DIR_IN);
        for (u32 n = 1; n < sizeof(out); n = n * 3 + 1) {
            u32 actual = 0;
            for (u32 i = 0; i < n; i++) out[i] = (u8)(i * 7 + n);
            KEXPECT_EQ(usb_transfer(dev, to, out, n, &actual, 1000), 0);
            KEXPECT_EQ(actual, n);
            KEXPECT_EQ(usb_transfer(dev, from, in, sizeof(in), &actual, 1000), 0);
            KEXPECT(actual == n && !memcmp(in, out, n));
        }
        /* Nothing to read: the time runs out, and afterwards all is well. */
        u32 actual = 99;
        u64 start = ktime_ns();
        KEXPECT_EQ(usb_transfer(dev, from, in, 64, &actual, 300), -ETIMEDOUT);
        KEXPECT(actual == 0 && ktime_ns() - start >= 300 * NSEC_PER_MSEC);
        KEXPECT(ktime_ns() - start < 400 * NSEC_PER_MSEC && list_empty(&from->queue));
        KEXPECT_EQ(usb_transfer(dev, to, out, 5, &actual, 300), 0);
        KEXPECT_EQ(usb_transfer(dev, from, in, 64, &actual, 300), 0);
        KEXPECT_EQ(actual, 5);
        /* A control request that the device refuses, and one it ignores. */
        KEXPECT_EQ(usb_control(dev, USB_DIR_IN | USB_TYPE_VENDOR, 1, 2, 3, in, 4, 500), -EPIPE);
        w.d.mute = true;
        KEXPECT_EQ(usb_control(dev, USB_DIR_IN, USB_REQ_GET_STATUS, 0, 0, in, 2, 500), -ETIMEDOUT);
        w.d.mute = false;
        /* A halted endpoint stays halted until it is cleared. */
        w.d.halted[1] |= 2;
        KEXPECT_EQ(usb_transfer(dev, from, in, 64, &actual, 300), -EPIPE);
        KEXPECT_EQ(usb_transfer(dev, from, in, 64, &actual, 300), -EPIPE);
        KEXPECT_EQ(usb_clear_halt(dev, from), 0);
        KEXPECT_EQ(usb_transfer(dev, to, out, 700, &actual, 300), 0);
        KEXPECT_EQ(usb_transfer(dev, from, in, 1024, &actual, 300), 0);
        KEXPECT_EQ(actual, 700);
        /* The other setting has different endpoints. */
        KEXPECT_EQ(usb_set_interface(widget, 7), -EINVAL);
        KEXPECT_EQ(usb_set_interface(widget, 1), 0);
        KEXPECT(!pipe(USB_EP_BULK, USB_DIR_OUT) && !to->enabled);
        KEXPECT_EQ(usb_transfer(dev, to, out, 1, &actual, 300), -EINVAL);
        w.events = 1;
        KEXPECT_EQ(usb_transfer(dev, pipe(USB_EP_INTERRUPT, USB_DIR_IN), in, 8, &actual, 300), 0);
        KEXPECT_EQ(usb_set_interface(widget, 0), 0);
        KEXPECT_EQ(usb_transfer(dev, to, out, 6000, &actual, 300), 0);
        sim_unplug(sim, &sim->port[0]);
        host_run_for(SECONDS(1));
        KEXPECT(!widget && sim_ok(sim));
    }
}

/* --- Asynchronous transfers and cancelling ------------------------------------------------ */
struct counter {
    unsigned done;
    int last;
    bool again;                         /* submit it once more */
    int submit_error;
};
static void count_completion(struct usb_xfer *x)
{
    struct counter *c = x->ctx;
    c->done++;
    c->last = x->status;
    if (c->again) c->submit_error = usb_submit(x);
}
KTEST(usb_cancel_and_queues)
{
    KEXPECT(setup());
    static struct sim_widget w;
    static u8 buf[4][64];
    for (int round = 0; round < 6; round++) {
        struct sim_hc *sim = buses[round % 2];
        sim->cancel_us = (const u32[]){0, 100, 2000}[round / 2];        /* races with completion */
        sim_widget(&w, USB_SPEED_FULL);
        sim_plug(sim, &sim->port[0], &w.d);
        host_run_for(SECONDS(1));
        KEXPECT(widget != NULL);
        struct usb_endpoint *ep = pipe(USB_EP_INTERRUPT, USB_DIR_IN);
        struct counter c[4] = {{0}};
        struct usb_xfer x[4];
        for (int i = 0; i < 4; i++) {
            usb_xfer_init(&x[i], widget->dev, ep, buf[i], 8, count_completion, &c[i]);
            KEXPECT_EQ(usb_submit(&x[i]), 0);
            KEXPECT_EQ(usb_submit(&x[i]), -EBUSY);
        }
        host_run_for(NSEC_PER_MSEC * 20);
        KEXPECT(!c[0].done && !c[1].done);
        usb_cancel(&x[2]);              /* only waiting in the queue */
        KEXPECT(c[2].done == 1 && c[2].last == -ECANCELED && !c[0].done);
        usb_cancel(&x[2]);              /* harmless */
        KEXPECT_EQ(c[2].done, 1);
        usb_cancel(&x[0]);              /* the active one: the next one starts */
        KEXPECT(c[0].done == 1 && c[0].last == -ECANCELED);
        w.events = 1;
        host_run_for(NSEC_PER_MSEC * 20);
        KEXPECT(c[1].done == 1 && c[1].last == 0 && x[1].actual == 1 && !c[3].done);
        w.events = 1;                   /* arrives while the transfer is cancelled */
        usb_cancel(&x[3]);
        KEXPECT(c[3].done == 1 && (c[3].last == 0 || c[3].last == -ECANCELED));
        w.events = 0;

        /* One that submits itself again, as drivers of keyboards do. */
        c[0] = (struct counter){.again = true};
        KEXPECT_EQ(usb_submit(&x[0]), 0);
        w.events = 5;
        host_run_for(NSEC_PER_MSEC * 20);
        KEXPECT(c[0].done == 5 && c[0].submit_error == 0 && buf[0][0] == 1);
        usb_cancel(&x[0]);
        KEXPECT(c[0].done == 6 && c[0].submit_error == -ECANCELED && list_empty(&ep->queue));
        KEXPECT_EQ(usb_submit(&x[0]), 0);
        /* ... and is pending when the plug is pulled. */
        c[1] = (struct counter){0};
        KEXPECT_EQ(usb_submit(&x[1]), 0);
        sim_unplug(sim, &sim->port[0]);
        host_run_for(SECONDS(1));
        KEXPECT(!widget && c[0].submit_error == -ENODEV && c[1].done == 1 && c[1].last != 0);
        KEXPECT(sim_ok(sim));
    }
}

static struct usb_device *blocked_dev;
static struct usb_endpoint *blocked_ep;
static void blocked_reader(void *arg)
{
    u8 buf[64];
    *(int *)arg = usb_transfer(blocked_dev, blocked_ep, buf, sizeof(buf), NULL, 60000);
    usb_put(blocked_dev);
}
KTEST(usb_unplug_wakes_threads)
{
    KEXPECT(setup());
    static struct sim_widget w;
    for (int round = 0; round < 4; round++) {
        struct sim_hc *sim = buses[round % 2];
        size_t memory = host_live_allocations();
        int result[2] = {1, 1};
        sim->cancel_us = round < 2 ? 0 : 500;
        sim_widget(&w, USB_SPEED_HIGH);
        sim_plug(sim, &sim->port[3], &w.d);
        host_run_for(SECONDS(1));
        KEXPECT(widget != NULL);
        blocked_dev = widget->dev;
        blocked_ep = pipe(USB_EP_BULK, USB_DIR_IN);
        for (int i = 0; i < 2; i++) {
            usb_get(blocked_dev);
            kthread_create("reader", blocked_reader, &result[i]);
        }
        host_run_for(SECONDS(1));
        KEXPECT(result[0] == 1 && result[1] == 1);
        sim_unplug(sim, &sim->port[3]);
        host_run_for(SECONDS(2));
        KEXPECT(result[0] < 0 && result[1] < 0 && !widget);
        KEXPECT_EQ(host_live_allocations(), memory);
        KEXPECT(sim_ok(sim) && sim->devices == 0);
    }
}

/* --- Hubs ---------------------------------------------------------------------------------- */
KTEST(usb_hubs)
{
    KEXPECT(setup());
    static struct sim_device hub[4];
    static struct sim_widget w[3];
    for (int bus = 0; bus < 2; bus++) {
        struct sim_hc *sim = buses[bus];
        size_t memory = host_live_allocations();
        setup();
        /* root port 3 - hub - port 2: hub - port 4: widget (full speed),
         *                `- port 1: widget; everything there from the start */
        sim_hub(&hub[0], USB_SPEED_HIGH, 4);
        sim_hub(&hub[1], USB_SPEED_HIGH, 7);
        sim_widget(&w[0], USB_SPEED_FULL);
        sim_widget(&w[1], USB_SPEED_HIGH);
        hub[0].port[1].dev = &hub[1], hub[0].port[1].status = 1, hub[0].port[1].change = 1;
        hub[0].port[0].dev = &w[1].d, hub[0].port[0].status = 1, hub[0].port[0].change = 1;
        hub[1].port[3].dev = &w[0].d, hub[1].port[3].status = 1, hub[1].port[3].change = 1;
        sim_plug(sim, &sim->port[2], &hub[0]);
        host_run_for(SECONDS(3));
        KEXPECT(probes == 2 && widget && list_devices(NULL, 0) == 4);
        struct si_usb si[4];
        list_devices(si, 4);
        KEXPECT(!strcmp(si[0].driver, "hub") && si[0].class_code == USB_CLASS_HUB);
        struct usb_device *dev = widget->dev;       /* the deepest came last */
        KEXPECT(!strcmp(dev->path, bus ? "2-3.2.4" : "1-3.2.4"));
        KEXPECT(dev->level == 2 && dev->route == 0x42 && dev->root_port == 3);
        KEXPECT(dev->tt == dev->parent && dev->tt_port == 4 && dev->parent->parent);
        KEXPECT(!dev->parent->tt);

        /* Plug and unplug below the second hub. */
        sim_unplug(sim, &hub[1].port[3]);
        host_run_for(SECONDS(1));
        KEXPECT(disconnects == 1 && list_devices(NULL, 0) == 3);
        sim_widget(&w[2], USB_SPEED_LOW);
        w[2].d.desc = (const u8[]){18, 1, 0, 1, 0, 0, 0, 8, 0xfe, 0xca, 1, 0, 0, 1, 1, 2, 3, 1};
        sim_plug(sim, &hub[1].port[6], &w[2].d);
        host_run_for(SECONDS(1));
        KEXPECT(widget && widget->dev->route == 0x72 && widget->dev->speed == USB_SPEED_LOW);
        KEXPECT(!pipe(USB_EP_BULK, USB_DIR_IN) && pipe(USB_EP_INTERRUPT, USB_DIR_IN));
        /* The hub and everything behind it vanishes at once. */
        sim_unplug(sim, &sim->port[2]);
        host_run_for(SECONDS(2));
        KEXPECT(disconnects == 3 && list_devices(NULL, 0) == 0 && sim->devices == 0);
        KEXPECT_EQ(host_live_allocations(), memory);
        KEXPECT(sim_ok(sim));
    }
}
KTEST(usb_hub_superspeed)
{
    KEXPECT(setup());
    static struct sim_device hub;
    static struct sim_widget w[2];
    struct sim_hc *sim = buses[1];
    sim_hub(&hub, USB_SPEED_SUPER, 4);
    sim_plug(sim, &sim->port[0], &hub);
    host_run_for(SECONDS(1));
    KEXPECT_EQ(list_devices(NULL, 0), 1);
    for (int i = 0; i < 2; i++) {
        sim_widget(&w[i], USB_SPEED_SUPER);
        sim_plug(sim, &hub.port[i * 2], &w[i].d);
    }
    host_run_for(SECONDS(2));
    KEXPECT(probes == 2 && widget && list_devices(NULL, 0) == 3);
    KEXPECT(widget->dev->speed == USB_SPEED_SUPER && !widget->dev->tt);
    sim_unplug(sim, &hub.port[0]);
    host_run_for(SECONDS(1));
    KEXPECT_EQ(list_devices(NULL, 0), 2);
    sim_unplug(sim, &sim->port[0]);
    host_run_for(SECONDS(1));
    KEXPECT(list_devices(NULL, 0) == 0 && sim_ok(sim));
}
KTEST(usb_hub_depth)
{
    KEXPECT(setup());
    static struct sim_device hub[7];
    struct sim_hc *sim = buses[0];
    size_t memory = host_live_allocations();
    for (int i = 0; i < 7; i++) {
        sim_hub(&hub[i], USB_SPEED_HIGH, 2);
        if (i) hub[i - 1].port[1].dev = &hub[i], hub[i - 1].port[1].status = 1;
    }
    sim_plug(sim, &sim->port[0], &hub[0]);
    host_run_for(SECONDS(10));
    /* The sixth hub in a row is seen but not used, so the seventh is not. */
    KEXPECT_EQ(list_devices(NULL, 0), 6);
    sim_unplug(sim, &sim->port[0]);
    host_run_for(SECONDS(2));
    KEXPECT(list_devices(NULL, 0) == 0 && host_live_allocations() == memory && sim_ok(sim));
}

/* --- Trouble --------------------------------------------------------------------------------- */
KTEST(usb_bouncing_plug)
{
    KEXPECT(setup());
    static struct sim_widget w;
    struct sim_hc *sim = buses[1];
    sim_widget(&w, USB_SPEED_HIGH);
    for (int i = 0; i < 9; i++) {
        if (i & 1) sim_unplug(sim, &sim->port[0]);
        else sim_plug(sim, &sim->port[0], &w.d);
        host_run_for(30 * NSEC_PER_MSEC);
    }
    host_run_for(SECONDS(1));
    KEXPECT(widget && probes == 1 && w.d.resets == 1);
    /* Out and in again between two looks: it is another device now. */
    sim_unplug(sim, &sim->port[0]);
    sim_plug(sim, &sim->port[0], &w.d);
    host_run_for(SECONDS(1));
    KEXPECT(widget && probes == 2 && disconnects == 1);
    /* Asked for by a driver. */
    usb_reset_later(widget->dev);
    host_run_for(SECONDS(1));
    KEXPECT(widget && probes == 3 && disconnects == 2 && w.d.resets == 3);
    /* A device that keeps failing is given up at some point. */
    for (int i = 0; i < 20 && widget; i++) {
        usb_reset_later(widget->dev);
        host_run_for(SECONDS(1));
    }
    KEXPECT(!widget && w.d.resets < 10);
    sim_unplug(sim, &sim->port[0]);
    host_run_for(SECONDS(1));
    sim_plug(sim, &sim->port[0], &w.d);
    host_run_for(SECONDS(1));
    KEXPECT(widget != NULL);
    sim_unplug(sim, &sim->port[0]);
    host_run_for(SECONDS(1));
    KEXPECT(!widget && sim_ok(sim));
}
/* A widget behind a hub, everything plugged in at once. */
static struct sim_widget pair_widget;
static struct sim_device pair_hub;
static void plug_pair(struct sim_hc *sim)
{
    sim_widget(&pair_widget, USB_SPEED_HIGH);
    sim_hub(&pair_hub, USB_SPEED_HIGH, 3);
    pair_hub.port[1] = (struct sim_port){.dev = &pair_widget.d, .status = 1, .change = 1};
    sim_plug(sim, &sim->port[0], &pair_hub);
}
/* Any single transfer of the enumeration may fail; another attempt succeeds. */
KTEST(usb_enumeration_errors)
{
    KEXPECT(setup());
    static const int errors[] = {-EIO, -EPIPE, -EOVERFLOW};
    size_t memory = host_live_allocations();
    log_set_console_level(LOG_ERR);
    for (int bus = 0; bus < 2; bus++) {
        struct sim_hc *sim = buses[bus];
        for (u32 n = 0, needed = 1; n < needed * 3; n++) {
            u32 before = sim->transfers;
            sim->fail_at = n ? before + 1 + n / 3 : 0;
            sim->fail_status = errors[n % 3];
            plug_pair(sim);
            for (int i = 0; i < 60 && !widget; i++) host_run_for(SECONDS(1) / 10);
            if (!n) needed = sim->transfers - before;
            KEXPECT(widget != NULL);
            host_run_for(SECONDS(1));
            KEXPECT(widget != NULL);
            sim_unplug(sim, &sim->port[0]);
            host_run_for(SECONDS(2));
            KEXPECT(!widget && host_live_allocations() == memory && sim_ok(sim));
        }
    }
    log_set_console_level(LOG_WARN);
}
KTEST(usb_silent_devices)
{
    KEXPECT(setup());
    static struct sim_widget w[2];
    log_set_console_level(LOG_ERR);
    for (int round = 0; round < 4; round++) {
        struct sim_hc *sim = buses[round & 1];
        size_t memory = host_live_allocations();
        setup();
        sim_widget(&w[0], USB_SPEED_HIGH);
        sim_widget(&w[1], USB_SPEED_HIGH);
        if (round < 2) w[0].d.mute = true;
        else w[0].d.dead = true;
        sim_plug(sim, &sim->port[0], &w[0].d);
        sim_plug(sim, &sim->port[1], &w[1].d);
        host_run_for(SECONDS(30));
        KEXPECT(widget && widget->dev->port == 2 && list_devices(NULL, 0) == 1);
        KEXPECT(w[0].d.resets == 3);    /* and then it is left alone */
        sim_unplug(sim, &sim->port[0]);
        sim_unplug(sim, &sim->port[1]);
        host_run_for(SECONDS(1));
        KEXPECT(host_live_allocations() == memory && sim_ok(sim));
    }
    log_set_console_level(LOG_WARN);
}
KTEST(usb_probe_failure)
{
    KEXPECT(setup());
    static struct sim_widget w;
    struct sim_hc *sim = buses[0];
    size_t memory = host_live_allocations();
    probe_error = -ENODEV;
    sim_widget(&w, USB_SPEED_HIGH);
    sim_plug(sim, &sim->port[0], &w.d);
    host_run_for(SECONDS(1));
    struct si_usb si;
    KEXPECT(probes == 1 && list_devices(&si, 1) == 1 && !si.driver[0]);
    sim_unplug(sim, &sim->port[0]);
    host_run_for(SECONDS(1));
    KEXPECT(disconnects == 0 && host_live_allocations() == memory && sim_ok(sim));
}
/* Every allocation may fail; nothing may leak or crash. */
KTEST(usb_out_of_memory)
{
    KEXPECT(setup());
    size_t memory = host_live_allocations();
    log_set_console_level(LOG_ERR);
    for (unsigned i = 1; i < 60; i++) {
        struct sim_hc *sim = buses[i & 1];
        host_fail_alloc_after(i);
        plug_pair(sim);
        host_run_for(SECONDS(4));
        host_fail_alloc_after(0);
        sim_unplug(sim, &sim->port[0]);
        host_run_for(SECONDS(2));
        KEXPECT(!widget && host_live_allocations() == memory && sim_ok(sim));
    }
    log_set_console_level(LOG_WARN);
}
KTEST(usb_controller_dies)
{
    KEXPECT(setup());
    log_set_console_level(LOG_PANIC);
    struct sim_hc *sim = sim_create(true, 0);
    host_run_for(SECONDS(1));
    plug_pair(sim);
    host_run_for(SECONDS(2));
    KEXPECT(widget != NULL);
    int result = 1;
    blocked_dev = widget->dev;
    blocked_ep = pipe(USB_EP_BULK, USB_DIR_IN);
    usb_get(blocked_dev);
    kthread_create("reader", blocked_reader, &result);
    host_run_for(SECONDS(1));
    usb_hcd_died(&sim->hc);
    host_run_for(SECONDS(2));
    KEXPECT(!widget && result < 0 && list_devices(NULL, 0) == 0);
    log_set_console_level(LOG_WARN);
}

/* --- Hostile devices --------------------------------------------------------------- */
static u8 fuzz_desc[18], fuzz_config[600];
static u32 seed = 0x12345;
static void fuzz(u8 *p, u32 size, u32 changes)
{
    static const u8 interesting[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 0x7f, 0x80, 0x81, 0xfe, 0xff};
    while (changes--) {
        u32 r = sim_random(&seed);
        p[r % size] = r >> 16 & 1 ? interesting[(r >> 17) % sizeof(interesting)] : (u8)(r >> 20);
    }
}
KTEST(usb_fuzzed_enumeration)
{
    KEXPECT(setup());
    static struct sim_widget w;
    static struct sim_device hub;
    size_t memory = host_live_allocations();
    unsigned found = 0;
    log_set_console_level(LOG_ERR);
    for (u32 i = 0; i < 1500; i++) {
        struct sim_hc *sim = buses[i & 1];
        enum usb_speed speed = USB_SPEED_FULL + i / 2 % 3;
        struct sim_device *d = i % 5 ? &w.d : &hub;
        sim_widget(&w, speed);
        sim_hub(&hub, MAX(speed, USB_SPEED_HIGH), 3);
        KEXPECT(d->config_size <= sizeof(fuzz_config));
        memcpy(fuzz_desc, d->desc, sizeof(fuzz_desc));
        memcpy(fuzz_config, d->config, d->config_size);
        if (i % 3 == 0) fuzz(fuzz_desc, sizeof(fuzz_desc), 1 + i % 2);
        fuzz(fuzz_config, d->config_size, 1 + i % 7);
        d->desc = fuzz_desc;
        d->config = fuzz_config;
        if (i % 11 == 0) d->config_size -= sim_random(&seed) % d->config_size;
        sim_plug(sim, &sim->port[0], d);
        host_run_for(SECONDS(2));
        found += widget != NULL;
        sim_unplug(sim, &sim->port[0]);
        host_run_for(SECONDS(4));
        KEXPECT(!widget && list_devices(NULL, 0) == 0);
        KEXPECT(host_live_allocations() == memory && sim_ok(sim));
    }
    KEXPECT(found > 100);               /* the changes are not all fatal */
    log_set_console_level(LOG_WARN);
}
