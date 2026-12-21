/* USB host stack: the interface for class drivers.
 *
 *     host controller (xhci, uhci) -> hub port -> usb_device -> usb_interface
 *                                                  `- class driver (hid, ...)
 *
 * One kernel thread, "usb", owns the topology: it resets ports, enumerates
 * devices, binds drivers and removes what was unplugged.  probe(), event() and
 * disconnect() of drivers run in that thread and may block (briefly: nothing
 * else is enumerated meanwhile).  Completion functions run with interrupts
 * disabled, possibly in interrupt context, and must not block.
 *
 * Whatever a device sends is untrusted.  Descriptors are checked once, during
 * enumeration; drivers see the parsed structures below and must check only
 * what they read themselves.  See docs/USB.md. */
#pragma once

#include <kernel/init.h>
#include <kernel/list.h>
#include <kernel/sync.h>
#include <kernel/types.h>

/* --- Wire formats --------------------------------------------------------- */
struct usb_setup {
    u8 type, request;
    u16 value, index, length;
} __packed;

/* usb_setup.type: direction | type | recipient */
#define USB_DIR_OUT 0x00
#define USB_DIR_IN 0x80
#define USB_TYPE_STANDARD 0x00
#define USB_TYPE_CLASS 0x20
#define USB_TYPE_VENDOR 0x40
#define USB_RECIP_DEVICE 0x00
#define USB_RECIP_INTERFACE 0x01
#define USB_RECIP_ENDPOINT 0x02
#define USB_RECIP_OTHER 0x03            /* a hub port */

#define USB_REQ_GET_STATUS 0
#define USB_REQ_CLEAR_FEATURE 1
#define USB_REQ_SET_FEATURE 3
#define USB_REQ_SET_ADDRESS 5
#define USB_REQ_GET_DESCRIPTOR 6
#define USB_REQ_SET_CONFIGURATION 9
#define USB_REQ_SET_INTERFACE 11
#define USB_FEATURE_ENDPOINT_HALT 0

#define USB_DT_DEVICE 0x01
#define USB_DT_CONFIG 0x02
#define USB_DT_STRING 0x03
#define USB_DT_INTERFACE 0x04
#define USB_DT_ENDPOINT 0x05
#define USB_DT_HID 0x21
#define USB_DT_HID_REPORT 0x22
#define USB_DT_HUB 0x29
#define USB_DT_SS_HUB 0x2a
#define USB_DT_SS_COMPANION 0x30

struct usb_device_desc {
    u8 length, type;
    u16 usb_version;                    /* BCD: 0x0200 */
    u8 class_code, subclass, protocol;
    u8 max_packet0;                     /* SuperSpeed: log2 */
    u16 vendor, product, version;
    u8 manufacturer_string, product_string, serial_string;
    u8 configurations;
} __packed;

#define USB_CLASS_HID 0x03
#define USB_CLASS_STORAGE 0x08
#define USB_CLASS_HUB 0x09
#define USB_CLASS_VENDOR 0xff

/* --- Devices ---------------------------------------------------------------- */
enum usb_speed {                        /* also si_usb.speed */
    USB_SPEED_LOW = 0,                  /* 1.5 Mbit/s */
    USB_SPEED_FULL = 1,                 /* 12 Mbit/s */
    USB_SPEED_HIGH = 2,                 /* 480 Mbit/s */
    USB_SPEED_SUPER = 3,                /* 5 Gbit/s */
    USB_SPEED_SUPER_PLUS = 4            /* 10 Gbit/s and more */
};
const char *usb_speed_name(enum usb_speed speed);

