/* USB keyboards, mice, tablets and other human interface devices.
 *
 * The report protocol is used whenever the report descriptor can be
 * understood; otherwise devices of the boot subclass fall back to the fixed
 * formats every one of them must support.  Reports are decoded in the
 * completion function; anything that needs waiting happens in hid_event(). */
#define LOG_CHANNEL "usb-hid"
#include "hid_report.h"

#include <kernel/dev.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/time.h>
#include <kernel/usb.h>

#define REQ_SET_REPORT 0x09
#define REQ_SET_IDLE 0x0a
#define REQ_SET_PROTOCOL 0x0b
#define CLASS_OUT (USB_TYPE_CLASS | USB_RECIP_INTERFACE)
#define SUBCLASS_BOOT 1
#define BOOT_KEYBOARD 1
#define BOOT_MOUSE 2
#define PROTOCOL_BOOT 0
#define PROTOCOL_REPORT 1
#define OUTPUT_REPORT 2
#define HID_TIMEOUT 1000

struct hid_device {
    struct list_node node;              /* on `keyboards` when it has LEDs */
    struct usb_interface *intf;
    struct usb_xfer input, leds;
    u8 *input_buf, *led_buf;            /* one page that every controller reaches */
    unsigned errors;                    /* in a row */
    bool led_busy;
    u32 led_sent;
    struct hid_map map;
};
#define LED_OFFSET (PAGE_SIZE / 2)
#define LED_BUFFER 64
_Static_assert(HID_MAX_REPORT_BYTES + 1 <= LED_OFFSET, "reports have half of the page");

static struct spinlock led_lock = SPINLOCK_INIT;
static list_t keyboards = LIST_INIT(keyboards);
static u32 led_state;

/* --- LEDs ------------------------------------------------------------------------ */
static void send_leds(struct hid_device *hid)   /* led_lock held */
{
    if (hid->led_busy || hid->led_sent == led_state) return;
    size_t length = hid_led_report(&hid->map, led_state, hid->led_buf, LED_BUFFER);
    if (!length) return;
    hid->led_sent = led_state;
    hid->leds.setup = (struct usb_setup){CLASS_OUT, REQ_SET_REPORT,
                                         (u16)(OUTPUT_REPORT << 8 | hid->map.led_report),
                                         hid->intf->number, (u16)length};
    hid->led_busy = usb_submit(&hid->leds) == 0;
}
static void leds_complete(struct usb_xfer *x)
{
    struct hid_device *hid = x->ctx;
    irqflags_t flags = spin_lock(&led_lock);
    hid->led_busy = false;
    if (!x->status) send_leds(hid);     /* they may have changed again */
    spin_unlock(&led_lock, flags);
}
/* Called by the input core from any context. */
static void set_leds(u32 leds)
{
    struct hid_device *hid;
    irqflags_t flags = spin_lock(&led_lock);
    led_state = leds;
    list_for_each(hid, &keyboards, node) send_leds(hid);
    spin_unlock(&led_lock, flags);
}
static void leds_attach(struct hid_device *hid)
{
    if (!hid->map.led_bytes || hid->map.led_bytes >= LED_BUFFER) return;
    usb_xfer_init(&hid->leds, hid->intf->dev, &hid->intf->dev->ep0, hid->led_buf, 0,
                  leds_complete, hid);
    hid->led_sent = ~0u;
    irqflags_t flags = spin_lock(&led_lock);
    list_push_back(&keyboards, &hid->node);
    send_leds(hid);
    spin_unlock(&led_lock, flags);
    input_set_led_hook(set_leds);       /* registering it again changes nothing */
}
static void leds_detach(struct hid_device *hid)
{
    irqflags_t flags = spin_lock(&led_lock);
    bool attached = list_linked(&hid->node);
    list_remove(&hid->node);
    spin_unlock(&led_lock, flags);
    if (attached) usb_cancel(&hid->leds);
}

/* --- Input ----------------------------------------------------------------------- */
static void input_complete(struct usb_xfer *x)
{
    struct hid_device *hid = x->ctx;
    if (x->status == -ENODEV || x->status == -ECANCELED) return;
    if (!x->status) {
        hid->errors = 0;
        hid_input(&hid->map, hid->input_buf, x->actual);
        if (!usb_submit(x)) return;
    }
    hid->errors++;
    usb_notify(hid->intf);
}
/* Something went wrong with the interrupt endpoint. */
static void hid_event(struct usb_interface *intf)
{
    struct hid_device *hid = intf->priv;
    if (intf->dev->gone) return;
    if (hid->errors > 5) {
        kwarn("%s: no valid reports, starting the device again", intf->dev->path);
        usb_reset_later(intf->dev);
        return;
    }
    msleep(20);                         /* most likely it was just unplugged */
    int error = usb_clear_halt(intf->dev, hid->input.ep);
    if (!error) error = usb_submit(&hid->input);
    if (error && error != -ENODEV) {
        hid->errors++;
        usb_notify(intf);
    }
}

