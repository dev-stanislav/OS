/* Tests of the descriptor parsers.  They need no hardware and also run on the
 * build machine, under the address sanitizer (tests/host/usb). */
#include "usb_core.h"

#include <kernel/ktest.h>
#include <kernel/mm.h>
#include <kernel/string.h>

/* What usb_parse_config() keeps must be kmalloc memory of the exact size, so
 * that the sanitizer notices every read beyond it. */
static struct usb_config *parse(const u8 *data, u32 length, enum usb_speed speed)
{
    u8 *raw = kmalloc(length ? length : 1);
    if (!raw) return ERR_PTR(-ENOMEM);
    memcpy(raw, data, length);
    struct usb_config *c = usb_parse_config(raw, length, speed);
    if (IS_ERR(c)) kfree(raw);
    return c;
}
/* A keyboard with an extra interface that has two settings. */
static const u8 composite[] = {
    9, 2, 84, 0, 2, 1, 0, 0xa0, 50,
    9, 4, 0, 0, 1, 3, 1, 1, 0,          /* interface 0 */
    9, 0x21, 0x11, 1, 0, 1, 0x22, 63, 0,
    7, 5, 0x81, 3, 8, 0, 10,
    9, 4, 1, 0, 0, 0xff, 1, 2, 0,       /* interface 1, empty setting */
    9, 4, 1, 1, 2, 0xff, 1, 2, 0,       /* interface 1, setting 1 */
    7, 5, 0x82, 2, 0, 2, 0,
    7, 5, 0x03, 2, 0, 2, 0,
    9, 0x21, 1, 2, 3, 4, 5, 6, 7,
    9, 0x41, 1, 2, 3, 4, 5, 6, 7,
};

KTEST(usb_config_parser)
{
    struct usb_config *c = parse(composite, sizeof(composite), USB_SPEED_HIGH);
    KEXPECT(!IS_ERR(c));
    KEXPECT(c->value == 1 && c->max_power_ma == 100 && c->interface_count == 2);
    struct usb_interface *a = &c->interface[0], *b = &c->interface[1];
    KEXPECT(a->number == 0 && a->alt->class_code == 3 && a->alt->endpoint_count == 1);
    KEXPECT(a->alt->endpoint[0].address == 0x81 && a->alt->endpoint[0].max_packet == 8);
    KEXPECT(a->alt->endpoint[0].interval == 10 && a->alt->endpoint[0].type == USB_EP_INTERRUPT);
    const u8 *hid = usb_find_descriptor(a, USB_DT_HID, 9);
    KEXPECT(hid && hid[7] == 63);
    KEXPECT(!usb_find_descriptor(a, USB_DT_HID, 10) && !usb_find_descriptor(a, 0x41, 2));
    KEXPECT(b->number == 1 && b->alt->number == 0 && b->alt->endpoint_count == 0);
    KEXPECT(b->alts->next && b->alts->next->number == 1 && !b->alts->next->next);
    KEXPECT(!usb_find_endpoint(b, USB_EP_BULK, USB_DIR_IN));
    b->alt = b->alts->next;
    KEXPECT(usb_find_endpoint(b, USB_EP_BULK, USB_DIR_IN)->max_packet == 512);
    KEXPECT(usb_find_endpoint(b, USB_EP_BULK, USB_DIR_OUT)->address == 3);
    KEXPECT(usb_find_descriptor(b, 0x41, 9) && usb_find_descriptor(b, 0x21, 9));
    usb_free_config(c);
    /* Low speed has no bulk endpoints; the devices that claim them are lying. */
    c = parse(composite, sizeof(composite), USB_SPEED_LOW);
    KEXPECT(!IS_ERR(c) && c->interface[1].alts->next->endpoint_count == 0);
    usb_free_config(c);
}

