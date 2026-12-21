/* Tests of the HID parser and of the way from a report to /dev/input. */
#include "hid_report.h"

#include <kernel/dev.h>
#include <kernel/ktest.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/vfs.h>

extern const struct file_ops input_fops;

/* --- What a program sees ---------------------------------------------------------- */
static struct file client;
static bool listen(void)
{
    memset(&client, 0, sizeof(client));
    client.flags = O_NONBLOCK;
    return input_fops.open(NULL, &client) == 0;
}
static void stop_listening(void) { input_fops.release(&client); }
/* The events since the last call as text, "|" for the end of a packet. */
static const char *events(void)
{
    static char text[512];
    size_t n = 0;
    struct input_event e;
    u64 pos = 0;
    bool repeat = false;
    text[0] = 0;
    while (input_fops.read(&client, &e, sizeof(e), &pos) == sizeof(e)) {
        /* A machine that is slow enough repeats the keys that are down. */
        bool skip = e.type == EV_SYN && repeat;
        repeat = e.type == EV_KEY && e.value == 2;
        if (skip || repeat) continue;
        if (e.type == EV_SYN) n += (size_t)scnprintf(text + n, sizeof(text) - n, "|");
        else n += (size_t)scnprintf(text + n, sizeof(text) - n, "%c%u=%d ", "?KRAD"[e.type],
                                    e.code, e.value);
    }
    return text;
}
#define REPORT(map, ...)                                                       \
    ({                                                                         \
        static const u8 data[] = {__VA_ARGS__};                                \
        u8 *copy = kmalloc(sizeof(data)); /* the exact size, for the sanitizer */ \
        memcpy(copy, data, sizeof(data));                                      \
        hid_input(map, copy, sizeof(data));                                    \
        kfree(copy);                                                           \
        events();                                                              \
    })
#define KEXPECT_EVENTS(expression, expected)                                   \
    do {                                                                       \
        const char *got = (expression);                                        \
        if (strcmp(got, (expected))) {                                         \
            ktest_fail(__FILE__, __LINE__, "\"%s\" instead of \"%s\"", got, (expected)); \
            return;                                                            \
        }                                                                      \
    } while (0)

static struct hid_map *parse(const u8 *d, size_t size, int *error)
{
    static struct hid_map map;
    u8 *copy = kmalloc(size + 1);
    memcpy(copy, d, size);
    *error = hid_parse(copy, size, &map);
    kfree(copy);
    return &map;
}

