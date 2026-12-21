/* HID report descriptors and reports.  Both come from the device: every
 * offset is bounded when the descriptor is parsed and again when a (possibly
 * shorter) report is read. */
#include "hid_report.h"

#include <kernel/dev.h>
#include <kernel/mm.h>
#include <kernel/string.h>

#define PAGE_DESKTOP 0x01u
#define PAGE_KEYS 0x07u
#define PAGE_LED 0x08u
#define PAGE_BUTTON 0x09u
#define PAGE_CONSUMER 0x0cu
#define PAGE_DIGITIZER 0x0du
#define USAGE(page, id) ((page) << 16 | (id))

/* --- Usages -> key codes --------------------------------------------------------- */
static const u8 key_table[] = {
    0, 0, 0, 0,
    KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M,
    KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
    KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0,
    KEY_ENTER, KEY_ESC, KEY_BACKSPACE, KEY_TAB, KEY_SPACE, KEY_MINUS, KEY_EQUAL, KEY_LEFTBRACE,
    KEY_RIGHTBRACE, KEY_BACKSLASH, KEY_BACKSLASH, KEY_SEMICOLON, KEY_APOSTROPHE, KEY_GRAVE,
    KEY_COMMA, KEY_DOT, KEY_SLASH, KEY_CAPSLOCK,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11,
    KEY_F12,
    KEY_SYSRQ, KEY_SCROLLLOCK, KEY_PAUSE, KEY_INSERT, KEY_HOME, KEY_PAGEUP, KEY_DELETE, KEY_END,
    KEY_PAGEDOWN, KEY_RIGHT, KEY_LEFT, KEY_DOWN, KEY_UP, KEY_NUMLOCK,
    KEY_KPSLASH, KEY_KPASTERISK, KEY_KPMINUS, KEY_KPPLUS, KEY_KPENTER, KEY_KP1, KEY_KP2, KEY_KP3,
    KEY_KP4, KEY_KP5, KEY_KP6, KEY_KP7, KEY_KP8, KEY_KP9, KEY_KP0, KEY_KPDOT, KEY_102ND, KEY_MENU,
    KEY_POWER,
};
_Static_assert(sizeof(key_table) == 0x67, "one entry per usage up to Keyboard Power");

u16 hid_usage_code(u32 usage)
{
    static const u8 modifiers[] = {KEY_LEFTCTRL, KEY_LEFTSHIFT, KEY_LEFTALT, KEY_LEFTMETA,
                                   KEY_RIGHTCTRL, KEY_RIGHTSHIFT, KEY_RIGHTALT, KEY_RIGHTMETA};
    u32 id = usage & 0xffff;
    switch (usage >> 16) {
    case PAGE_KEYS:
        if (id < sizeof(key_table)) return key_table[id];
        if (id >= 0xe0 && id <= 0xe7) return modifiers[id - 0xe0];
        return id == 0x7f ? KEY_MUTE : id == 0x80 ? KEY_VOLUMEUP : id == 0x81 ? KEY_VOLUMEDOWN : 0;
    case PAGE_BUTTON:                   /* left, right, middle, side, extra */
        return id >= 1 && id <= 5 ? (u16)(BTN_LEFT + id - 1) : 0;
    case PAGE_CONSUMER:
        return id == 0xe2 ? KEY_MUTE : id == 0xe9 ? KEY_VOLUMEUP : id == 0xea ? KEY_VOLUMEDOWN
             : id == 0x30 ? KEY_POWER : 0;
    case PAGE_DESKTOP: return id == 0x81 ? KEY_POWER : 0;       /* system power down */
    case PAGE_DIGITIZER:                /* the tip of the pen, the button at its side */
        return id == 0x42 ? BTN_LEFT : id == 0x44 ? BTN_RIGHT : 0;
    }
    return 0;
}

/* --- Descriptor parser ----------------------------------------------------------- */
#define ITEM_VARIABLE 0x02              /* flags of Input and Output */
#define ITEM_CONSTANT 0x01
#define ITEM_RELATIVE 0x04
#define MAX_BITS (HID_MAX_REPORT_BYTES * 8)

