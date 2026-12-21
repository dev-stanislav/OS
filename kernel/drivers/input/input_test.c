#include <kernel/dev.h>
#include <kernel/file.h>
#include <kernel/ktest.h>
#include <kernel/mm.h>
#include <kernel/process.h>
#include <kernel/string.h>
#include <kernel/time.h>

#include "input_core.h"
#include "ps2.h"

extern const struct file_ops input_fops;

static struct file *client_open(void)
{
    struct file *f = kzalloc(sizeof(*f));
    if (!f) return NULL;
    f->flags = O_NONBLOCK;
    if (input_fops.open(NULL, f)) {
        kfree(f);
        return NULL;
    }
    return f;
}
static void client_close(struct file *f)
{
    input_fops.release(f);
    kfree(f);
}
static size_t client_read(struct file *f, struct input_event *e, size_t max)
{
    u64 pos = 0;
    ssize_t n = input_fops.read(f, e, max * sizeof(*e), &pos);
    return n < 0 ? 0 : (size_t)n / sizeof(*e);
}
static bool is(const struct input_event *e, u16 type, u16 code, s32 value)
{
    return e->type == type && e->code == code && e->value == value;
}

KTEST(input_packets_reach_every_client)
{
    struct input_event e[8];
    struct file *a = client_open(), *b = client_open();
    KEXPECT(a && b);
    KEXPECT_EQ(input_fops.poll(a, NULL), 0);
    input_report(EV_REL, REL_X, 5);
    input_report(EV_REL, REL_Y, 0);             /* no motion, no event */
    input_report(EV_ABS, ABS_X, 70000);         /* clamped */
    input_sync();
    input_sync();                               /* empty packets are dropped */
    KEXPECT_EQ(input_fops.poll(a, NULL), POLLIN);
    KEXPECT_EQ(client_read(a, e, 1), 1);
    KEXPECT(is(&e[0], EV_REL, REL_X, 5) && e[0].time_ns != 0);
    KEXPECT_EQ(client_read(a, e, 8), 2);
    KEXPECT(is(&e[0], EV_ABS, ABS_X, 65535) && is(&e[1], EV_SYN, 0, 0));
    KEXPECT_EQ(client_read(b, e, 8), 3);
    u64 pos = 0;
    KEXPECT_EQ(input_fops.read(a, e, sizeof(e), &pos), -EAGAIN);
    KEXPECT_EQ(input_fops.read(a, e, 5, &pos), -EINVAL);
    KEXPECT_EQ(input_fops.ioctl(a, 0x1234, 0), -ENOTTY);
    client_close(a);
    client_close(b);
}

KTEST(input_repeat_and_duplicates)
{
    struct input_event e[32];
    struct file *f = client_open();
    KEXPECT(f != NULL);
    input_key(KEY_A, true);
    input_key(KEY_A, true);                     /* typematic of the device */
    input_sync();
    KEXPECT(input_key_is_down(KEY_A));
    KEXPECT_EQ(client_read(f, e, 32), 2);
    thread_sleep_ns(300 * NSEC_PER_MSEC);
    KEXPECT_EQ(client_read(f, e, 32), 0);
    thread_sleep_ns(200 * NSEC_PER_MSEC);       /* 500 ms: past the 400 ms delay */
    size_t n = client_read(f, e, 32);
    KEXPECT(n >= 4 && is(&e[0], EV_KEY, KEY_A, 2) && is(&e[1], EV_SYN, 0, 0));
    input_key(KEY_A, false);
    input_key(KEY_A, false);
    input_sync();
    client_read(f, e, 32);
    thread_sleep_ns(600 * NSEC_PER_MSEC);
    KEXPECT_EQ(client_read(f, e, 32), 0);
    input_key(KEY_LEFTSHIFT, true);             /* modifiers do not repeat */
    thread_sleep_ns(600 * NSEC_PER_MSEC);
    KEXPECT_EQ(client_read(f, e, 32), 1);
    input_key(KEY_LEFTSHIFT, false);
    input_sync();
    client_close(f);
}

