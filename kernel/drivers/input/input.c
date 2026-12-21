/* Input core: merges every keyboard, mouse and tablet into /dev/input.
 *
 * Drivers report raw transitions.  The core keeps the state of every key, so
 * it can drop duplicates, generate auto-repeat, and guarantee that a client
 * that saw a key go down always sees it go up again - even if its queue
 * overflowed or another client grabbed the devices in between.  For that each
 * client carries `seen`: the key state after all events in its queue. */
#define LOG_CHANNEL "input"
#include "input_core.h"

#include <kernel/dev.h>
#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/process.h>
#include <kernel/string.h>
#include <kernel/time.h>
#include <kernel/vfs.h>
#include <kernel/vm.h>

#define QUEUE_SIZE 256                  /* a power of two */
#define KEY_BITS 512                    /* key codes and BTN_* */

struct keymap_bits {
    u32 word[KEY_BITS / 32];
};
static inline bool bit_get(const struct keymap_bits *m, u16 code)
{
    return m->word[code / 32] >> (code % 32) & 1;
}
static inline void bit_set(struct keymap_bits *m, u16 code, bool on)
{
    if (on) m->word[code / 32] |= BIT(code % 32);
    else m->word[code / 32] &= ~BIT(code % 32);
}

struct client {
    struct list_node node;
    struct waitq wait;
    struct input_event queue[QUEUE_SIZE];
    u32 head, tail;                     /* free running; tail = next to read */
    struct keymap_bits seen;
    bool overflow;
};

static struct spinlock lock = SPINLOCK_INIT;    /* everything below */
static list_t clients = LIST_INIT(clients);
static struct client *grab;
static struct keymap_bits down;
static struct keymap_bits console_seen;
static void (*console_handler)(u16 code, s32 value);
static void (*led_hooks[4])(u32 leds);
static u32 leds, caps;
static bool packet_open;                /* something happened since EV_SYN */

static struct input_repeat repeat = {.delay_ms = 400, .period_ms = 33};
static void repeat_fire(struct ktimer *timer);
static struct ktimer repeat_timer = {.node = LIST_INIT(repeat_timer.node), .fn = repeat_fire};
static u16 repeat_code;                 /* 0 = nothing repeats */

/* --- Client queues (called with the lock held) ----------------------------- */
static bool push(struct client *c, u64 now, u16 type, u16 code, s32 value)
{
    u32 used = c->head - c->tail;
    if (used == QUEUE_SIZE) {
        /* Motion of an unresponsive client accumulates in its last event. */
        struct input_event *last = &c->queue[(c->head - 1) % QUEUE_SIZE];
        if (type == EV_REL && last->type == EV_REL && last->code == code) last->value += value;
        else if (type == EV_ABS && last->type == EV_ABS && last->code == code) last->value = value;
        else c->overflow = true;
        return false;
    }
    c->queue[c->head++ % QUEUE_SIZE] =
        (struct input_event){.time_ns = now, .type = type, .code = code, .value = value};
    return true;
}
static void push_key(struct client *c, u64 now, u16 code, s32 value)
{
    /* A release or repeat only makes sense after a press this client saw. */
    if (value != 1 && !bit_get(&c->seen, code)) return;
    if (push(c, now, EV_KEY, code, value) && value != 2) bit_set(&c->seen, code, value);
}
/* Make `seen` equal to `target`; keys that do not fit stay different and are
 * retried after the client has read more. */
static void resync(struct client *c, const struct keymap_bits *target, u64 now)
{
    bool any = false;
    c->overflow = false;
    for (u16 w = 0; w < KEY_BITS / 32; w++) {
        u32 diff = c->seen.word[w] ^ target->word[w];
        for (; diff; diff &= diff - 1) {
            u16 code = (u16)(w * 32 + (unsigned)__builtin_ctz(diff));
            bool value = bit_get(target, code);
            if (!push(c, now, EV_KEY, code, value)) return;
            bit_set(&c->seen, code, value);
            any = true;
        }
    }
    if (any) push(c, now, EV_SYN, 0, 0);
}
static void console_key(u16 code, s32 value)
{
    if (!console_handler || code > KEY_CODE_MAX) return;
    if (value != 1 && !bit_get(&console_seen, code)) return;
    if (value != 2) bit_set(&console_seen, code, value);
    console_handler(code, value);
}

static void deliver(u64 now, u16 type, u16 code, s32 value)
{
    struct client *c;
    if (type == EV_SYN && !packet_open) return;
    packet_open = type != EV_SYN;
    list_for_each(c, &clients, node) {
        if (grab && c != grab) continue;
        if (type == EV_KEY) push_key(c, now, code, value);
        else push(c, now, type, code, value);
        /* Readers care about whole packets; keys may arrive without SYN. */
        if (type != EV_REL && type != EV_ABS) waitq_wake_all(&c->wait);
    }
    if (type == EV_KEY && !grab) console_key(code, value);
}