/* --- Devices ------------------------------------------------------------------------ */
KTEST(hid_boot_keyboard)
{
    int error;
    struct hid_map *map = parse(hid_boot_keyboard, hid_boot_keyboard_size, &error);
    KEXPECT(!error && listen());
    KEXPECT(map->caps == INPUT_CAP_KEYBOARD && map->input_bytes == 8 && !map->uses_ids);
    KEXPECT_EVENTS(REPORT(map, 0, 0, 0x04, 0, 0, 0, 0, 0), "K30=1 |");
    KEXPECT_EVENTS(REPORT(map, 0, 0, 0x04, 0, 0, 0, 0, 0), "");         /* nothing new */
    KEXPECT_EVENTS(REPORT(map, 0x22, 0, 0x04, 0x05, 0, 0, 0, 0), "K42=1 K48=1 K54=1 |");
    KEXPECT_EVENTS(REPORT(map, 0, 0, 0x05, 0x06, 0, 0, 0, 0), "K30=0 K42=0 K54=0 K46=1 |");
    /* Too many keys: the keyboard gives up, which must not release anything. */
    KEXPECT_EVENTS(REPORT(map, 0, 0, 1, 1, 1, 1, 1, 1), "");
    KEXPECT_EVENTS(REPORT(map, 0, 0, 0x06), "K48=0 |");         /* a short report */
    KEXPECT_EVENTS(REPORT(map, 0, 0, 0x31, 0x32, 0x64, 0xa5, 0xff, 0x65),
                   "K46=0 K43=1 K86=1 K127=1 |");
    hid_release(map);
    KEXPECT_EVENTS(events(), "K43=0 K86=0 K127=0 |");
    hid_release(map);
    KEXPECT_EVENTS(events(), "");
    u8 leds[4];
    KEXPECT_EQ(hid_led_report(map, INPUT_LED_CAPS, leds, sizeof(leds)), 1);
    KEXPECT_EQ(leds[0], 2);
    hid_led_report(map, INPUT_LED_SCROLL | INPUT_LED_NUM, leds, sizeof(leds));
    KEXPECT_EQ(leds[0], 5);
    KEXPECT_EQ(hid_led_report(map, 0, leds, 0), 0);
    stop_listening();
}
KTEST(hid_boot_mouse)
{
    int error;
    struct hid_map *map = parse(hid_boot_mouse, hid_boot_mouse_size, &error);
    KEXPECT(!error && listen() && map->caps == INPUT_CAP_REL_POINTER);
    KEXPECT_EVENTS(REPORT(map, 0, 5, 0xfe), "R0=5 R1=-2 |");
    KEXPECT_EVENTS(REPORT(map, 1, 0, 0x81), "R1=-127 K272=1 |");
    KEXPECT_EVENTS(REPORT(map, 6, 0, 0, 9, 9, 9), "K272=0 K273=1 K274=1 |");    /* extra bytes */
    KEXPECT_EVENTS(REPORT(map, 0), "K273=0 K274=0 |");
    KEXPECT_EVENTS(REPORT(map, 0, 0, 0), "");
    KEXPECT_EQ(map->led_bytes, 0);
    stop_listening();
}
/* A tablet like that of virtual machines: 0 to 32767, buttons, a wheel. */
static const u8 tablet[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00,
    0x05, 0x09, 0x19, 1, 0x29, 3, 0x15, 0, 0x25, 1, 0x95, 3, 0x75, 1, 0x81, 2,
    0x95, 1, 0x75, 5, 0x81, 1,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0, 0x26, 0xff, 0x7f, 0x75, 16, 0x95, 2, 0x81, 2,
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 8, 0x95, 1, 0x81, 6,
    0xc0, 0xc0,
};
KTEST(hid_tablet)
{
    int error;
    struct hid_map *map = parse(tablet, sizeof(tablet), &error);
    KEXPECT(!error && listen());
    KEXPECT(map->caps == INPUT_CAP_ABS_POINTER && map->input_bytes == 6);
    KEXPECT_EVENTS(REPORT(map, 0, 0, 0, 0xff, 0x7f, 0), "A0=0 A1=65535 |");
    KEXPECT_EVENTS(REPORT(map, 1, 0, 0x40, 0, 0, 0xff), "A0=32768 A1=0 R8=-1 K272=1 |");
    KEXPECT_EVENTS(REPORT(map, 0, 0xff, 0xff, 5, 0, 1), "A1=10 R8=1 K272=0 |"); /* X: no position */
    stop_listening();
}
/* The receiver of a wireless desktop: keyboard, mouse with 12-bit motion and
 * two wheels, volume keys, all behind one endpoint. */