enum usb_ep_type {
    USB_EP_CONTROL = 0,
    USB_EP_ISOCHRONOUS = 1,
    USB_EP_BULK = 2,
    USB_EP_INTERRUPT = 3
};
struct usb_endpoint {
    u8 address;                         /* number 1-15 | USB_DIR_IN */
    u8 type;                            /* enum usb_ep_type */
    u16 max_packet;
    u8 interval;                        /* low, full speed: ms; else 2^(n-1) * 125 us */
    u8 burst;                           /* more packets per (micro)frame or burst */
    u16 bytes_per_interval;             /* SuperSpeed periodic endpoints */
    /* --- core --- */
    bool enabled;                       /* the host controller knows it */
    list_t queue;                       /* usb_xfer; the first one is active */
    void *hc_priv;
};
static inline bool usb_ep_in(const struct usb_endpoint *ep) { return ep->address & USB_DIR_IN; }

struct usb_altsetting {
    u8 number;                          /* bAlternateSetting */
    u8 class_code, subclass, protocol;
    u8 endpoint_count;
    struct usb_endpoint *endpoint;      /* [endpoint_count] */
    const u8 *extra;                    /* the descriptors that belong to it */
    u32 extra_length;
    struct usb_altsetting *next;
};
struct usb_interface {
    struct usb_device *dev;
    u8 number;                          /* bInterfaceNumber */
    struct usb_altsetting *alts;        /* in descriptor order */
    struct usb_altsetting *alt;         /* the current one, never NULL */
    struct usb_driver *driver;          /* bound driver or NULL */
    void *priv;                         /* for the driver */
    /* --- core --- */
    struct list_node event_node;
};
/* An endpoint of the current setting, or NULL. */
struct usb_endpoint *usb_find_endpoint(const struct usb_interface *intf, enum usb_ep_type type,
                                       u8 direction);
/* A class descriptor of at least min_length bytes (its first byte says how
 * long it really is) from the current setting, or NULL. */
const u8 *usb_find_descriptor(const struct usb_interface *intf, u8 type, u8 min_length);

struct usb_hcd;
struct usb_hub;
struct usb_config;
struct usb_device {
    enum usb_speed speed;
    u8 address;                         /* on its bus */
    struct usb_device_desc desc;
    char manufacturer[48], product[64], serial[48];     /* UTF-8, may be "" */
    char path[24];                      /* "1-2.4": bus, root port, hub ports */
    volatile bool gone;                 /* unplugged: every transfer fails */
    /* --- core and host controllers --- */
    u32 refcount;
    struct usb_hcd *hc;
    struct usb_hub *hub;                /* where it is plugged in */
    struct usb_device *parent;          /* that hub, NULL for a root port */
    u8 port, root_port, level;          /* level: hubs in between */
    u32 route;                          /* hub ports, 4 bits each, below the root */
    struct usb_device *tt;              /* high-speed hub that translates for a */
    u8 tt_port;                         /* slower device, and its port there */
    struct usb_endpoint ep0;
    struct usb_config *config;
    void *hc_priv;
    struct list_node node;
};
/* "Maker Product", or what kind of device it is.  Returns buf. */
const char *usb_device_name(const struct usb_device *dev, char *buf, size_t size);
/* The memory stays valid until the last reference is dropped, which may be
 * after disconnect(); the device itself is then `gone`. */
void usb_get(struct usb_device *dev);
void usb_put(struct usb_device *dev);

/* --- Drivers ----------------------------------------------------------------- */
#define USB_ANY_ID 0xffff
#define USB_ANY_CLASS (-1)
struct usb_id {
    u16 vendor, product;                /* USB_ANY_ID wildcard */
    s16 class_code, subclass, protocol; /* of the interface; USB_ANY_CLASS */
};
#define USB_ID(v, p) {(v), (p), USB_ANY_CLASS, USB_ANY_CLASS, USB_ANY_CLASS}
#define USB_INTERFACE_ID(c, s, p) {USB_ANY_ID, USB_ANY_ID, (c), (s), (p)}
#define USB_ID_END {0, 0, 0, 0, 0}