KTEST(input_overflow_never_loses_a_release)
{
    static struct input_event e[300];
    struct file *f = client_open();
    KEXPECT(f != NULL);
    input_key(KEY_X, true);
    for (int i = 0; i < 400; i++) {             /* the reader sleeps */
        input_report(EV_REL, REL_X, 1);
        input_sync();
    }
    input_key(KEY_X, false);
    input_key(BTN_LEFT, true);
    input_sync();
    KEXPECT_EQ(client_read(f, e, 300), 256);
    KEXPECT(is(&e[0], EV_KEY, KEY_X, 1));
    size_t n = client_read(f, e, 300);
    KEXPECT_EQ(n, 3);
    KEXPECT(is(&e[0], EV_KEY, KEY_X, 0) && is(&e[1], EV_KEY, BTN_LEFT, 1));
    KEXPECT(is(&e[2], EV_SYN, 0, 0));
    input_key(BTN_LEFT, false);
    input_sync();
    client_close(f);
}

#ifndef __MINIOS_KERNEL__
/* These replace the real console handler, or pass kernel memory to ioctls. */
#include "tests/host/kshim.h"

static struct { u16 code; s32 value; } console_events[16];
static unsigned console_count;
static void console_sink(u16 code, s32 value)
{
    if (console_count < ARRAY_SIZE(console_events)) {
        console_events[console_count].code = code;
        console_events[console_count].value = value;
    }
    console_count++;
}
KTEST(input_grab_releases_keys_of_others)
{
    struct input_event e[8];
    struct file *a = client_open(), *b = client_open();
    KEXPECT(a && b);
    input_set_console_handler(console_sink);
    input_key(KEY_LEFTCTRL, true);
    input_sync();
    KEXPECT_EQ(client_read(b, e, 8), 2);
    KEXPECT_EQ(input_fops.ioctl(a, INPUT_GRAB, 1), 0);
    KEXPECT_EQ(input_fops.ioctl(b, INPUT_GRAB, 1), -EBUSY);
    KEXPECT_EQ(client_read(b, e, 8), 2);
    KEXPECT(is(&e[0], EV_KEY, KEY_LEFTCTRL, 0));
    KEXPECT_EQ(console_count, 2);
    KEXPECT(console_events[1].code == KEY_LEFTCTRL && console_events[1].value == 0);
    input_key(KEY_LEFTCTRL, false);
    input_key(KEY_B, true);
    input_sync();
    KEXPECT_EQ(client_read(b, e, 8), 0);
    KEXPECT_EQ(console_count, 2);
    client_close(a);                            /* closing ends the grab */
    input_key(KEY_B, false);                    /* b never saw the press */
    input_sync();
    KEXPECT_EQ(client_read(b, e, 8), 1);
    KEXPECT(is(&e[0], EV_SYN, 0, 0));
    input_key(KEY_C, true);
    input_key(KEY_C, false);
    KEXPECT_EQ(console_count, 4);
    input_set_console_handler(NULL);
    client_close(b);
}