/* --- Events from drivers ---------------------------------------------------- */
static bool can_repeat(u16 code)
{
    switch (code) {
    case KEY_LEFTCTRL: case KEY_RIGHTCTRL: case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT:
    case KEY_LEFTALT: case KEY_RIGHTALT: case KEY_LEFTMETA: case KEY_RIGHTMETA:
    case KEY_CAPSLOCK: case KEY_NUMLOCK: case KEY_SCROLLLOCK: case KEY_SYSRQ:
    case KEY_PAUSE: case KEY_POWER: case KEY_MUTE: case KEY_ESC:
        return false;
    }
    return code <= KEY_CODE_MAX;
}
static void repeat_fire(struct ktimer *timer)
{
    irqflags_t flags = spin_lock(&lock);
    if (repeat_code && bit_get(&down, repeat_code) && repeat.period_ms) {
        u64 now = ktime_ns();
        deliver(now, EV_KEY, repeat_code, 2);
        deliver(now, EV_SYN, 0, 0);
        ktimer_start(timer, now + repeat.period_ms * NSEC_PER_MSEC);
    } else {
        repeat_code = 0;
    }
    spin_unlock(&lock, flags);
}

static void key_event(u64 now, u16 code, bool pressed)
{
    /* Typematic repeats of the keyboard itself look like more presses. */
    if (bit_get(&down, code) == pressed) return;
    bit_set(&down, code, pressed);
    deliver(now, EV_KEY, code, pressed);
    if (pressed && can_repeat(code)) {
        repeat_code = code;
        if (repeat.delay_ms) ktimer_start(&repeat_timer, now + repeat.delay_ms * NSEC_PER_MSEC);
    } else if (!pressed && code == repeat_code) {
        repeat_code = 0;
        ktimer_cancel(&repeat_timer);
    }
}

void input_report(u16 type, u16 code, s32 value)
{
    if (type == EV_KEY && (code == 0 || code >= KEY_BITS)) return;
    if ((type == EV_REL && value == 0) || type > EV_DEVICE) return;
    u64 now = ktime_ns();
    irqflags_t flags = spin_lock(&lock);
    if (type == EV_KEY) {
        if (value != 2) key_event(now, code, value != 0);
    } else {
        if (type == EV_ABS) value = CLAMP(value, 0, 65535);
        deliver(now, type, code, value);
    }
    spin_unlock(&lock, flags);
    if (type != EV_SYN) {
        struct { u32 time, event; } sample = {(u32)now, (u32)type << 28 ^ (u32)code << 16 ^ (u32)value};
        random_add_entropy(&sample, sizeof(sample), 1);
    }
}

void input_release_all(void)
{
    u64 now = ktime_ns();
    irqflags_t flags = spin_lock(&lock);
    for (u16 code = 1; code < KEY_BITS; code++) key_event(now, code, false);
    deliver(now, EV_SYN, 0, 0);
    spin_unlock(&lock, flags);
}
bool input_key_is_down(u16 code)
{
    return code < KEY_BITS && bit_get(&down, code);
}
void input_add_caps(u32 bits) { caps |= bits; }

void input_set_led_hook(void (*hook)(u32 leds))
{
    for (unsigned i = 0; i < ARRAY_SIZE(led_hooks); i++) {
        if (led_hooks[i] == hook) return;
        if (led_hooks[i]) continue;
        led_hooks[i] = hook;
        hook(leds);
        return;
    }
    kwarn("too many LED hooks");
}
void input_set_leds(u32 bits)
{
    bits &= INPUT_LED_SCROLL | INPUT_LED_NUM | INPUT_LED_CAPS;
    leds = bits;
    for (unsigned i = 0; i < ARRAY_SIZE(led_hooks) && led_hooks[i]; i++) led_hooks[i](bits);
}
u32 input_get_leds(void) { return leds; }

void input_set_console_handler(void (*fn)(u16 code, s32 value))
{
    irqflags_t flags = spin_lock(&lock);
    console_handler = fn;
    spin_unlock(&lock, flags);
}

/* --- /dev/input --------------------------------------------------------------- */
static int input_open(struct vnode *vn, struct file *f)
{
    struct client *c = kzalloc(sizeof(*c));
    if (!c) return -ENOMEM;
    waitq_init(&c->wait);
    irqflags_t flags = spin_lock(&lock);
    list_push_back(&clients, &c->node);
    spin_unlock(&lock, flags);
    f->priv = c;
    return 0;
}
static void input_release(struct file *f)
{
    struct client *c = f->priv;
    irqflags_t flags = spin_lock(&lock);
    if (grab == c) grab = NULL;
    list_remove(&c->node);
    spin_unlock(&lock, flags);
    kfree(c);
}

