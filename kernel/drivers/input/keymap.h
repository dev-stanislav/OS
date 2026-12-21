/* Key events -> bytes for the text console (UTF-8 and xterm sequences). */
#pragma once

#include <kernel/types.h>

struct keymap_state {
    bool shift, ctrl, alt, altgr;
    bool caps, num;             /* lock states */
    bool ukrainian;             /* layout; Alt+Shift toggles it */
    bool toggle_armed;          /* Alt+Shift held, nothing else pressed */
    bool app_cursor;            /* DECCKM: set by the terminal emulator */
};
enum { KEYMAP_MAX = 8 };
/* value: 0 up, 1 down, 2 repeat.  Returns the bytes written to `out`. */
int keymap_translate(struct keymap_state *ks, u16 code, s32 value, char out[KEYMAP_MAX]);
u32 keymap_leds(const struct keymap_state *ks);         /* INPUT_LED_* */