static const u8 receiver[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 2, 0x09, 0x01, 0xa1, 0x00,
    0x05, 0x09, 0x19, 1, 0x29, 16, 0x15, 0, 0x25, 1, 0x95, 16, 0x75, 1, 0x81, 2,
    0x05, 0x01, 0x16, 0x01, 0xf8, 0x26, 0xff, 0x07, 0x75, 12, 0x95, 2,
    0x09, 0x30, 0x09, 0x31, 0x81, 6,
    0x15, 0x81, 0x25, 0x7f, 0x75, 8, 0x95, 1, 0x09, 0x38, 0x81, 6,
    0x05, 0x0c, 0x0a, 0x38, 0x02, 0x95, 1, 0x81, 6, 0xc0, 0xc0,
    0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x85, 3, 0x75, 16, 0x95, 2, 0x15, 1, 0x26, 0xff, 2,
    0x19, 1, 0x2a, 0xff, 2, 0x81, 0, 0xc0,
    0x05, 0x01, 0x09, 0x80, 0xa1, 0x01, 0x85, 4, 0x75, 2, 0x95, 1, 0x15, 1, 0x25, 3,
    0x09, 0x82, 0x09, 0x81, 0x09, 0x83, 0x81, 0x60, 0x75, 6, 0x81, 3, 0xc0,
    /* a keyboard with one bit for each key and LEDs */
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 1,
    0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0, 0x25, 1, 0x75, 1, 0x95, 8, 0x81, 2,
    0x19, 0, 0x29, 0x67, 0x95, 0x68, 0x81, 2,
    0x05, 0x08, 0x19, 1, 0x29, 5, 0x95, 5, 0x91, 2, 0x95, 3, 0x91, 1, 0xc0,
};
KTEST(hid_report_ids)
{
    int error;
    struct hid_map *map = parse(receiver, sizeof(receiver), &error);
    KEXPECT(!error && listen() && map->uses_ids && map->input_bytes == 15);
    KEXPECT_EQ(map->caps, INPUT_CAP_KEYBOARD | INPUT_CAP_REL_POINTER);
    KEXPECT_EVENTS(REPORT(map, 2, 0x10, 0, 0xff, 0xff, 0xff, 1, 0xfe),
                   "R0=-1 R1=-1 R8=1 R6=-2 K276=1 |");
    KEXPECT_EVENTS(REPORT(map, 2, 0xe0, 0xff, 0x01, 0x10, 0x00, 0, 0), "R0=1 R1=1 K276=0 |");
    /* Report 1 says nothing about what is down in report 2, and so on. */
    KEXPECT_EVENTS(REPORT(map, 2, 1, 0, 0, 0, 0, 0, 0), "K272=1 |");
    KEXPECT_EVENTS(REPORT(map, 3, 0xe9, 0, 0, 0), "K115=1 |");
    KEXPECT_EVENTS(REPORT(map, 3, 0xe2, 0, 0xea, 0), "K115=0 K113=1 K114=1 |");
    KEXPECT_EVENTS(REPORT(map, 1, 1, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0), "K29=1 K30=1 |");
    KEXPECT_EVENTS(REPORT(map, 3, 0, 0, 0, 0), "K113=0 K114=0 |");
    KEXPECT_EVENTS(REPORT(map, 4, 2), "K116=1 |");              /* power key */
    KEXPECT_EVENTS(REPORT(map, 4, 1), "K116=0 |");              /* sleep: not supported */
    KEXPECT_EVENTS(REPORT(map, 9, 1, 2, 3), "");                /* never described */
    KEXPECT_EVENTS(REPORT(map, 1), "K29=0 K30=0 |");
    hid_input(map, NULL, 0);
    hid_release(map);
    KEXPECT_EVENTS(events(), "K272=0 |");
    u8 leds[2];
    KEXPECT_EQ(hid_led_report(map, INPUT_LED_NUM, leds, sizeof(leds)), 2);
    KEXPECT(leds[0] == 1 && leds[1] == 1);
    stop_listening();
}
KTEST(hid_touch_screen)
{
    /* Two fingers; only the first one moves the pointer. */
    static const u8 d[] = {
        0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
#define FINGER                                                                 \
        0x09, 0x22, 0xa1, 0x02, 0x05, 0x0d, 0x09, 0x42, 0x15, 0, 0x25, 1,      \
        0x75, 1, 0x95, 1, 0x81, 2, 0x95, 7, 0x81, 3,                           \
        0x05, 0x01, 0x26, 0xe8, 3, 0x75, 16, 0x95, 1,                          \
        0x09, 0x30, 0x81, 2, 0x09, 0x31, 0x81, 2, 0x05, 0x0d, 0xc0
        FINGER, FINGER, 0xc0,
    };
    int error;
    struct hid_map *map = parse(d, sizeof(d), &error);
    KEXPECT(!error && listen() && map->caps == INPUT_CAP_ABS_POINTER && map->input_bytes == 10);
    KEXPECT_EVENTS(REPORT(map, 1, 0xf4, 1, 0xe8, 3, 0, 1, 0, 1, 0), "A0=32767 A1=65535 K272=1 |");
    KEXPECT_EVENTS(REPORT(map, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0), "A0=0 A1=0 K272=0 |");
    stop_listening();
}
KTEST(hid_other_devices)
{
    static const u8 joystick[] = {
        0x05, 0x01, 0x09, 0x04, 0xa1, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0, 0x26, 0xff, 0, 0x75, 8,
        0x95, 2, 0x81, 2, 0x05, 0x09, 0x19, 1, 0x29, 8, 0x25, 1, 0x75, 1, 0x95, 8, 0x81, 2, 0xc0,
    };
    static const u8 vendor[] = {
        0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x15, 0, 0x26, 0xff, 0, 0x75, 8, 0x95, 64,
        0x09, 1, 0x81, 2, 0x09, 2, 0x91, 2, 0xc0,
    };
    int error;
    parse(joystick, sizeof(joystick), &error);
    KEXPECT_EQ(error, -ENODEV);
    parse(vendor, sizeof(vendor), &error);
    KEXPECT_EQ(error, -ENODEV);
    parse(vendor, 0, &error);
    KEXPECT_EQ(error, -ENODEV);
}

