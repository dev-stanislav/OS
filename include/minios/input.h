/* Input devices.
 *
 * /dev/input delivers a merged stream of struct input_event from every
 * keyboard, mouse and tablet.  Each open file has its own queue.  Key codes
 * use the common PC numbering (set-1 scancodes for the main block, the Linux
 * numbering for extended keys).  A pointer "packet" ends with EV_SYN. */
#ifndef _MINIOS_INPUT_H
#define _MINIOS_INPUT_H

#include <stdint.h>

struct input_event {
    uint64_t time_ns;           /* CLOCK_MONOTONIC */
    uint16_t type;              /* EV_* */
    uint16_t code;
    int32_t value;
};

#define EV_SYN 0
#define EV_KEY 1                /* value: 0 up, 1 down, 2 auto-repeat */
#define EV_REL 2                /* REL_* */
#define EV_ABS 3                /* ABS_X/ABS_Y scaled to 0..65535 */
#define EV_DEVICE 4             /* value 1 = arrived, 0 = removed */

#define REL_X 0
#define REL_Y 1
#define REL_WHEEL 8             /* +1 = away from the user (scroll up) */
#define REL_HWHEEL 6
#define ABS_X 0
#define ABS_Y 1

#define BTN_LEFT 0x110
#define BTN_RIGHT 0x111
#define BTN_MIDDLE 0x112
#define BTN_SIDE 0x113
#define BTN_EXTRA 0x114

/* ioctls on /dev/input */
#define INPUT_GRAB 0x4901       /* arg != 0: only this file receives events
                                 * (the text console stops seeing keys) */
#define INPUT_SETLEDS 0x4902    /* arg: INPUT_LED_* bits */
#define INPUT_SETREPEAT 0x4903  /* arg: struct input_repeat * */
#define INPUT_GETCAPS 0x4904    /* arg: uint32_t * -> INPUT_CAP_* */
#define INPUT_INJECT 0x4905     /* arg: const struct input_event * (root) */
#define INPUT_LED_SCROLL 1
#define INPUT_LED_NUM 2
#define INPUT_LED_CAPS 4
#define INPUT_CAP_KEYBOARD 1
#define INPUT_CAP_REL_POINTER 2
#define INPUT_CAP_ABS_POINTER 4
struct input_repeat {
    uint32_t delay_ms;
    uint32_t period_ms;
};

#define KEY_ESC 1
#define KEY_1 2
#define KEY_2 3
#define KEY_3 4
#define KEY_4 5
#define KEY_5 6
#define KEY_6 7
#define KEY_7 8
#define KEY_8 9
#define KEY_9 10
#define KEY_0 11
#define KEY_MINUS 12
#define KEY_EQUAL 13
#define KEY_BACKSPACE 14
#define KEY_TAB 15
#define KEY_Q 16
#define KEY_W 17
#define KEY_E 18
#define KEY_R 19
#define KEY_T 20
#define KEY_Y 21
#define KEY_U 22
#define KEY_I 23
#define KEY_O 24
#define KEY_P 25
#define KEY_LEFTBRACE 26
#define KEY_RIGHTBRACE 27
#define KEY_ENTER 28
#define KEY_LEFTCTRL 29
#define KEY_A 30
#define KEY_S 31
#define KEY_D 32
#define KEY_F 33
#define KEY_G 34
#define KEY_H 35
#define KEY_J 36
#define KEY_K 37
#define KEY_L 38
#define KEY_SEMICOLON 39
#define KEY_APOSTROPHE 40
#define KEY_GRAVE 41
#define KEY_LEFTSHIFT 42
#define KEY_BACKSLASH 43
#define KEY_Z 44
#define KEY_X 45
#define KEY_C 46
#define KEY_V 47
#define KEY_B 48
#define KEY_N 49
#define KEY_M 50
#define KEY_COMMA 51
#define KEY_DOT 52
#define KEY_SLASH 53
#define KEY_RIGHTSHIFT 54
#define KEY_KPASTERISK 55
#define KEY_LEFTALT 56
#define KEY_SPACE 57
#define KEY_CAPSLOCK 58
#define KEY_F1 59
#define KEY_F2 60
#define KEY_F3 61
#define KEY_F4 62
#define KEY_F5 63
#define KEY_F6 64
#define KEY_F7 65
#define KEY_F8 66
#define KEY_F9 67
#define KEY_F10 68
#define KEY_NUMLOCK 69
#define KEY_SCROLLLOCK 70
#define KEY_KP7 71
#define KEY_KP8 72
#define KEY_KP9 73
#define KEY_KPMINUS 74
#define KEY_KP4 75
#define KEY_KP5 76
#define KEY_KP6 77
#define KEY_KPPLUS 78
#define KEY_KP1 79
#define KEY_KP2 80
#define KEY_KP3 81
#define KEY_KP0 82
#define KEY_KPDOT 83
#define KEY_102ND 86
#define KEY_F11 87
#define KEY_F12 88
#define KEY_KPENTER 96
#define KEY_RIGHTCTRL 97
#define KEY_KPSLASH 98
#define KEY_SYSRQ 99
#define KEY_RIGHTALT 100
#define KEY_HOME 102
#define KEY_UP 103
#define KEY_PAGEUP 104
#define KEY_LEFT 105
#define KEY_RIGHT 106
#define KEY_END 107
#define KEY_DOWN 108
#define KEY_PAGEDOWN 109
#define KEY_INSERT 110
#define KEY_DELETE 111
#define KEY_MUTE 113
#define KEY_VOLUMEDOWN 114
#define KEY_VOLUMEUP 115
#define KEY_POWER 116
#define KEY_PAUSE 119
#define KEY_LEFTMETA 125
#define KEY_RIGHTMETA 126
#define KEY_MENU 127
#define KEY_CODE_MAX 255

#endif
