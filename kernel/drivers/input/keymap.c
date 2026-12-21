#include "keymap.h"

#include <kernel/string.h>
#include <minios/input.h>

/* Code points indexed by key code 0..KEY_102ND. */
static const u16 us[2][KEY_102ND + 1] = {
    {
        [KEY_1] = '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=',
        [KEY_Q] = 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']',
        [KEY_A] = 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
        [KEY_BACKSLASH] = '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/',
        [KEY_SPACE] = ' ', [KEY_102ND] = '<',
    },
    {
        [KEY_1] = '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+',
        [KEY_Q] = 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}',
        [KEY_A] = 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',
        [KEY_BACKSLASH] = '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?',
        [KEY_SPACE] = ' ', [KEY_102ND] = '>',
    },
};
static const u16 ua[2][KEY_102ND + 1] = {
    {
        [KEY_1] = '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=',
        [KEY_Q] = u'й', u'ц', u'у', u'к', u'е', u'н', u'г', u'ш', u'щ', u'з', u'х', u'ї',
        [KEY_A] = u'ф', u'і', u'в', u'а', u'п', u'р', u'о', u'л', u'д', u'ж', u'є', '\'',
        [KEY_BACKSLASH] = u'ґ', u'я', u'ч', u'с', u'м', u'и', u'т', u'ь', u'б', u'ю', '.',
        [KEY_SPACE] = ' ', [KEY_102ND] = '/',
    },
    {
        [KEY_1] = '!', '"', u'№', ';', '%', ':', '?', '*', '(', ')', '_', '+',
        [KEY_Q] = u'Й', u'Ц', u'У', u'К', u'Е', u'Н', u'Г', u'Ш', u'Щ', u'З', u'Х', u'Ї',
        [KEY_A] = u'Ф', u'І', u'В', u'А', u'П', u'Р', u'О', u'Л', u'Д', u'Ж', u'Є', u'ʼ',
        [KEY_BACKSLASH] = u'Ґ', u'Я', u'Ч', u'С', u'М', u'И', u'Т', u'Ь', u'Б', u'Ю', ',',
        [KEY_SPACE] = ' ', [KEY_102ND] = '|',
    },
};

static int utf8(u32 c, char *out)
{
    if (c < 0x80) return out[0] = (char)c, 1;
    if (c < 0x800) return out[0] = (char)(0xc0 | c >> 6), out[1] = (char)(0x80 | (c & 63)), 2;
    out[0] = (char)(0xe0 | c >> 12);
    out[1] = (char)(0x80 | (c >> 6 & 63));
    out[2] = (char)(0x80 | (c & 63));
    return 3;
}
static bool is_letter(u32 c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= 0x400 && c < 0x530);
}

/* xterm modifier parameter: 1 + shift + 2*alt + 4*ctrl. */
static int modifiers(const struct keymap_state *ks)
{
    return 1 + ks->shift + 2 * (ks->alt || ks->altgr) + 4 * ks->ctrl;
}
static int cursor_sequence(const struct keymap_state *ks, char final, char *out)
{
    int mod = modifiers(ks);
    if (mod > 1) return scnprintf(out, KEYMAP_MAX, "\033[1;%d%c", mod, final);
    /* F1-F4 always use SS3; arrows only in application mode. */
    bool ss3 = ks->app_cursor || (final >= 'P' && final <= 'S');
    return scnprintf(out, KEYMAP_MAX, ss3 ? "\033O%c" : "\033[%c", final);
}
static int tilde_sequence(const struct keymap_state *ks, int number, char *out)
{
    int mod = modifiers(ks);
    if (mod > 1) return scnprintf(out, KEYMAP_MAX, "\033[%d;%d~", number, mod);
    return scnprintf(out, KEYMAP_MAX, "\033[%d~", number);
}
static int special_key(const struct keymap_state *ks, u16 code, char *out)
{
    static const u8 f5_to_f12[] = {15, 17, 18, 19, 20, 21};
    switch (code) {
    case KEY_UP: return cursor_sequence(ks, 'A', out);
    case KEY_DOWN: return cursor_sequence(ks, 'B', out);
    case KEY_RIGHT: return cursor_sequence(ks, 'C', out);
    case KEY_LEFT: return cursor_sequence(ks, 'D', out);
    case KEY_HOME: return cursor_sequence(ks, 'H', out);
    case KEY_END: return cursor_sequence(ks, 'F', out);
    case KEY_INSERT: return tilde_sequence(ks, 2, out);
    case KEY_DELETE: return tilde_sequence(ks, 3, out);
    case KEY_PAGEUP: return tilde_sequence(ks, 5, out);
    case KEY_PAGEDOWN: return tilde_sequence(ks, 6, out);
    case KEY_F11: return tilde_sequence(ks, 23, out);
    case KEY_F12: return tilde_sequence(ks, 24, out);
    }
    if (code >= KEY_F1 && code <= KEY_F4) return cursor_sequence(ks, (char)('P' + code - KEY_F1), out);
    if (code >= KEY_F5 && code <= KEY_F10) return tilde_sequence(ks, f5_to_f12[code - KEY_F5], out);
    return 0;
}
/* The keypad without Num Lock (or with Shift) moves the cursor. */
static u16 keypad_navigation(u16 code)
{
    static const u16 keys[] = {
        KEY_HOME, KEY_UP, KEY_PAGEUP, 0, KEY_LEFT, 0, KEY_RIGHT, 0,
        KEY_END, KEY_DOWN, KEY_PAGEDOWN, KEY_INSERT, KEY_DELETE,
    };
    return code >= KEY_KP7 && code <= KEY_KPDOT ? keys[code - KEY_KP7] : 0;
}

