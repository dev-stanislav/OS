/* Parsers for what USB devices say about themselves.  The input may be
 * anything: truncated, inconsistent, hostile.  Nothing here trusts a length or
 * a count, and nothing talks to a device. */
#define LOG_CHANNEL "usb"
#include "usb_core.h"

#include <kernel/mm.h>
#include <kernel/string.h>

struct config_desc {
    u8 length, type;
    u16 total_length;
    u8 interfaces, value, name, attributes, max_power;
} __packed;
struct interface_desc {
    u8 length, type;
    u8 number, alternate, endpoints;
    u8 class_code, subclass, protocol, name;
} __packed;
struct endpoint_desc {
    u8 length, type;
    u8 address, attributes;
    u16 max_packet;
    u8 interval;
} __packed;
struct companion_desc {
    u8 length, type;
    u8 max_burst, attributes;
    u16 bytes_per_interval;
} __packed;

/* The descriptor at p if it lies completely before `end`, else NULL. */
static const u8 *valid(const u8 *p, const u8 *end)
{
    return end - p >= 2 && p[0] >= 2 && p[0] <= end - p ? p : NULL;
}
static const u8 *next(const u8 *p, const u8 *end) { return valid(p + p[0], end); }

/* Fills `ep`; false for endpoints that this speed does not have. */
static bool parse_endpoint(const struct endpoint_desc *d, enum usb_speed speed,
                           struct usb_endpoint *ep)
{
    static const u16 largest[][4] = {   /* control, isochronous, bulk, interrupt */
        [USB_SPEED_LOW] = {0, 0, 0, 8},
        [USB_SPEED_FULL] = {0, 1023, 64, 64},
        [USB_SPEED_HIGH] = {0, 1024, 512, 1024},
        [USB_SPEED_SUPER] = {0, 1024, 1024, 1024},
        [USB_SPEED_SUPER_PLUS] = {0, 1024, 1024, 1024},
    };
    u8 type = d->attributes & 3;
    u16 size = d->max_packet & 0x7ff, limit = largest[speed][type];
    bool periodic = type == USB_EP_INTERRUPT || type == USB_EP_ISOCHRONOUS;
    if (!(d->address & 0x0f) || !limit || !size) return false;

    memset(ep, 0, sizeof(*ep));
    list_init(&ep->queue);
    ep->address = d->address & 0x8f;
    ep->type = type;
    /* High and SuperSpeed bulk endpoints have exactly one legal packet size. */
    ep->max_packet = type == USB_EP_BULK && speed >= USB_SPEED_HIGH ? limit : MIN(size, limit);
    ep->bytes_per_interval = ep->max_packet;
    if (speed == USB_SPEED_HIGH && periodic) {
        ep->burst = MIN(d->max_packet >> 11 & 3, 2);
        ep->bytes_per_interval = (u16)(ep->max_packet * (ep->burst + 1));
    }
    ep->interval = d->interval;
    if (speed >= USB_SPEED_HIGH || type == USB_EP_ISOCHRONOUS) {
        if (periodic && (ep->interval < 1 || ep->interval > 16)) ep->interval = 7;      /* 8 ms */
    } else if (periodic && !ep->interval) {
        ep->interval = 10;
    }
    return true;
}
static void parse_companion(const struct companion_desc *d, struct usb_endpoint *ep)
{
    ep->burst = MIN(d->max_burst, 15);
    if (ep->type != USB_EP_BULK && d->bytes_per_interval)
        ep->bytes_per_interval = MIN(d->bytes_per_interval,
                                     (u16)(ep->max_packet * (ep->burst + 1)));
}
static bool has_endpoint(const struct usb_altsetting *alt, u8 address)
{
    for (u8 i = 0; i < alt->endpoint_count; i++)
        if (alt->endpoint[i].address == address) return true;
    return false;
}

static struct usb_interface *interface_for(struct usb_config *c, u8 number)
{
    for (u32 i = 0; i < c->interface_count; i++)
        if (c->interface[i].number == number) return &c->interface[i];
    if (c->interface_count >= USB_MAX_INTERFACES) return NULL;
    struct usb_interface *intf = &c->interface[c->interface_count++];
    intf->number = number;
    list_init(&intf->event_node);
    return intf;
}
/* Appends the setting to its interface; false if it exists already. */
static bool add_setting(struct usb_config *c, u8 number, struct usb_altsetting *alt)
{
    struct usb_interface *intf = interface_for(c, number);
    if (!intf) return false;
    struct usb_altsetting **link = &intf->alts;
    for (; *link; link = &(*link)->next)
        if ((*link)->number == alt->number) return false;
    *link = alt;
    if (!intf->alt || alt->number == 0) intf->alt = alt;
    return true;
}

struct usb_config *usb_parse_config(const u8 *raw, u32 length, enum usb_speed speed)
{
    const struct config_desc *head = (const void *)raw;
    if (length < sizeof(*head) || head->length < sizeof(*head) || head->type != USB_DT_CONFIG)
        return ERR_PTR(-EPROTO);
    const u8 *end = raw + MIN(length, (u32)head->total_length);
    if (end - raw < head->length) return ERR_PTR(-EPROTO);

