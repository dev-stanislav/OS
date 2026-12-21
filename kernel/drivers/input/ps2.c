/* Decoders for the PS/2 keyboard and mouse byte streams. */
#include "ps2.h"

#include <kernel/dev.h>
#include <kernel/time.h>

#include "input_core.h"

/* Extended (0xe0-prefixed) codes that differ from the plain numbering. */
static u16 extended_key(u8 code)
{
    switch (code) {
    case 0x1c: return KEY_KPENTER;
    case 0x1d: return KEY_RIGHTCTRL;
    case 0x20: return KEY_MUTE;
    case 0x2e: return KEY_VOLUMEDOWN;
    case 0x30: return KEY_VOLUMEUP;
    case 0x35: return KEY_KPSLASH;
    case 0x37: return KEY_SYSRQ;
    case 0x38: return KEY_RIGHTALT;
    case 0x46: return KEY_PAUSE;        /* Ctrl+Pause sends "Break" */
    case 0x47: return KEY_HOME;
    case 0x48: return KEY_UP;
    case 0x49: return KEY_PAGEUP;
    case 0x4b: return KEY_LEFT;
    case 0x4d: return KEY_RIGHT;
    case 0x4f: return KEY_END;
    case 0x50: return KEY_DOWN;
    case 0x51: return KEY_PAGEDOWN;
    case 0x52: return KEY_INSERT;
    case 0x53: return KEY_DELETE;
    case 0x5b: return KEY_LEFTMETA;
    case 0x5c: return KEY_RIGHTMETA;
    case 0x5d: return KEY_MENU;
    case 0x5e: return KEY_POWER;
    }
    return 0;                           /* fake shifts (2a, 36), unknown keys */
}

void ps2_keyboard_byte(struct ps2_keyboard *kbd, u8 byte)
{
    if (kbd->skip) {
        /* Pause is e1 1d 45 e1 9d c5, sent at once and never released. */
        if (--kbd->skip) return;
        input_key(KEY_PAUSE, true);
        input_sync();
        input_key(KEY_PAUSE, false);
        input_sync();
        return;
    }
    if (byte == 0xe1) {
        kbd->skip = 5;
        kbd->prefix = 0;
        return;
    }
    if (byte == 0xe0) {
        kbd->prefix = byte;
        return;
    }
    bool extended = kbd->prefix != 0;
    kbd->prefix = 0;
    if (byte == 0x00 || byte == 0xff) {
        input_release_all();            /* the keyboard dropped events */
        return;
    }
    u8 code = byte & 0x7f;
    u16 key = 0;
    if (extended) key = extended_key(code);
    else if (code == 0x54) key = KEY_SYSRQ;             /* Alt+PrintScreen */
    else if (code <= KEY_KPDOT || (code >= KEY_102ND && code <= KEY_F12)) key = code;
    if (!key) return;
    input_key(key, !(byte & 0x80));
    input_sync();
}

static bool plausible(const struct ps2_mouse *m)
{
    if (m->count >= 1 && !(m->data[0] & 0x08)) return false;
    if (m->count < 4) return true;
    if (m->type == PS2_MOUSE_5BUTTON) return (m->data[3] & 0xc0) == 0;
    return (s8)m->data[3] >= -8 && (s8)m->data[3] <= 7;
}

enum ps2_mouse_result ps2_mouse_byte(struct ps2_mouse *m, u8 byte, u64 now,
                                     struct ps2_mouse_packet *out)
{
    /* The bytes of a packet arrive about a millisecond apart. */
    if (m->count && now - m->last_ns > 250 * NSEC_PER_MSEC) m->count = 0;
    m->last_ns = now;
    m->data[m->count++] = byte;
    if (m->count == 2 && m->data[0] == 0xaa && m->data[1] == 0x00) {
        m->count = 0;
        return PS2_MOUSE_REPLUGGED;
    }
    /* After a lost byte, slide until the bytes look like a packet again. */
    while (m->count && !plausible(m)) {
        m->count--;
        for (u8 i = 0; i < m->count; i++) m->data[i] = m->data[i + 1];
        m->resyncs++;
    }
    if (m->count < (m->type == PS2_MOUSE_PLAIN ? 3 : 4)) return PS2_MOUSE_MORE;
    m->count = 0;

    const u8 *d = m->data;
    *out = (struct ps2_mouse_packet){.buttons = d[0] & 7};
    if (!(d[0] & 0xc0)) {               /* counters did not overflow */
        out->dx = (s32)d[1] - ((d[0] & 0x10) ? 256 : 0);
        out->dy = -((s32)d[2] - ((d[0] & 0x20) ? 256 : 0));
    }
    if (m->type == PS2_MOUSE_WHEEL) {
        out->wheel = -(s32)(s8)d[3];
    } else if (m->type == PS2_MOUSE_5BUTTON) {
        s32 z = d[3] & 15;
        out->wheel = -(z >= 8 ? z - 16 : z);
        out->buttons |= (d[3] >> 1) & 0x18;
    }
    return PS2_MOUSE_PACKET;
}

void ps2_report_buttons(u8 before, u8 after)
{
    static const u16 codes[] = {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA};
    for (unsigned i = 0; i < ARRAY_SIZE(codes); i++)
        if ((before ^ after) & BIT(i)) input_key(codes[i], after & BIT(i));
}