static bool modifier_key(struct keymap_state *ks, u16 code, bool down)
{
    switch (code) {
    case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: ks->shift = down; break;
    case KEY_LEFTCTRL: case KEY_RIGHTCTRL: ks->ctrl = down; break;
    case KEY_LEFTALT: ks->alt = down; break;
    case KEY_RIGHTALT: ks->altgr = down; break;
    default: return false;
    }
    if (down) {
        ks->toggle_armed = ks->shift && ks->alt && !ks->ctrl;
    } else if (ks->toggle_armed) {
        /* Only a bare Alt+Shift switches, never a shortcut that uses them. */
        ks->toggle_armed = false;
        ks->ukrainian = !ks->ukrainian;
    }
    return true;
}

int keymap_translate(struct keymap_state *ks, u16 code, s32 value, char out[KEYMAP_MAX])
{
    if (modifier_key(ks, code, value != 0) || value == 0) return 0;
    ks->toggle_armed = false;
    if (code == KEY_CAPSLOCK || code == KEY_NUMLOCK) {
        if (value == 1 && code == KEY_CAPSLOCK) ks->caps = !ks->caps;
        if (value == 1 && code == KEY_NUMLOCK) ks->num = !ks->num;
        return 0;
    }

    static const char keypad[] = "789-456+1230.";
    char prefix = ks->alt ? '\033' : 0;
    u32 c = 0;
    switch (code) {
    case KEY_ESC: c = 033; break;
    case KEY_TAB:
        if (ks->shift) return scnprintf(out, KEYMAP_MAX, "\033[Z");
        c = '\t';
        break;
    case KEY_ENTER: case KEY_KPENTER: c = '\r'; break;
    case KEY_BACKSPACE: c = ks->ctrl ? 0x08 : 0x7f; break;
    case KEY_KPASTERISK: c = '*'; break;
    case KEY_KPSLASH: c = '/'; break;
    default:
        if (code >= KEY_KP7 && code <= KEY_KPDOT) {
            u16 navigation = keypad_navigation(code);
            if (navigation && (!ks->num || ks->shift)) return special_key(ks, navigation, out);
            c = (u8)keypad[code - KEY_KP7];
            break;
        }
        if (code > KEY_102ND) return special_key(ks, code, out);
        /* Control characters come from the Latin letters in every layout. */
        if (ks->ukrainian && !ks->ctrl) {
            c = ua[ks->shift][code];
            if (ks->altgr && code == KEY_U) c = ks->shift ? u'Ґ' : u'ґ';
        } else {
            c = us[ks->shift][code];
        }
        if (!c) return special_key(ks, code, out);
        if (ks->caps && !ks->ctrl && is_letter(c))
            c = ks->ukrainian ? ua[!ks->shift][code] : us[!ks->shift][code];
        if (ks->ctrl) {
            if (c == ' ' || c == '2') c = 0;
            else if (c == '/' || c == '-') c = 0x1f;
            else if (c == '?') c = 0x7f;
            else if (c >= '@' && c < 0x80) c &= 0x1f;
            else return 0;
        }
    }
    int n = 0;
    if (prefix) out[n++] = prefix;
    return n + utf8(c, out + n);
}

u32 keymap_leds(const struct keymap_state *ks)
{
    return (ks->caps ? INPUT_LED_CAPS : 0) | (ks->num ? INPUT_LED_NUM : 0);
}