struct globals {
    u32 page;
    s32 min;
    u32 max_raw;                        /* sign depends on min */
    u8 max_size;                        /* in bytes, never 0 */
    u32 size, count;
    u8 report_id;
};
struct parser {
    struct hid_map *map;
    struct globals g, stack[4];
    unsigned stacked;
    /* Local items: usages with the page in the upper half, 0 there = current */
    u32 usage[HID_MAX_USAGES];
    unsigned usages;
    u32 range_first, range_last;
    bool have_first, have_last;
    unsigned depth, app_depth;
    u32 app;                            /* usage of the application collection */
    u32 in_bits[256], out_bits[256];    /* used so far, per report ID */
};

static s32 sign_extend(u32 value, unsigned bits)
{
    if (bits >= 32) return (s32)value;
    u32 sign = 1u << (bits - 1);
    value &= (1u << bits) - 1;
    return (s32)((value ^ sign) - sign);
}
static u32 full_usage(const struct parser *p, u32 usage)
{
    return usage >> 16 ? usage : p->g.page << 16 | usage;
}
/* The usage of element i of a field; the last one covers all that follow. */
static u32 element_usage(const struct parser *p, u32 i)
{
    if (p->usages) return full_usage(p, p->usage[MIN(i, p->usages - 1)]);
    if (!p->have_first) return 0;
    u32 first = full_usage(p, p->range_first), last = full_usage(p, p->range_last);
    return last < first ? first : MIN(first + i, last);
}

static bool is_pointer(u32 app)
{
    return app == USAGE(PAGE_DESKTOP, 0x01) || app == USAGE(PAGE_DESKTOP, 0x02) ||
           app == USAGE(PAGE_DIGITIZER, 0x01) || app == USAGE(PAGE_DIGITIZER, 0x02) ||
           app == USAGE(PAGE_DIGITIZER, 0x04);
}
/* What a variable means here; type 0 = nothing.  Joysticks and the like also
 * have axes and buttons, but those do not move the pointer. */
static void classify(const struct parser *p, u32 usage, bool relative, u8 *type, u16 *code)
{
    bool pointer = is_pointer(p->app);
    *type = EV_KEY;
    *code = 0;
    switch (usage) {
    case USAGE(PAGE_DESKTOP, 0x30):
    case USAGE(PAGE_DESKTOP, 0x31):
        *type = !pointer ? 0 : relative ? EV_REL : EV_ABS;
        *code = usage == USAGE(PAGE_DESKTOP, 0x30) ? (relative ? REL_X : ABS_X)
                                                   : (relative ? REL_Y : ABS_Y);
        return;
    case USAGE(PAGE_DESKTOP, 0x38):
    case USAGE(PAGE_CONSUMER, 0x238):   /* "AC pan": a wheel that tilts */
        *type = pointer && relative ? EV_REL : 0;
        *code = usage == USAGE(PAGE_DESKTOP, 0x38) ? REL_WHEEL : REL_HWHEEL;
        return;
    }
    u32 page = usage >> 16;
    if ((page != PAGE_BUTTON && page != PAGE_DIGITIZER) || pointer) *code = hid_usage_code(usage);
    if (!*code) *type = 0;
}

static struct hid_state *state_for(struct hid_map *map, u8 report_id, bool create)
{
    for (unsigned i = 0; i < map->state_count; i++)
        if (map->state[i].report_id == report_id) return &map->state[i];
    if (!create || map->state_count >= HID_MAX_STATES) return NULL;
    struct hid_state *s = &map->state[map->state_count++];
    s->report_id = report_id;
    return s;
}
static bool have_control(const struct hid_map *map, u8 report_id, u8 type, u16 code)
{
    for (unsigned i = 0; i < map->control_count; i++) {
        const struct hid_control *c = &map->control[i];
        if (c->report_id == report_id && c->type == type && c->code == code) return true;
    }
    return false;
}

