/* The HID driver with simulated keyboards, mice and tablets, up to what a
 * program reads from /dev/input. */
#include "sim.h"

#include "kernel/drivers/input/input_core.h"
#include "kernel/drivers/usb/hid_report.h"

#include <kernel/dev.h>
#include <kernel/ktest.h>
#include <kernel/mm.h>
#include <kernel/string.h>

#define SECONDS(n) ((n) * NSEC_PER_SEC)
#define MS(n) ((n) * NSEC_PER_MSEC)

/* --- The device ------------------------------------------------------------------ */
struct sim_hid {
    struct sim_device d;
    u8 config[34];
    const u8 *report_desc;
    u32 report_desc_size;
    u8 report[8][8];                    /* waiting to be read */
    unsigned head, tail;
    unsigned errors;                    /* for the next reads ... */
    int error;                          /* ... this */
    int led_error;
    u8 leds, protocol, idle;
    unsigned led_reports;
};
static const u8 hid_desc[18] = {18, 1, 0x10, 1, 0, 0, 0, 8, 0xfe, 0xca, 0x02, 0, 0, 1, 0, 1, 0, 1};
static int hid_control(struct sim_device *d, const struct usb_setup *s, u8 *data)
{
    struct sim_hid *h = container_of(d, struct sim_hid, d);
    if (s->type == (USB_DIR_IN | USB_RECIP_INTERFACE) && s->value == USB_DT_HID_REPORT << 8) {
        if (!h->report_desc) return -EPIPE;
        memcpy(data, h->report_desc, h->report_desc_size);
        return (int)h->report_desc_size;
    }
    if (s->type != (USB_TYPE_CLASS | USB_RECIP_INTERFACE)) return -EPIPE;
    switch (s->request) {
    case 0x09:
        h->led_reports++;
        if (h->led_error) return h->led_error;
        h->leds = data[0];
        return 0;
    case 0x0a: h->idle = (u8)(s->value >> 8); return 0;
    case 0x0b: h->protocol = (u8)s->value; return 0;
    }
    return -EPIPE;
}
static int hid_transfer(struct sim_device *d, u8 ep, u8 *data, u32 length)
{
    struct sim_hid *h = container_of(d, struct sim_hid, d);
    if (h->errors) {
        h->errors--;
        return h->error;
    }
    if (h->head == h->tail) return -EAGAIN;
    memcpy(data, h->report[h->tail++ % 8], 8);
    return 8;
}
static void sim_hid(struct sim_hid *h, u8 subclass, u8 protocol, const u8 *desc, size_t size)
{
    memset(h, 0, sizeof(*h));
    const u8 config[] = {9, 2, 34, 0, 1, 1, 0, 0xa0, 50,
                         9, 4, 0, 0, 1, USB_CLASS_HID, subclass, protocol, 0,
                         9, USB_DT_HID, 0x11, 1, 0, 1, USB_DT_HID_REPORT, (u8)size, (u8)(size >> 8),
                         7, 5, 0x81, 3, 8, 0, 10};
    _Static_assert(sizeof(config) == sizeof(h->config), "wTotalLength");
    memcpy(h->config, config, sizeof(config));
    h->d.speed = USB_SPEED_LOW;
    h->d.desc = hid_desc;
    h->d.desc_size = 18;
    h->d.config = h->config;
    h->d.config_size = sizeof(config);
    h->d.strings[1] = "Simulated HID";
    h->d.control = hid_control;
    h->d.transfer = hid_transfer;
    h->report_desc = desc;
    h->report_desc_size = (u32)size;
    h->protocol = h->idle = 0xff;
}
#define REPORT(h, ...)                                                         \
    do {                                                                       \
        memcpy((h)->report[(h)->head++ % 8], (const u8[8]){__VA_ARGS__}, 8);   \
        host_run_for(MS(30));                                                  \
    } while (0)

/* --- What a program sees --------------------------------------------------------- */
extern const struct file_ops input_fops;
static struct file client;
static struct sim_hc *bus;
static const char *events(void)
{
    static char text[512];
    struct input_event e;
    size_t n = 0;
    u64 pos = 0;
    text[0] = 0;
    while (input_fops.read(&client, &e, sizeof(e), &pos) == sizeof(e)) {
        if (e.type == EV_SYN) n += (size_t)scnprintf(text + n, sizeof(text) - n, "|");
        else n += (size_t)scnprintf(text + n, sizeof(text) - n, "%c%u=%d ", "?KRAD"[e.type],
                                    e.code, e.value);
    }
    return text;
}
#define KEXPECT_EVENTS(expected)                                               \
    do {                                                                       \
        const char *got = events();                                            \
        if (strcmp(got, (expected))) {                                         \
            ktest_fail(__FILE__, __LINE__, "\"%s\" instead of \"%s\"", got, (expected)); \
            return;                                                            \
        }                                                                      \
    } while (0)
static bool start(void)
{
    if (!bus) {
        bus = sim_create(false, 100);
        host_run_for(SECONDS(1));
    }
    if (bus->port[0].dev) {
        sim_unplug(bus, &bus->port[0]);
        host_run_for(SECONDS(5));
    }
    bus->fail_at = 0;
    input_set_leds(0);
    if (client.priv) input_fops.release(&client);
    memset(&client, 0, sizeof(client));
    client.flags = O_NONBLOCK;
    return bus && input_fops.open(NULL, &client) == 0;
}
static void plug(struct sim_hid *h)
{
    sim_plug(bus, &bus->port[0], &h->d);
    host_run_for(SECONDS(1));
}
static void unplug(void)
{
    sim_unplug(bus, &bus->port[0]);
    host_run_for(SECONDS(1));
}
static void finish(void)
{
    input_fops.release(&client);
    client.priv = NULL;
}

