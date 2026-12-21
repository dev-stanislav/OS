#include <kernel/ktest.h>
#include <kernel/string.h>
#include <minios/input.h>

#include "keymap.h"

/* Types the key and returns its bytes as a string. */
static const char *tap(struct keymap_state *ks, u16 code)
{
    static char text[KEYMAP_MAX + 1];
    char ignored[KEYMAP_MAX];
    int n = keymap_translate(ks, code, 1, text);
    text[n] = 0;
    if (keymap_translate(ks, code, 0, ignored)) return "bytes on release";
    return text;
}
static void hold(struct keymap_state *ks, u16 code, bool down)
{
    char ignored[KEYMAP_MAX];
    keymap_translate(ks, code, down, ignored);
}
#define IS(code, text) KEXPECT(!strcmp(tap(&ks, code), text))

KTEST(keymap_us_layout)
{
    struct keymap_state ks = {0};
    IS(KEY_A, "a");
    IS(KEY_1, "1");
    IS(KEY_ENTER, "\r");
    IS(KEY_BACKSPACE, "\x7f");
    IS(KEY_BACKSLASH, "\\");
    IS(KEY_GRAVE, "`");
    hold(&ks, KEY_LEFTSHIFT, true);
    IS(KEY_A, "A");
    IS(KEY_2, "@");
    IS(KEY_SLASH, "?");
    IS(KEY_TAB, "\033[Z");
    hold(&ks, KEY_LEFTSHIFT, false);
    IS(KEY_CAPSLOCK, "");
    KEXPECT_EQ(keymap_leds(&ks), INPUT_LED_CAPS);
    IS(KEY_A, "A");
    IS(KEY_1, "1");                     /* Caps Lock affects letters only */
    IS(KEY_LEFTBRACE, "[");
    hold(&ks, KEY_RIGHTSHIFT, true);
    IS(KEY_A, "a");
    hold(&ks, KEY_RIGHTSHIFT, false);
}
KTEST(keymap_control_and_alt)
{
    struct keymap_state ks = {0};
    char out[KEYMAP_MAX];
    hold(&ks, KEY_LEFTCTRL, true);
    IS(KEY_C, "\x03");
    IS(KEY_LEFTBRACE, "\033");
    IS(KEY_BACKSLASH, "\x1c");
    IS(KEY_1, "");
    KEXPECT(keymap_translate(&ks, KEY_SPACE, 1, out) == 1 && out[0] == 0);
    IS(KEY_RIGHT, "\033[1;5C");
    ks.ukrainian = true;
    IS(KEY_C, "\x03");                  /* the same in every layout */
    ks.ukrainian = false;
    hold(&ks, KEY_LEFTCTRL, false);
    hold(&ks, KEY_LEFTALT, true);
    IS(KEY_B, "\033b");
    IS(KEY_F5, "\033[15;3~");
    hold(&ks, KEY_LEFTALT, false);
}
KTEST(keymap_function_and_keypad)
{
    struct keymap_state ks = {0};
    IS(KEY_UP, "\033[A");
    ks.app_cursor = true;
    IS(KEY_UP, "\033OA");
    IS(KEY_HOME, "\033OH");
    ks.app_cursor = false;
    IS(KEY_F1, "\033OP");
    IS(KEY_F10, "\033[21~");
    IS(KEY_F12, "\033[24~");
    IS(KEY_DELETE, "\033[3~");
    IS(KEY_KP8, "\033[A");
    IS(KEY_KPDOT, "\033[3~");
    IS(KEY_KPMINUS, "-");
    IS(KEY_KP5, "5");
    IS(KEY_NUMLOCK, "");
    IS(KEY_KP8, "8");
    IS(KEY_KPDOT, ".");
    IS(KEY_MENU, "");
    IS(KEY_LEFTMETA, "");
    IS(0, "");
    IS(255, "");
}
KTEST(keymap_ukrainian_toggle)
{
    struct keymap_state ks = {0};
    hold(&ks, KEY_LEFTALT, true);
    hold(&ks, KEY_LEFTSHIFT, true);
    hold(&ks, KEY_LEFTSHIFT, false);
    hold(&ks, KEY_LEFTALT, false);
    KEXPECT(ks.ukrainian);
    IS(KEY_S, "і");
    IS(KEY_RIGHTBRACE, "ї");
    IS(KEY_APOSTROPHE, "є");
    IS(KEY_BACKSLASH, "ґ");
    IS(KEY_GRAVE, "'");
    IS(KEY_SLASH, ".");
    hold(&ks, KEY_LEFTSHIFT, true);
    IS(KEY_S, "І");
    IS(KEY_3, "№");
    hold(&ks, KEY_LEFTSHIFT, false);
    IS(KEY_CAPSLOCK, "");
    IS(KEY_COMMA, "Б");
    IS(KEY_CAPSLOCK, "");
    /* A shortcut that happens to use both modifiers does not toggle. */
    hold(&ks, KEY_LEFTSHIFT, true);
    hold(&ks, KEY_LEFTALT, true);
    tap(&ks, KEY_X);
    hold(&ks, KEY_LEFTSHIFT, false);
    hold(&ks, KEY_LEFTALT, false);
    KEXPECT(ks.ukrainian);
    hold(&ks, KEY_LEFTSHIFT, true);
    hold(&ks, KEY_LEFTALT, true);
    hold(&ks, KEY_LEFTALT, false);
    hold(&ks, KEY_LEFTSHIFT, false);
    KEXPECT(!ks.ukrainian);
}