KTEST(usb_config_parser_rejects)
{
    u8 d[sizeof(composite)];
    /* Every truncation gives an error or a consistent result. */
    for (u32 n = 0; n <= sizeof(composite); n++) {
        struct usb_config *c = parse(composite, n, USB_SPEED_FULL);
        KEXPECT(n >= 18 ? !IS_ERR(c) : PTR_ERR(c) == -EPROTO);
        if (!IS_ERR(c)) usb_free_config(c);
    }
    memcpy(d, composite, sizeof(d));
    d[1] = 3;
    KEXPECT_EQ(PTR_ERR(parse(d, sizeof(d), USB_SPEED_FULL)), -EPROTO);
    d[1] = 2, d[0] = 200;
    KEXPECT_EQ(PTR_ERR(parse(d, sizeof(d), USB_SPEED_FULL)), -EPROTO);
    d[0] = 9, d[9] = 0;                 /* length 0: the walk must end */
    KEXPECT_EQ(PTR_ERR(parse(d, sizeof(d), USB_SPEED_FULL)), -EPROTO);
    d[9] = 9, d[2] = 20;                /* only the first interface counts */
    struct usb_config *c = parse(d, sizeof(d), USB_SPEED_FULL);
    KEXPECT(!IS_ERR(c) && c->interface_count == 1 && c->interface[0].alt->endpoint_count == 0);
    usb_free_config(c);
    /* The same setting twice, the same endpoint twice, endpoint 0. */
    memcpy(d, composite, sizeof(d));
    d[46] = 0;                          /* setting 1 of interface 1 becomes 0 */
    d[29] = 0x80;                       /* the keyboard's endpoint becomes 0 */
    c = parse(d, sizeof(d), USB_SPEED_HIGH);
    KEXPECT(!IS_ERR(c) && c->interface_count == 2);
    KEXPECT(!c->interface[1].alts->next && c->interface[0].alt->endpoint_count == 0);
    usb_free_config(c);
    memcpy(d, composite, sizeof(d));
    d[61] = 0x82;
    c = parse(d, sizeof(d), USB_SPEED_HIGH);
    KEXPECT(!IS_ERR(c) && c->interface[1].alts->next->endpoint_count == 1);
    usb_free_config(c);
}

KTEST(usb_config_parser_many_interfaces)
{
    enum { COUNT = 200 };
    u8 *d = kzalloc(9 + COUNT * 9);
    KEXPECT(d != NULL);
    memcpy(d, composite, 9);
    d[2] = (u8)(9 + COUNT * 9), d[3] = (9 + COUNT * 9) >> 8;
    for (int i = 0; i < COUNT; i++)
        memcpy(d + 9 + i * 9, (const u8[]){9, 4, (u8)i, 0, 0, 3, 0, 0, 0}, 9);
    struct usb_config *c = parse(d, 9 + COUNT * 9, USB_SPEED_HIGH);
    KEXPECT(!IS_ERR(c) && c->interface_count == USB_MAX_INTERFACES);
    usb_free_config(c);
    for (int i = 0; i < COUNT; i++) d[9 + i * 9 + 2] = 0, d[9 + i * 9 + 3] = (u8)i;
    c = parse(d, 9 + COUNT * 9, USB_SPEED_HIGH);
    KEXPECT(!IS_ERR(c) && c->interface_count == 1 && c->interface[0].alt->number == 0);
    usb_free_config(c);
    kfree(d);
}

KTEST(usb_config_parser_superspeed)
{
    static const u8 d[] = {
        9, 2, 44, 0, 1, 1, 0, 0x80, 12,
        9, 4, 0, 0, 2, 8, 6, 0x50, 0,
        7, 5, 0x81, 2, 0, 4, 0, 6, 0x30, 15, 0, 0, 0,
        7, 5, 0x82, 3, 0, 4, 9, 6, 0x30, 2, 0, 0, 12,
    };
    struct usb_config *c = parse(d, sizeof(d), USB_SPEED_SUPER);
    KEXPECT(!IS_ERR(c) && c->max_power_ma == 96);
    struct usb_endpoint *e = c->interface[0].alt->endpoint;
    KEXPECT(e[0].max_packet == 1024 && e[0].burst == 15);
    KEXPECT(e[1].max_packet == 1024 && e[1].burst == 2 && e[1].bytes_per_interval == 3072);
    KEXPECT_EQ(e[1].interval, 9);
    usb_free_config(c);
    c = parse(d, sizeof(d), USB_SPEED_HIGH);    /* the companions mean nothing here */
    KEXPECT(!IS_ERR(c) && c->interface[0].alt->endpoint[0].burst == 0);
    usb_free_config(c);
}