static ssize_t input_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    struct client *c = f->priv;
    struct input_event *out = buf;
    size_t room = n / sizeof(*out), count = 0;
    if (!room) return -EINVAL;
    if (c->head == c->tail) {
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        int error = wait_event_interruptible(&c->wait, c->head != c->tail);
        if (error) return error;
    }
    irqflags_t flags = spin_lock(&lock);
    while (count < room && c->head != c->tail) out[count++] = c->queue[c->tail++ % QUEUE_SIZE];
    if (c->overflow) {
        static const struct keymap_bits none;
        resync(c, grab && grab != c ? &none : &down, ktime_ns());
    }
    spin_unlock(&lock, flags);
    return (ssize_t)(count * sizeof(*out));
}
static u32 input_poll(struct file *f, struct poll_table *pt)
{
    struct client *c = f->priv;
    poll_wait(f, &c->wait, pt);
    return c->head != c->tail ? POLLIN : 0;
}

static int set_grab(struct client *c, bool on)
{
    static const struct keymap_bits none;
    int error = 0;
    irqflags_t flags = spin_lock(&lock);
    if (grab && grab != c) {
        error = on ? -EBUSY : 0;
    } else if (!on) {
        grab = NULL;
    } else if (!grab) {
        grab = c;
        /* The others will not see the releases of keys that are down now. */
        struct client *other;
        u64 now = ktime_ns();
        list_for_each(other, &clients, node) {
            if (other == c) continue;
            resync(other, &none, now);
            waitq_wake_all(&other->wait);
        }
        for (u16 code = 1; code <= KEY_CODE_MAX; code++) console_key(code, 0);
    }
    spin_unlock(&lock, flags);
    return error;
}
static int set_repeat(const struct input_repeat *r)
{
    /* A zero delay switches auto-repeat off. */
    if (r->delay_ms && (r->delay_ms < 50 || r->delay_ms > 10000)) return -EINVAL;
    if (r->delay_ms && (r->period_ms < 5 || r->period_ms > 10000)) return -EINVAL;
    irqflags_t flags = spin_lock(&lock);
    repeat = *r;
    if (!r->delay_ms) {
        repeat_code = 0;
        ktimer_cancel(&repeat_timer);
    }
    spin_unlock(&lock, flags);
    return 0;
}
static int inject(const struct input_event *e)
{
    if (!capable()) return -EPERM;
    switch (e->type) {
    case EV_SYN: break;
    case EV_KEY:
        if (e->code == 0 || e->code >= KEY_BITS || e->value < 0 || e->value > 1) return -EINVAL;
        break;
    case EV_REL:
        if (e->code != REL_X && e->code != REL_Y && e->code != REL_WHEEL && e->code != REL_HWHEEL)
            return -EINVAL;
        if (e->value < -32768 || e->value > 32767) return -EINVAL;
        break;
    case EV_ABS:
        if (e->code > ABS_Y || e->value < 0 || e->value > 65535) return -EINVAL;
        break;
    default: return -EINVAL;
    }
    input_report(e->type, e->code, e->value);
    return 0;
}
static long input_ioctl(struct file *f, u32 cmd, uintptr_t arg)
{
    struct client *c = f->priv;
    switch (cmd) {
    case INPUT_GRAB: return set_grab(c, arg != 0);
    case INPUT_SETLEDS:
        if (arg & ~(uintptr_t)(INPUT_LED_SCROLL | INPUT_LED_NUM | INPUT_LED_CAPS)) return -EINVAL;
        input_set_leds((u32)arg);
        return 0;
    case INPUT_SETREPEAT: {
        struct input_repeat r;
        if (copy_from_user(&r, (const void __user *)arg, sizeof(r))) return -EFAULT;
        return set_repeat(&r);
    }
    case INPUT_GETCAPS: return put_user(caps, (u32 __user *)arg);
    case INPUT_INJECT: {
        struct input_event e;
        if (copy_from_user(&e, (const void __user *)arg, sizeof(e))) return -EFAULT;
        return inject(&e);
    }
    }
    return -ENOTTY;
}

const struct file_ops input_fops = {
    .open = input_open,
    .release = input_release,
    .read = input_read,
    .poll = input_poll,
    .ioctl = input_ioctl,
    .nonseekable = true,
};

static int input_init(void)
{
    return devfs_register("input", 0660, &input_fops, NULL);
}
/* Before the drivers, which may report as soon as they are probed. */
INITCALL_BUS(input_init);