static void add_input(struct parser *p, u32 flags, u32 offset)
{
    struct hid_map *map = p->map;
    const struct globals *g = &p->g;
    s32 max = g->min < 0 ? sign_extend(g->max_raw, g->max_size * 8u)
                         : (s32)MIN(g->max_raw, 0x7fffffffu);
    if ((flags & ITEM_CONSTANT) || !g->size || g->size > 32 || max <= g->min) return;
    if (!(flags & ITEM_VARIABLE)) {
        u32 first = element_usage(p, 0);
        u32 page = first >> 16;
        if (map->array_count >= HID_MAX_ARRAYS ||
            (page != PAGE_KEYS && page != PAGE_CONSUMER && page != PAGE_DESKTOP &&
             !(page == PAGE_BUTTON && is_pointer(p->app))) ||
            !state_for(map, g->report_id, true))
            return;
        struct hid_array *a = &map->array[map->array_count];
        *a = (struct hid_array){.report_id = g->report_id, .bits = (u8)g->size,
                                .count = (u16)g->count, .offset = offset, .min = g->min, .max = max,
                                .usage_first = first, .usage_last = full_usage(p, p->range_last)};
        if (p->usages) {
            if (p->usages > HID_MAX_USAGES - map->usage_count) return;
            a->list = (u16)map->usage_count;
            a->list_count = (u16)p->usages;
            for (unsigned i = 0; i < p->usages; i++)
                map->usages[map->usage_count++] = full_usage(p, p->usage[i]);
        }
        map->array_count++;
        return;
    }
    for (u32 i = 0; i < g->count && map->control_count < HID_MAX_CONTROLS; i++) {
        struct hid_control c = {.report_id = g->report_id, .bits = (u8)g->size, .min = g->min,
                                .max = max, .offset = offset + i * g->size};
        classify(p, element_usage(p, i), flags & ITEM_RELATIVE, &c.type, &c.code);
        /* A second X in the same report is another finger: one pointer is enough. */
        if (!c.type) continue;
        if (c.type != EV_KEY && have_control(map, c.report_id, c.type, c.code)) continue;
        if (c.type == EV_KEY && !state_for(map, c.report_id, true)) continue;
        map->control[map->control_count++] = c;
    }
}
static void add_output(struct parser *p, u32 flags, u32 offset)
{
    struct hid_map *map = p->map;
    if ((flags & (ITEM_CONSTANT | ITEM_VARIABLE)) != ITEM_VARIABLE || p->g.size != 1) return;
    for (u32 i = 0; i < p->g.count; i++) {
        u32 led = element_usage(p, i) - USAGE(PAGE_LED, 1);     /* num, caps, scroll lock */
        if (led > 2) continue;
        if (map->led_bytes && map->led_report != p->g.report_id) return;
        if (map->led_offset[led] >= 0) continue;
        map->led_report = p->g.report_id;
        map->led_bytes = 1;             /* the real length is known at the end */
        map->led_offset[led] = (s32)(offset + i);
    }
}

/* Input, Output and Feature: a field of count * size bits. */
static bool main_item(struct parser *p, u8 tag, u32 flags)
{
    u64 bits = (u64)p->g.size * p->g.count;
    if (tag == 0xb0) return true;       /* features are never used */
    u32 *used = tag == 0x80 ? &p->in_bits[p->g.report_id] : &p->out_bits[p->g.report_id];
    if (bits > MAX_BITS || *used + bits > MAX_BITS) return false;
    if (tag == 0x80) add_input(p, flags, *used);
    else add_output(p, flags, *used);
    *used += (u32)bits;
    return true;
}
static bool item(struct parser *p, u8 tag, u32 value, u8 size)
{
    struct globals *g = &p->g;
    bool main = false;
    switch (tag) {
    case 0x04: g->page = value & 0xffff; break;
    case 0x14: g->min = size ? sign_extend(value, size * 8u) : 0; break;
    case 0x24: g->max_raw = value, g->max_size = size ? size : 1; break;
    case 0x74: g->size = value; break;
    case 0x94: g->count = value; break;
    case 0x84:
        if (value == 0 || value > 255) return false;
        g->report_id = (u8)value;
        p->map->uses_ids = true;
        break;
    case 0xa4:                          /* push */
        if (p->stacked >= ARRAY_SIZE(p->stack)) return false;
        p->stack[p->stacked++] = *g;
        break;
    case 0xb4:                          /* pop */
        if (!p->stacked) return false;
        *g = p->stack[--p->stacked];
        break;
    case 0x08:
        if (p->usages < HID_MAX_USAGES) p->usage[p->usages++] = value;
        break;
    case 0x18: p->range_first = value, p->have_first = true; break;
    case 0x28: p->range_last = value, p->have_last = true; break;
    case 0xa0:                          /* collection */
        p->depth++;
        if (value == 1 && !p->app_depth) {
            p->app = element_usage(p, 0);
            p->app_depth = p->depth;
        }
        main = true;
        break;
    case 0xc0:                          /* end collection */
        if (!p->depth) return false;
        if (p->app_depth == p->depth) p->app = 0, p->app_depth = 0;
        p->depth--;
        main = true;
        break;
    case 0x80: case 0x90: case 0xb0:
        if (!main_item(p, tag, value)) return false;
        main = true;
        break;
    }
    if (main) {                         /* local items end here */
        p->usages = 0;
        p->range_first = p->range_last = 0;
        p->have_first = p->have_last = false;
    }
    return true;
}