    /* Count what is really there; the numbers in the headers may lie. */
    u32 alts = 0, endpoints = 0;
    for (const u8 *p = next(raw, end); p; p = next(p, end)) {
        if (p[1] == USB_DT_INTERFACE && p[0] >= sizeof(struct interface_desc)) alts++;
        if (p[1] == USB_DT_ENDPOINT && p[0] >= sizeof(struct endpoint_desc)) endpoints++;
    }
    if (!alts) return ERR_PTR(-EPROTO);
    struct usb_config *c = kzalloc(sizeof(*c));
    if (!c) return ERR_PTR(-ENOMEM);
    c->value = head->value;
    c->attributes = head->attributes;
    c->max_power_ma = head->max_power * (speed >= USB_SPEED_SUPER ? 8 : 2);
    c->interface = kcalloc(MIN(alts, (u32)USB_MAX_INTERFACES), sizeof(*c->interface));
    c->alts = kcalloc(alts, sizeof(*c->alts));
    c->endpoints = kcalloc(endpoints + 1, sizeof(*c->endpoints));
    if (!c->interface || !c->alts || !c->endpoints) {
        usb_free_config(c);
        return ERR_PTR(-ENOMEM);
    }

    struct usb_altsetting *next_alt = c->alts, *alt = NULL;     /* NULL: ignored */
    struct usb_endpoint *next_ep = c->endpoints, *ep = NULL;
    for (const u8 *p = next(raw, end); p; p = next(p, end)) {
        if (p[1] == USB_DT_INTERFACE && p[0] >= sizeof(struct interface_desc)) {
            const struct interface_desc *d = (const void *)p;
            alt = next_alt++;
            ep = NULL;
            *alt = (struct usb_altsetting){.number = d->alternate, .class_code = d->class_code,
                                           .subclass = d->subclass, .protocol = d->protocol,
                                           .endpoint = next_ep, .extra = p + p[0]};
            if (!add_setting(c, d->number, alt)) alt = NULL;
            continue;
        }
        if (!alt) continue;
        alt->extra_length = (u32)(p + p[0] - alt->extra);
        if (p[1] == USB_DT_ENDPOINT && p[0] >= sizeof(struct endpoint_desc)) {
            const struct endpoint_desc *d = (const void *)p;
            ep = NULL;
            if (has_endpoint(alt, d->address & 0x8f) || !parse_endpoint(d, speed, next_ep))
                continue;
            ep = next_ep++;
            alt->endpoint_count++;      /* at most 30: the addresses differ */
        } else if (p[1] == USB_DT_SS_COMPANION && p[0] >= sizeof(struct companion_desc)) {
            if (ep && speed >= USB_SPEED_SUPER) parse_companion((const void *)p, ep);
        }
    }
    c->raw = raw;
    return c;
}
void usb_free_config(struct usb_config *c)
{
    if (!c) return;
    kfree(c->interface);
    kfree(c->alts);
    kfree(c->endpoints);
    kfree(c->raw);
    kfree(c);
}

struct usb_endpoint *usb_find_endpoint(const struct usb_interface *intf, enum usb_ep_type type,
                                       u8 direction)
{
    for (u8 i = 0; i < intf->alt->endpoint_count; i++) {
        struct usb_endpoint *ep = &intf->alt->endpoint[i];
        if (ep->type == type && (ep->address & USB_DIR_IN) == direction) return ep;
    }
    return NULL;
}
const u8 *usb_find_descriptor(const struct usb_interface *intf, u8 type, u8 min_length)
{
    const struct usb_altsetting *alt = intf->alt;
    const u8 *end = alt->extra + alt->extra_length;
    for (const u8 *p = valid(alt->extra, end); p; p = next(p, end))
        if (p[1] == type && p[0] >= min_length) return p;
    return NULL;
}

int usb_check_device_desc(const struct usb_device_desc *d, enum usb_speed speed)
{
    if (d->length < sizeof(*d) || d->type != USB_DT_DEVICE || !d->configurations) return -EPROTO;
    u8 m = d->max_packet0;
    switch (speed) {
    case USB_SPEED_LOW: return m == 8 ? 0 : -EPROTO;
    case USB_SPEED_FULL: return m == 8 || m == 16 || m == 32 || m == 64 ? 0 : -EPROTO;
    case USB_SPEED_HIGH: return m == 64 ? 0 : -EPROTO;
    default: return m == 9 ? 0 : -EPROTO;
    }
}

/* Appends one character if all its bytes fit. */
static size_t put_utf8(char *out, size_t n, size_t size, u32 c)
{
    u8 text[4];
    size_t len;
    if (c < 0x80) text[0] = (u8)c, len = 1;
    else if (c < 0x800) text[0] = (u8)(0xc0 | c >> 6), len = 2;
    else if (c < 0x10000) text[0] = (u8)(0xe0 | c >> 12), len = 3;
    else text[0] = (u8)(0xf0 | c >> 18), len = 4;
    for (size_t i = 1; i < len; i++) text[i] = (u8)(0x80 | (c >> 6 * (len - 1 - i) & 0x3f));
    if (n + len >= size) return n;
    memcpy(out + n, text, len);
    return n + len;
}
size_t usb_parse_string(const u8 *raw, size_t length, char *out, size_t size)
{
    size_t n = 0;
    if (!size) return 0;
    if (length >= 2 && raw[1] == USB_DT_STRING) {
        size_t end = MIN(length, (size_t)raw[0]);
        for (size_t i = 2; i + 1 < end; i += 2) {
            u32 c = raw[i] | (u32)raw[i + 1] << 8;
            if (c >= 0xd800 && c < 0xdc00 && i + 3 < end) {
                u32 low = raw[i + 2] | (u32)raw[i + 3] << 8;
                if (low >= 0xdc00 && low < 0xe000) {
                    c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                    i += 2;
                }
            }
            if (!c) break;
            if (c < 0x20 || (c >= 0x7f && c < 0xa0) || (c >= 0xd800 && c < 0xe000)) c = '?';
            if (c == ' ' && !n) continue;       /* names are often padded */
            size_t after = put_utf8(out, n, size, c);
            if (after == n) break;
            n = after;
        }
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
    return n;
}