/* --- Broken descriptors ---------------------------------------------------------------- */
#define PARSE_ERROR(...)                                                       \
    ({                                                                         \
        static const u8 d[] = {__VA_ARGS__};                                   \
        int error;                                                             \
        parse(d, sizeof(d), &error);                                           \
        error;                                                                 \
    })
KTEST(hid_broken_descriptors)
{
    KEXPECT_EQ(PARSE_ERROR(0xb4), -EPROTO);                     /* pop without push */
    KEXPECT_EQ(PARSE_ERROR(0xa4, 0xa4, 0xa4, 0xa4, 0xa4), -EPROTO);
    KEXPECT_EQ(PARSE_ERROR(0xc0), -EPROTO);                     /* an end without a beginning */
    KEXPECT_EQ(PARSE_ERROR(0x85, 0x00), -EPROTO);               /* report ID 0 */
    KEXPECT_EQ(PARSE_ERROR(0x86, 0x00, 0x01), -EPROTO);         /* and 256 */
    KEXPECT_EQ(PARSE_ERROR(0x75, 32, 0x97, 0xff, 0xff, 0xff, 0xff, 0x81, 2), -EPROTO);
    KEXPECT_EQ(PARSE_ERROR(0x77, 0xff, 0xff, 0xff, 0xff, 0x97, 0xff, 0xff, 0xff, 0xff, 0x81, 2),
               -EPROTO);
    KEXPECT_EQ(PARSE_ERROR(0xfe, 0xff, 0x00), -ENODEV);         /* a long item past the end */
    KEXPECT_EQ(PARSE_ERROR(0xfe), -ENODEV);
    KEXPECT_EQ(PARSE_ERROR(0x27, 0xff), -ENODEV);               /* truncated */
}
/* Random changes to real descriptors, then random reports: nothing may go out
 * of bounds (the sanitizer sees to that) and nothing may come out that other
 * parts of the system do not expect. */
KTEST(hid_fuzzed)
{
    static const struct { const u8 *d; size_t size; } base[] = {
        {receiver, sizeof(receiver)}, {tablet, sizeof(tablet)}};
    u32 r = 7;
    u8 *d = kmalloc(sizeof(receiver)), *report = kmalloc(64);
    struct hid_map *map = kmalloc(sizeof(*map));
    KEXPECT(d && report && map && listen());
    unsigned usable = 0;
    for (int i = 0; i < 6000; i++) {
        const u8 *from = base[i & 1].d;
        size_t size = base[i & 1].size;
        memcpy(d, from, size);
        for (int k = 0; k <= i % 6; k++) {
            r = r * 1103515245 + 12345;
            d[(r >> 8) % size] = (u8)(r >> 20);
        }
        if (hid_parse(d, size, map)) continue;
        usable++;
        KEXPECT(map->control_count <= HID_MAX_CONTROLS && map->array_count <= HID_MAX_ARRAYS);
        KEXPECT(map->input_bytes <= HID_MAX_REPORT_BYTES + 1);
        for (int n = 0; n < 4; n++) {
            for (int k = 0; k < 64; k++) report[k] = (u8)((r = r * 1103515245 + 12345) >> 17);
            if (map->uses_ids) report[0] &= 7;
            hid_input(map, report, r % 65);
            struct input_event e;
            u64 pos = 0;
            while (input_fops.read(&client, &e, sizeof(e), &pos) == sizeof(e)) {
                switch (e.type) {
                case EV_KEY: KEXPECT(e.code < HID_CODES); break;
                case EV_REL: KEXPECT(e.code <= REL_WHEEL && e.value == (s16)e.value); break;
                case EV_ABS: KEXPECT(e.code <= ABS_Y && e.value >= 0 && e.value <= 65535); break;
                default: KEXPECT_EQ(e.type, EV_SYN);
                }
            }
        }
        u8 leds[HID_MAX_REPORT_BYTES / 64];
        KEXPECT(hid_led_report(map, 7, leds, sizeof(leds)) <= sizeof(leds));
        hid_release(map);
        events();
    }
    KEXPECT(usable > 1000);
    stop_listening();
    kfree(d);
    kfree(report);
    kfree(map);
}
