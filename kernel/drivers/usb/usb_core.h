/* Shared by the USB core, the hub driver and the host controller drivers. */
#pragma once

#include <kernel/usb.h>

/* --- Host controllers -------------------------------------------------------- */
struct usb_port_state {
    bool connected, enabled, resetting, overcurrent;
    bool changed;                       /* (dis)connected since the last look */
    enum usb_speed speed;               /* valid while enabled */
};
/* All operations except submit() run in thread context and may block.  Those
 * on devices are serialised by hc->lock, those on ports by the usb thread. */
struct usb_hcd_ops {
    /* Root hub ports, 1...  Reading the state acknowledges changes. */
    int (*port_state)(struct usb_hcd *hc, unsigned port, struct usb_port_state *out);
    /* Returns 0 once the port is enabled and the device had time to recover. */
    int (*port_reset)(struct usb_hcd *hc, unsigned port);
    void (*port_disable)(struct usb_hcd *hc, unsigned port);

    /* A device on a port that was just reset, still without an address.
     * device_address() assigns one and stores it in dev->address; when it is
     * NULL the core sends the request. */
    int (*device_add)(struct usb_device *dev);
    void (*device_remove)(struct usb_device *dev);      /* no transfers left */
    int (*device_address)(struct usb_device *dev);
    int (*ep0_update)(struct usb_device *dev);  /* new ep0.max_packet; or NULL */
    /* The device is a hub.  think_time is the TT think time code; or NULL. */
    int (*hub_update)(struct usb_device *dev, unsigned ports, unsigned think_time);

    /* Endpoints other than 0; no transfer is active on them. */
    int (*ep_add)(struct usb_device *dev, struct usb_endpoint *ep);
    void (*ep_remove)(struct usb_device *dev, struct usb_endpoint *ep);
    int (*ep_reset)(struct usb_device *dev, struct usb_endpoint *ep);   /* data toggle 0 */

    /* Any context, hc->queue_lock held, at most one transfer per endpoint.
     * The driver reports the end with usb_done(), when the endpoint can accept
     * the next transfer: it recovers from errors by itself before that. */
    int (*submit)(struct usb_xfer *x);
    /* Stop the active transfer.  It must be done afterwards, whatever happens;
     * it may also have ended normally in the meantime. */
    void (*cancel)(struct usb_xfer *x);
};
struct usb_hcd {
    const char *name;
    const struct usb_hcd_ops *ops;
    void *priv;
    unsigned ports;
    unsigned poll_ms;                   /* look at the ports this often; 0 = the */
                                        /* driver calls usb_root_changed() */
    bool dma64;                         /* reaches memory above 4 GiB */
    /* --- core --- */
    unsigned number;                    /* of the bus, 1... */
    volatile bool dead;
    u64 registered_ns;
    u32 addresses[4];                   /* in use (core assigned) */
    struct mutex lock;
    struct spinlock queue_lock;
    list_t done;
    struct usb_hub *root;
    struct list_node node;
};
/* First thing: interrupts may arrive afterwards. */
void usb_hcd_init(struct usb_hcd *hc, const char *name, const struct usb_hcd_ops *ops, void *priv);
/* The controller is running.  The structure must stay allocated: controllers
 * are never removed. */
int usb_hcd_register(struct usb_hcd *hc);
void usb_root_changed(struct usb_hcd *hc);              /* any context */
/* The controller stopped working: its devices are removed.  Any context. */
void usb_hcd_died(struct usb_hcd *hc);
/* The active transfer x ended (x->actual is set).  Called with queue_lock;
 * follow up with usb_giveback() after releasing it. */
void usb_done(struct usb_xfer *x, int status);
void usb_giveback(struct usb_hcd *hc);
static inline bool usb_xfer_active(const struct usb_endpoint *ep, const struct usb_xfer *x)
{
    return !list_empty(&ep->queue) && list_first(&ep->queue, struct usb_xfer, node) == x;
}

/* --- Parsed configurations (descriptor.c) --------------------------------------- */
#define USB_MAX_CONFIG_BYTES 16384
#define USB_MAX_INTERFACES 32
struct usb_config {
    u8 value, attributes;
    u16 max_power_ma;
    u32 interface_count;
    struct usb_interface *interface;    /* [interface_count] */
    struct usb_altsetting *alts;
    struct usb_endpoint *endpoints;
    const u8 *raw;
};
/* Takes over `raw` (kmalloc) unless it fails with ERR_PTR. */
struct usb_config *usb_parse_config(const u8 *raw, u32 length, enum usb_speed speed);
void usb_free_config(struct usb_config *config);
int usb_check_device_desc(const struct usb_device_desc *d, enum usb_speed speed);
/* UTF-16LE string descriptor -> printable UTF-8.  Returns its length. */
size_t usb_parse_string(const u8 *raw, size_t length, char *out, size_t size);

/* --- Hubs (hub.c); usb thread unless noted ----------------------------------------- */
int usb_root_hub_create(struct usb_hcd *hc);
void usb_root_hub_clear(struct usb_hcd *hc);    /* disconnect everything */
/* Handle every port that changed or is due for polling.  Returns the time in
 * ns until the next poll, or WAIT_FOREVER. */
u64 usb_hubs_work(void);
bool usb_hubs_pending(void);
/* The port needs a look; with `reset`, start over with its device. */
void usb_hub_port_changed(struct usb_hub *hub, unsigned port, bool reset);     /* any context */

/* --- Core (core.c) ------------------------------------------------------------------- */
void usb_wake_thread(void);                                             /* any context */
/* A device sits on a freshly reset port (parent NULL: of the root hub).
 * Returns it configured, with drivers bound, or ERR_PTR. */
struct usb_device *usb_enumerate(struct usb_hub *hub, struct usb_hcd *hc,
                                 struct usb_device *parent, unsigned port, enum usb_speed speed);
void usb_disconnect(struct usb_device *dev);