KTEST(usb_hid_keyboard)
{
    static struct sim_hid h;
    KEXPECT(start());
    size_t memory = host_live_allocations();
    sim_hid(&h, 1, 1, hid_boot_keyboard, hid_boot_keyboard_size);
    plug(&h);
    KEXPECT_EVENTS("D1=1 |");
    KEXPECT(h.protocol == 1 && h.idle == 0 && h.led_reports == 1 && h.leds == 0);
    REPORT(&h, 2, 0, 0x04);
    KEXPECT_EVENTS("K30=1 K42=1 |");
    REPORT(&h, 0);
    KEXPECT_EVENTS("K30=0 K42=0 |");
    input_set_leds(INPUT_LED_CAPS);
    host_run_for(MS(20));
    KEXPECT(h.leds == 2 && h.led_reports == 2);
    /* Many changes at once: only the last one has to arrive. */
    for (u32 i = 0; i < 20; i++) input_set_leds(i & 7);
    host_run_for(MS(20));
    KEXPECT(h.leds == (1 | 4) && h.led_reports <= 5);           /* num lock, scroll lock */
    /* Unplugged with a key down. */
    REPORT(&h, 0, 0, 0x05);
    KEXPECT_EVENTS("K48=1 |");
    unplug();
    KEXPECT_EVENTS("K48=0 |D1=0 |");
    input_set_leds(INPUT_LED_NUM);      /* nobody there: no harm */
    KEXPECT_EQ(host_live_allocations(), memory);
    KEXPECT(sim_ok(bus));
    finish();
}
KTEST(usb_hid_two_keyboards)
{
    static struct sim_hid a, b;
    KEXPECT(start());
    sim_hid(&a, 1, 1, hid_boot_keyboard, hid_boot_keyboard_size);
    sim_hid(&b, 1, 1, hid_boot_keyboard, hid_boot_keyboard_size);
    input_set_leds(INPUT_LED_NUM);
    plug(&a);
    sim_plug(bus, &bus->port[1], &b.d);
    host_run_for(SECONDS(1));
    events();
    KEXPECT(a.leds == 1 && b.leds == 1);
    b.led_error = -EPIPE;               /* refuses: no endless repetition */
    unsigned before = b.led_reports;
    input_set_leds(INPUT_LED_CAPS);
    host_run_for(SECONDS(1));
    KEXPECT(a.leds == 2 && b.leds == 1 && b.led_reports == before + 1);
    b.led_error = 0;
    unplug();
    input_set_leds(INPUT_LED_NUM | INPUT_LED_CAPS);
    host_run_for(SECONDS(1));
    KEXPECT(b.leds == 3);
    sim_unplug(bus, &bus->port[1]);
    host_run_for(SECONDS(1));
    KEXPECT(sim_ok(bus) && bus->devices == 0);
    finish();
}
KTEST(usb_hid_boot_protocol)
{
    static const u8 nonsense[] = {0xc0, 0xc0, 0xc0};
    static struct sim_hid h;
    KEXPECT(start());
    sim_hid(&h, 1, 2, nonsense, sizeof(nonsense));
    plug(&h);
    KEXPECT_EVENTS("D2=1 |");
    KEXPECT_EQ(h.protocol, 0);
    REPORT(&h, 1, 3, 0xff);
    KEXPECT_EVENTS("R0=3 R1=-1 K272=1 |");
    unplug();
    KEXPECT_EVENTS("K272=0 |D2=0 |");
    /* The descriptor cannot be read at all. */
    sim_hid(&h, 1, 1, NULL, 65);
    plug(&h);
    KEXPECT_EVENTS("D1=1 |");
    KEXPECT_EQ(h.protocol, 0);
    unplug();
    KEXPECT_EVENTS("D1=0 |");
    /* Without the boot subclass there is nothing to fall back to. */
    sim_hid(&h, 0, 0, nonsense, sizeof(nonsense));
    plug(&h);
    KEXPECT_EVENTS("");
    unplug();
    KEXPECT_EVENTS("");
    KEXPECT(sim_ok(bus) && bus->devices == 0);
    finish();
}
KTEST(usb_hid_errors)
{
    static struct sim_hid h;
    KEXPECT(start());
    sim_hid(&h, 1, 1, hid_boot_keyboard, hid_boot_keyboard_size);
    plug(&h);
    KEXPECT_EVENTS("D1=1 |");
    static const int errors[] = {-EPIPE, -EIO};
    for (unsigned i = 0; i < 2; i++) {
        for (unsigned n = 1; n <= 3; n++) {
            h.error = errors[i];
            h.errors = n;
            host_run_for(SECONDS(1));
            unsigned resets = h.d.resets;
            REPORT(&h, 0, 0, 0x04);
            KEXPECT_EVENTS("K30=1 |");
            REPORT(&h, 0);
            KEXPECT_EVENTS("K30=0 |");
            KEXPECT_EQ(h.d.resets, resets);
        }
    }
    /* An endpoint that never recovers: the device starts again. */
    REPORT(&h, 0, 0, 0x04);
    KEXPECT_EVENTS("K30=1 |");
    unsigned resets = h.d.resets;
    h.error = -EPIPE;
    h.errors = 8;
    host_run_for(SECONDS(3));
    KEXPECT(h.d.resets > resets);
    KEXPECT_EVENTS("K30=0 |D1=0 |D1=1 |");
    REPORT(&h, 0, 0, 0x05);
    KEXPECT_EVENTS("K48=1 |");
    unplug();
    KEXPECT(sim_ok(bus) && bus->devices == 0);
    finish();
}