static u32 seen_leds;
static void led_hook(u32 leds) { seen_leds = leds; }
KTEST(input_ioctls)
{
    struct input_event e[4];
    struct file *f = client_open();
    KEXPECT(f != NULL);
#define IOCTL(cmd, arg) input_fops.ioctl(f, cmd, (uintptr_t)(arg))
    input_set_led_hook(led_hook);
    KEXPECT_EQ(IOCTL(INPUT_SETLEDS, INPUT_LED_CAPS), 0);
    KEXPECT_EQ(seen_leds, INPUT_LED_CAPS);
    KEXPECT_EQ(IOCTL(INPUT_SETLEDS, 8), -EINVAL);
    u32 caps = 0;
    input_add_caps(INPUT_CAP_KEYBOARD);
    KEXPECT_EQ(IOCTL(INPUT_GETCAPS, &caps), 0);
    KEXPECT(caps & INPUT_CAP_KEYBOARD);
    KEXPECT_EQ(IOCTL(INPUT_GETCAPS, NULL), -EFAULT);

    struct input_repeat r = {.delay_ms = 100, .period_ms = 0};
    KEXPECT_EQ(IOCTL(INPUT_SETREPEAT, &r), -EINVAL);
    r = (struct input_repeat){0, 0};
    KEXPECT_EQ(IOCTL(INPUT_SETREPEAT, &r), 0);
    input_key(KEY_A, true);
    thread_sleep_ns(NSEC_PER_SEC);
    KEXPECT_EQ(client_read(f, e, 4), 1);
    input_key(KEY_A, false);
    KEXPECT_EQ(client_read(f, e, 4), 1);
    r = (struct input_repeat){400, 33};
    KEXPECT_EQ(IOCTL(INPUT_SETREPEAT, &r), 0);

    struct input_event in = {.type = EV_KEY, .code = KEY_Z, .value = 1};
    KEXPECT_EQ(IOCTL(INPUT_INJECT, &in), 0);
    in.value = 0;
    KEXPECT_EQ(IOCTL(INPUT_INJECT, &in), 0);
    KEXPECT_EQ(client_read(f, e, 4), 2);
    KEXPECT(is(&e[0], EV_KEY, KEY_Z, 1) && is(&e[1], EV_KEY, KEY_Z, 0));
    in.code = 600;
    KEXPECT_EQ(IOCTL(INPUT_INJECT, &in), -EINVAL);
    in = (struct input_event){.type = 9};
    KEXPECT_EQ(IOCTL(INPUT_INJECT, &in), -EINVAL);
    current_proc->cred.euid = 1000;
    in = (struct input_event){.type = EV_SYN};
    KEXPECT_EQ(IOCTL(INPUT_INJECT, &in), -EPERM);
    current_proc->cred.euid = 0;
    client_close(f);
}

static void press_later(void *arg)
{
    thread_sleep_ns(50 * NSEC_PER_MSEC);
    input_key(KEY_Q, true);
    input_key(KEY_Q, false);
}
KTEST(input_blocking_read_wakes)
{
    struct input_event e[4];
    struct file *f = client_open();
    KEXPECT(f != NULL);
    f->flags = 0;
    kthread_create("press", press_later, NULL);
    KEXPECT(client_read(f, e, 4) >= 1);
    KEXPECT(is(&e[0], EV_KEY, KEY_Q, 1));
    client_close(f);
    f = NULL;
    host_fail_alloc_after(1);
    KEXPECT(client_open() == NULL);
}
#endif

/* --- PS/2 decoders ------------------------------------------------------------- */
KTEST(ps2_keyboard_sequences)
{
    static const u8 bytes[] = {
        0x1e, 0x9e,                             /* a */
        0xe0, 0x2a, 0xe0, 0x37,                 /* PrintScreen with fake shift */
        0xe0, 0xb7, 0xe0, 0xaa,
        0xe1, 0x1d, 0x45, 0xe1, 0x9d, 0xc5,     /* Pause */
        0xe0, 0x4b, 0xe0, 0xcb,                 /* Left */
        0x54, 0xd4,                             /* Alt+PrintScreen */
        0x55, 0x7f, 0xe0, 0x11,                 /* unknown codes */
    };
    static const struct { u16 code; s32 value; } expected[] = {
        {KEY_A, 1}, {KEY_A, 0}, {KEY_SYSRQ, 1}, {KEY_SYSRQ, 0}, {KEY_PAUSE, 1}, {KEY_PAUSE, 0},
        {KEY_LEFT, 1}, {KEY_LEFT, 0}, {KEY_SYSRQ, 1}, {KEY_SYSRQ, 0},
    };
    struct input_event e[2];
    struct ps2_keyboard kbd = {0};
    struct file *f = client_open();
    KEXPECT(f != NULL);
    for (size_t i = 0; i < sizeof(bytes); i++) ps2_keyboard_byte(&kbd, bytes[i]);
    for (size_t i = 0; i < ARRAY_SIZE(expected); i++) {
        KEXPECT_EQ(client_read(f, e, 2), 2);
        KEXPECT(is(&e[0], EV_KEY, expected[i].code, expected[i].value));
    }
    KEXPECT_EQ(client_read(f, e, 2), 0);
    ps2_keyboard_byte(&kbd, 0x1e);
    ps2_keyboard_byte(&kbd, 0xff);              /* overrun: nothing stays down */
    KEXPECT(!input_key_is_down(KEY_A));
    client_close(f);
}