/* --- Setup ----------------------------------------------------------------------- */
static int class_request(struct usb_interface *intf, u8 request, u16 value)
{
    int n = usb_control(intf->dev, CLASS_OUT, request, value, intf->number, NULL, 0, HID_TIMEOUT);
    return MIN(n, 0);
}
static int read_report_descriptor(struct usb_interface *intf, struct hid_map *map)
{
    /* length, type, version (2), country, count, then type and length of each */
    const u8 *hid = usb_find_descriptor(intf, USB_DT_HID, 9);
    u32 size = 0;
    if (!hid) return -EPROTO;
    for (u32 i = 0; i < hid[5] && 9 + i * 3 <= hid[0] && !size; i++)
        if (hid[6 + i * 3] == USB_DT_HID_REPORT) size = hid[7 + i * 3] | (u32)hid[8 + i * 3] << 8;
    if (!size || size > HID_MAX_DESCRIPTOR) return -EPROTO;
    u8 *buf = kmalloc(size);
    if (!buf) return -ENOMEM;
    int n = usb_control(intf->dev, USB_DIR_IN | USB_RECIP_INTERFACE, USB_REQ_GET_DESCRIPTOR,
                        USB_DT_HID_REPORT << 8, intf->number, buf, (u16)size, USB_TIMEOUT);
    int error = n < 0 ? n : hid_parse(buf, (size_t)n, map);
    kfree(buf);
    return error;
}
static int choose_protocol(struct usb_interface *intf, struct hid_map *map)
{
    bool boot = intf->alt->subclass == SUBCLASS_BOOT;
    int error = read_report_descriptor(intf, map);
    if (!error) {
        if (boot) class_request(intf, REQ_SET_PROTOCOL, PROTOCOL_REPORT);
        return 0;
    }
    if (error == -ENODEV && intf->dev->gone) return error;
    if (boot && intf->alt->protocol == BOOT_KEYBOARD)
        error = hid_parse(hid_boot_keyboard, hid_boot_keyboard_size, map);
    else if (boot && intf->alt->protocol == BOOT_MOUSE)
        error = hid_parse(hid_boot_mouse, hid_boot_mouse_size, map);
    else
        return error;
    kinfo("%s: using the boot protocol", intf->dev->path);
    return error ? error : class_request(intf, REQ_SET_PROTOCOL, PROTOCOL_BOOT);
}
static void announce(u32 caps, bool present)
{
    input_report(EV_DEVICE, (u16)caps, present);
    input_sync();
}

static void hid_free(struct hid_device *hid)
{
    if (hid->input_buf) dma_free(hid->input_buf, PAGE_SIZE);
    kfree(hid);
}
static int hid_probe(struct usb_interface *intf, const struct usb_id *id)
{
    struct usb_endpoint *ep = usb_find_endpoint(intf, USB_EP_INTERRUPT, USB_DIR_IN);
    if (!ep) return -ENODEV;
    struct hid_device *hid = kzalloc(sizeof(*hid));
    if (!hid) return -ENOMEM;
    hid->intf = intf;
    list_init(&hid->node);
    int error = choose_protocol(intf, &hid->map);
    if (error) goto fail;
    /* Report only changes; the input core repeats keys.  Many devices do not
     * support this request, and then report only changes anyway. */
    class_request(intf, REQ_SET_IDLE, 0);

    /* A report may span packets, and then its exact length tells where it
     * ends.  Within one packet accept more than was promised. */
    u32 length = MIN(MAX(hid->map.input_bytes, (u32)ep->max_packet), (u32)LED_OFFSET);
    paddr_t pa;
    error = -ENOMEM;
    hid->input_buf = dma_alloc(PAGE_SIZE, &pa);
    if (!hid->input_buf) goto fail;
    hid->led_buf = hid->input_buf + LED_OFFSET;
    intf->priv = hid;
    usb_xfer_init(&hid->input, intf->dev, ep, hid->input_buf, length, input_complete, hid);
    if ((error = usb_submit(&hid->input))) goto fail;

    u32 caps = hid->map.caps;
    kinfo("%s: %s%s%s", intf->dev->path, caps & INPUT_CAP_KEYBOARD ? "keyboard" : "",
          caps & INPUT_CAP_REL_POINTER ? (caps & INPUT_CAP_KEYBOARD ? ", mouse" : "mouse") : "",
          caps & INPUT_CAP_ABS_POINTER ? (caps & ~INPUT_CAP_ABS_POINTER ? ", tablet" : "tablet")
          : caps ? "" : "extra keys");
    input_add_caps(caps);
    announce(caps, true);
    leds_attach(hid);
    return 0;
fail:
    intf->priv = NULL;
    hid_free(hid);
    return error;
}
static void hid_disconnect(struct usb_interface *intf)
{
    struct hid_device *hid = intf->priv;
    leds_detach(hid);
    usb_cancel(&hid->input);
    hid_release(&hid->map);             /* nobody else will report the key-up */
    announce(hid->map.caps, false);
    hid_free(hid);
}
static const struct usb_id hid_ids[] = {
    USB_INTERFACE_ID(USB_CLASS_HID, USB_ANY_CLASS, USB_ANY_CLASS), USB_ID_END};
static struct usb_driver hid_driver = {
    .name = "usb-hid",
    .ids = hid_ids,
    .probe = hid_probe,
    .disconnect = hid_disconnect,
    .event = hid_event,
};
USB_DRIVER(hid_driver);