static u32 find_caps(const struct hid_map *map)
{
    u32 caps = 0;
    for (unsigned i = 0; i < map->control_count; i++) {
        const struct hid_control *c = &map->control[i];
        if (c->type == EV_KEY && c->code == KEY_SPACE) caps |= INPUT_CAP_KEYBOARD;
        if (c->type == EV_REL && c->code == REL_X) caps |= INPUT_CAP_REL_POINTER;
        if (c->type == EV_ABS && c->code == ABS_X) caps |= INPUT_CAP_ABS_POINTER;
    }
    for (unsigned i = 0; i < map->array_count; i++)
        if (map->array[i].usage_first >> 16 == PAGE_KEYS) caps |= INPUT_CAP_KEYBOARD;
    return caps;
}
int hid_parse(const u8 *d, size_t length, struct hid_map *map)
{
    memset(map, 0, sizeof(*map));
    for (int i = 0; i < 3; i++) map->led_offset[i] = -1;
    struct parser *p = kzalloc(sizeof(*p));
    if (!p) return -ENOMEM;
    p->map = map;
    p->g.max_size = 1;                  /* a maximum of 0 until there is another */
    bool ok = true;
    size_t pos = 0;
    while (ok && pos < length) {
        u8 prefix = d[pos++];
        if (prefix == 0xfe) {           /* long item: nobody defined any */
            if (length - pos < 2) break;
            size_t skip = d[pos] + 2u;
            if (skip > length - pos) break;
            pos += skip;
            continue;
        }
        u8 size = (prefix & 3) == 3 ? 4 : prefix & 3;
        if (size > length - pos) break; /* truncated: keep what came before */
        u32 value = 0;
        for (u8 i = 0; i < size; i++) value |= (u32)d[pos + i] << 8 * i;
        pos += size;
        ok = item(p, prefix & 0xfc, value, size);
    }
    u32 bits = 0;
    for (unsigned i = 0; i < 256; i++) bits = MAX(bits, p->in_bits[i]);
    map->input_bytes = (bits + 7) / 8 + (map->uses_ids ? 1 : 0);
    if (map->led_bytes) map->led_bytes = (p->out_bits[map->led_report] + 7) / 8;
    kfree(p);
    if (!ok) return -EPROTO;
    map->caps = find_caps(map);
    return map->control_count || map->array_count ? 0 : -ENODEV;
}

/* --- Reports --------------------------------------------------------------------- */
/* Bits beyond the end of a short report read as zero. */
static u32 get_bits(const u8 *data, size_t length, u32 offset, unsigned bits)
{
    u64 value = 0;
    for (unsigned i = 0; i < 5 && offset / 8 + i < length; i++)
        value |= (u64)data[offset / 8 + i] << 8 * i;
    value >>= offset % 8;
    return bits >= 32 ? (u32)value : (u32)value & ((1u << bits) - 1);
}
static s32 get_value(const u8 *data, size_t length, u32 offset, unsigned bits, s32 min)
{
    u32 value = get_bits(data, length, offset, bits);
    return min < 0 ? sign_extend(value, bits) : (s32)MIN(value, 0x7fffffffu);
}
static void press(u32 *down, u16 code) { down[code / 32] |= BIT(code % 32); }

