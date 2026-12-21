/* Interfaces between the input core, the text console and the drivers. */
#pragma once

#include <kernel/types.h>

/* The text console sees key events (value 0 up, 1 down, 2 repeat) unless a
 * client holds INPUT_GRAB.  Runs with interrupts possibly disabled: it must
 * only queue the event. */
void input_set_console_handler(void (*fn)(u16 code, s32 value));
/* Keyboard overrun or unplugged device: release every key and button. */
void input_release_all(void);
void input_set_leds(u32 leds);          /* INPUT_LED_* */
u32 input_get_leds(void);
bool input_key_is_down(u16 code);