KTEST(usb_config_parser_fuzzed)
{
    u32 r = 99;
    u8 *d = kmalloc(sizeof(composite));
    KEXPECT(d != NULL);
    for (int i = 0; i < 20000; i++) {
        memcpy(d, composite, sizeof(composite));
        for (int k = 0; k <= i % 9; k++) {
            r = r * 1103515245 + 12345;
            d[(r >> 8) % sizeof(composite)] = (u8)(r >> 20);
        }
        struct usb_config *c = parse(d, sizeof(composite), (enum usb_speed)(i % 5));
        if (IS_ERR(c)) {
            KEXPECT_EQ(PTR_ERR(c), -EPROTO);
            continue;
        }
        KEXPECT(c->interface_count >= 1);
        for (u32 n = 0; n < c->interface_count; n++) {
            KEXPECT(c->interface[n].alt && c->interface[n].alt->endpoint_count <= 30);
            for (u8 e = 0; e < c->interface[n].alt->endpoint_count; e++) {
                const struct usb_endpoint *ep = &c->interface[n].alt->endpoint[e];
                KEXPECT((ep->address & 15) && ep->max_packet && ep->max_packet <= 1024);
            }
            usb_find_descriptor(&c->interface[n], (u8)r, 9);
        }
        usb_free_config(c);
    }
    kfree(d);
}

KTEST(usb_device_descriptor)
{
    struct usb_device_desc d = {.length = 18, .type = 1, .max_packet0 = 64, .configurations = 1};
    KEXPECT_EQ(sizeof(d), 18);
    KEXPECT_EQ(usb_check_device_desc(&d, USB_SPEED_HIGH), 0);
    KEXPECT_EQ(usb_check_device_desc(&d, USB_SPEED_FULL), 0);
    KEXPECT_EQ(usb_check_device_desc(&d, USB_SPEED_LOW), -EPROTO);
    KEXPECT_EQ(usb_check_device_desc(&d, USB_SPEED_SUPER), -EPROTO);
    d.max_packet0 = 9;
    KEXPECT_EQ(usb_check_device_desc(&d, USB_SPEED_SUPER), 0);
    KEXPECT_EQ(usb_check_device_desc(&d, USB_SPEED_FULL), -EPROTO);
    d.configurations = 0;
    KEXPECT_EQ(usb_check_device_desc(&d, USB_SPEED_SUPER), -EPROTO);
    d.configurations = 1, d.length = 17;
    KEXPECT_EQ(usb_check_device_desc(&d, USB_SPEED_SUPER), -EPROTO);
}

KTEST(usb_strings)
{
    char out[12];
    static const u8 text[] = {18, 3, ' ', 0, 'U', 0, 'S', 0, 'B', 0, 0x20, 0x04, 0x07, 0,
                              ' ', 0, ' ', 0};
    KEXPECT_EQ(usb_parse_string(text, sizeof(text), out, sizeof(out)), 6);
    KEXPECT(!strcmp(out, "USB\xd0\xa0?"));      /* padding gone, control character replaced */
    KEXPECT_EQ(usb_parse_string(text, 9, out, sizeof(out)), 2);     /* half a character */
    KEXPECT_EQ(usb_parse_string(text, 1, out, sizeof(out)), 0);
    KEXPECT_EQ(usb_parse_string(text, sizeof(text), out, 5), 3);    /* no half UTF-8 */
    KEXPECT(!strcmp(out, "USB"));
    static const u8 emoji[] = {8, 3, 0x3d, 0xd8, 0x00, 0xde, 0x3d, 0xd8};   /* pair, lone half */
    KEXPECT_EQ(usb_parse_string(emoji, sizeof(emoji), out, sizeof(out)), 5);
    KEXPECT(!strcmp(out, "\xf0\x9f\x98\x80?"));
    static const u8 wrong[] = {4, 4, 'x', 0};
    KEXPECT(usb_parse_string(wrong, sizeof(wrong), out, sizeof(out)) == 0 && !out[0]);
}