/* False when the keyboard says that it cannot tell which keys are down. */
static bool read_array(const struct hid_map *map, const struct hid_array *a, const u8 *data,
                       size_t length, u32 *down)
{
    for (u32 i = 0; i < a->count; i++) {
        s32 value = get_value(data, length, a->offset + i * a->bits, a->bits, a->min);
        if (value < a->min || value > a->max) continue;
        u32 index = (u32)value - (u32)a->min, usage;
        if (a->list_count) {
            if (index >= a->list_count) continue;
            usage = map->usages[a->list + index];
        } else {
            if (a->usage_last < a->usage_first || index > a->usage_last - a->usage_first) continue;
            usage = a->usage_first + index;
        }
        if (usage >= USAGE(PAGE_KEYS, 1) && usage <= USAGE(PAGE_KEYS, 3)) return false;
        u16 code = hid_usage_code(usage);
        if (code) press(down, code);
    }
    return true;
}
/* Releases come before presses, as if the user typed very fast. */
static bool report_changes(struct hid_state *s, const u32 *down)
{
    bool any = false;
    for (int pressed = 0; pressed < 2; pressed++) {
        for (u32 w = 0; w < HID_CODES / 32; w++) {
            u32 diff = (s->down[w] ^ down[w]) & (pressed ? down[w] : s->down[w]);
            for (; diff; diff &= diff - 1, any = true)
                input_key((u16)(w * 32 + (u32)__builtin_ctz(diff)), pressed);
        }
    }
    memcpy(s->down, down, sizeof(s->down));
    return any;
}

void hid_input(struct hid_map *map, const u8 *data, size_t length)
{
    u8 id = 0;
    if (map->uses_ids) {
        if (!length) return;
        id = data[0];
        data++, length--;
    }
    u32 down[HID_CODES / 32] = {0};
    bool any = false, keys_known = true;
    for (unsigned i = 0; i < map->control_count; i++) {
        const struct hid_control *c = &map->control[i];
        if (c->report_id != id) continue;
        s32 value = get_value(data, length, c->offset, c->bits, c->min);
        switch (c->type) {
        case EV_KEY:
            if (value) press(down, c->code);
            break;
        case EV_REL:
            if (value) input_report(EV_REL, c->code, CLAMP(value, -32767, 32767)), any = true;
            break;
        case EV_ABS:
            /* Out of range means "no position", as when the pen is away. */
            if (value < c->min || value > c->max) break;
            input_report(EV_ABS, c->code,
                         (s32)(((s64)value - c->min) * 65535 / ((s64)c->max - c->min)));
            any = true;
            break;
        }
    }
    for (unsigned i = 0; i < map->array_count; i++)
        if (map->array[i].report_id == id)
            keys_known &= read_array(map, &map->array[i], data, length, down);
    struct hid_state *state = state_for(map, id, false);
    if (state && keys_known) any |= report_changes(state, down);
    if (any) input_sync();
}
void hid_release(struct hid_map *map)
{
    static const u32 none[HID_CODES / 32];
    bool any = false;
    for (unsigned i = 0; i < map->state_count; i++) any |= report_changes(&map->state[i], none);
    if (any) input_sync();
}

size_t hid_led_report(const struct hid_map *map, u32 leds, u8 *out, size_t size)
{
    static const u32 bit[3] = {INPUT_LED_NUM, INPUT_LED_CAPS, INPUT_LED_SCROLL};
    size_t head = map->uses_ids ? 1 : 0, total = head + map->led_bytes;
    if (!map->led_bytes || total > size) return 0;
    memset(out, 0, total);
    if (head) out[0] = map->led_report;
    for (int i = 0; i < 3; i++) {
        s32 offset = map->led_offset[i];
        if (offset >= 0 && (leds & bit[i])) out[head + (u32)offset / 8] |= (u8)BIT((u32)offset % 8);
    }
    return total;
}

/* --- Boot protocol --------------------------------------------------------------- */
const u8 hid_boot_keyboard[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, /* desktop, keyboard, application */
    0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, /* modifier keys: eight bits */
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x01, /* a reserved byte */
    0x05, 0x08, 0x19, 0x01, 0x29, 0x03, /* LEDs: three bits, padding */
    0x75, 0x01, 0x95, 0x03, 0x91, 0x02, 0x95, 0x05, 0x91, 0x01,
    0x05, 0x07, 0x19, 0x00, 0x2a, 0xff, 0x00, 0x15, 0x00, 0x26, 0xff, 0x00,
    0x75, 0x08, 0x95, 0x06, 0x81, 0x00, /* the six keys that are down */
    0xc0,
};
const u8 hid_boot_mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, /* desktop, mouse, application */
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x03, 0x81, 0x02, /* three buttons, padding */
    0x95, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7f,
    0x75, 0x08, 0x95, 0x02, 0x81, 0x06, /* relative x, y */
    0xc0,
};
const size_t hid_boot_keyboard_size = sizeof(hid_boot_keyboard);
const size_t hid_boot_mouse_size = sizeof(hid_boot_mouse);