static unsigned feed(struct ps2_mouse *m, const u8 *bytes, size_t n, struct ps2_mouse_packet *p)
{
    unsigned packets = 0;
    for (size_t i = 0; i < n; i++)
        if (ps2_mouse_byte(m, bytes[i], 1000, p) == PS2_MOUSE_PACKET) packets++;
    return packets;
}
KTEST(ps2_mouse_packets)
{
    struct ps2_mouse_packet p;
    struct ps2_mouse m = {.type = PS2_MOUSE_PLAIN};
    static const u8 plain[] = {0x38 | 1, 0xfe, 0xfd};
    KEXPECT_EQ(feed(&m, plain, 3, &p), 1);
    KEXPECT(p.dx == -2 && p.dy == 3 && p.buttons == PS2_LEFT && p.wheel == 0);
    static const u8 overflow[] = {0x48, 0xff, 0x10};
    KEXPECT_EQ(feed(&m, overflow, 3, &p), 1);
    KEXPECT(p.dx == 0 && p.dy == 0);

    m = (struct ps2_mouse){.type = PS2_MOUSE_WHEEL};
    static const u8 wheel[] = {0x08, 1, 1, 0xff, 0x0c, 0, 0, 1};
    KEXPECT_EQ(feed(&m, wheel, 4, &p), 1);
    KEXPECT(p.wheel == 1 && p.dx == 1 && p.dy == -1);
    KEXPECT_EQ(feed(&m, wheel + 4, 4, &p), 1);
    KEXPECT(p.wheel == -1 && p.buttons == PS2_MIDDLE);

    m = (struct ps2_mouse){.type = PS2_MOUSE_5BUTTON};
    static const u8 side[] = {0x08, 0, 0, 0x1f, 0x08, 0, 0, 0x21};
    KEXPECT_EQ(feed(&m, side, 4, &p), 1);
    KEXPECT(p.wheel == 1 && p.buttons == PS2_SIDE);
    KEXPECT_EQ(feed(&m, side + 4, 4, &p), 1);
    KEXPECT(p.wheel == -1 && p.buttons == PS2_EXTRA);
}
KTEST(ps2_mouse_resynchronises)
{
    struct ps2_mouse_packet p = {0};
    struct ps2_mouse m = {.type = PS2_MOUSE_WHEEL};
    static const u8 packet[] = {0x08, 3, 4, 0};
    KEXPECT_EQ(feed(&m, packet + 1, 3, &p), 0); /* the first byte was lost */
    unsigned good = 0;
    for (int i = 0; i < 6; i++) good += feed(&m, packet, 4, &p);
    KEXPECT(good >= 5);
    KEXPECT(p.dx == 3 && p.dy == -4 && p.buttons == 0);
    KEXPECT(m.resyncs >= 3);
    /* A half packet followed by silence is abandoned. */
    KEXPECT_EQ(feed(&m, packet, 2, &p), 0);
    KEXPECT_EQ(ps2_mouse_byte(&m, 0x09, NSEC_PER_SEC, &p), PS2_MOUSE_MORE);
    KEXPECT_EQ(m.count, 1);
    m.count = 0;
    KEXPECT_EQ(ps2_mouse_byte(&m, 0xaa, NSEC_PER_SEC, &p), PS2_MOUSE_MORE);
    KEXPECT_EQ(ps2_mouse_byte(&m, 0x00, NSEC_PER_SEC, &p), PS2_MOUSE_REPLUGGED);
}