struct usb_driver {
    const char *name;
    const struct usb_id *ids;           /* terminated by USB_ID_END */
    /* 0 = claimed; -ENODEV = not mine after all (not logged). */
    int (*probe)(struct usb_interface *intf, const struct usb_id *id);
    /* All transfers have ended and new ones fail with -ENODEV (unplugged), or
     * must be cancelled here.  Release intf->priv; other threads may still be
     * inside the driver. */
    void (*disconnect)(struct usb_interface *intf);
    void (*event)(struct usb_interface *intf);  /* after usb_notify(); or NULL */
    struct usb_driver *next;
};
/* Also matches devices that are already there. */
int usb_register_driver(struct usb_driver *driver);
#define USB_DRIVER(drv)                                                        \
    static int __usb_init_##drv(void) { return usb_register_driver(&drv); }    \
    INITCALL_DRIVER(__usb_init_##drv)

/* Have driver->event(intf) called in the usb thread.  Any context. */
void usb_notify(struct usb_interface *intf);

/* --- Transfers ------------------------------------------------------------------
 * usb_xfer.status after completion:
 *   0            done; `actual` may be less than `length` (short packet)
 *   -EPIPE       stalled: control request refused, or halted endpoint that needs
 *                usb_clear_halt() before it works again
 *   -EIO         no valid answer from the device (often: just unplugged)
 *   -EOVERFLOW   the device sent more than was asked for
 *   -ECANCELED   usb_cancel()
 *   -ENODEV      the device is gone, or its host controller failed
 * After -EIO and -EOVERFLOW on a bulk or interrupt endpoint the data toggles
 * may disagree; usb_clear_halt() resynchronises them. */
struct usb_xfer {
    struct usb_device *dev;
    struct usb_endpoint *ep;            /* &dev->ep0 for control transfers */
    struct usb_setup setup;             /* control transfers */
    void *buf;                          /* must satisfy usb_dma_ok() */
    u32 length;
    u32 actual;
    int status;
    void (*complete)(struct usb_xfer *x);
    void *ctx;                          /* for complete() */
    /* --- core --- */
    u8 state;
    bool reject;
    struct list_node node;
};
void usb_xfer_init(struct usb_xfer *x, struct usb_device *dev, struct usb_endpoint *ep,
                   void *buf, u32 length, void (*complete)(struct usb_xfer *x), void *ctx);
/* Any context, also from complete().  An endpoint works through its transfers
 * in order.  On error complete() is not called. */
int usb_submit(struct usb_xfer *x);
/* Thread context.  Afterwards the transfer is idle: complete() has run, and a
 * complete() that tried to submit it again got -ECANCELED. */
void usb_cancel(struct usb_xfer *x);

/* Can the host controller of `dev` reach this buffer?  Memory from dma_alloc()
 * always qualifies; kmalloc() memory only below 4 GiB with some controllers. */
bool usb_dma_ok(const struct usb_device *dev, const void *buf, u32 length);

/* Synchronous; thread context.  Any kernel buffer will do (it is copied when
 * the controller cannot reach it).  -ETIMEDOUT leaves the endpoint idle. */
#define USB_TIMEOUT 5000                /* ms: the longest answer the standard allows */
/* Returns the number of bytes transferred in the data stage or an error. */
int usb_control(struct usb_device *dev, u8 type, u8 request, u16 value, u16 index,
                void *data, u16 length, u32 timeout_ms);
int usb_transfer(struct usb_device *dev, struct usb_endpoint *ep, void *buf, u32 length,
                 u32 *actual, u32 timeout_ms);  /* bulk, interrupt */
int usb_get_descriptor(struct usb_device *dev, u8 type, u8 index, void *buf, u16 size);
/* Ends a halt: device and host start again with an empty endpoint. */
int usb_clear_halt(struct usb_device *dev, struct usb_endpoint *ep);
/* Transfers on the old setting's endpoints must have ended. */
int usb_set_interface(struct usb_interface *intf, u8 alternate);

/* Unplug and enumerate the device again without touching the plug: the last
 * resort for one that no longer answers.  Asynchronous; any context. */
void usb_reset_later(struct usb_device *dev);

/* Slow initialisation outside probe() (disks spinning up) brackets itself with
 * these, so that boot waits for it before looking for the root filesystem. */
void usb_busy_begin(void);
void usb_busy_end(void);
