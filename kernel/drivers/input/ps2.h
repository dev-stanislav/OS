/* PS/2 keyboard and mouse protocols, independent of the 8042 controller. */
#pragma once

#include <kernel/types.h>

/* --- Keyboard: scan code set 1 (translated by the controller) -------------- */
struct ps2_keyboard {
    u8 prefix;                  /* 0, 0xe0, or 0xe1 */
    u8 skip;                    /* bytes left of the Pause sequence */
};
void ps2_keyboard_byte(struct ps2_keyboard *kbd, u8 byte);

/* --- Mouse ------------------------------------------------------------------- */
enum ps2_mouse_type {
    PS2_MOUSE_PLAIN = 0,        /* 3-byte packets */
    PS2_MOUSE_WHEEL = 3,        /* IntelliMouse: 4 bytes, 8-bit wheel */
    PS2_MOUSE_5BUTTON = 4       /* IntelliMouse Explorer: 4-bit wheel, 5 buttons */
};
struct ps2_mouse_packet {
    s32 dx, dy;                 /* screen direction: +y is down */
    s32 wheel;                  /* +1 = away from the user */
    u8 buttons;                 /* PS2_LEFT... */
};
#define PS2_LEFT 1
#define PS2_RIGHT 2
#define PS2_MIDDLE 4
#define PS2_SIDE 8
#define PS2_EXTRA 16

struct ps2_mouse {
    enum ps2_mouse_type type;
    u8 data[4];
    u8 count;
    u64 last_ns;
    u32 resyncs;                /* bytes discarded to find a packet start */
};
enum ps2_mouse_result {
    PS2_MOUSE_MORE,             /* packet incomplete */
    PS2_MOUSE_PACKET,           /* *out is valid */
    PS2_MOUSE_REPLUGGED         /* the device was reset: configure it again */
};
enum ps2_mouse_result ps2_mouse_byte(struct ps2_mouse *m, u8 byte, u64 now,
                                     struct ps2_mouse_packet *out);

/* Reports the buttons that differ between two states of one device. */
void ps2_report_buttons(u8 before, u8 after);

/* --- VMware absolute pointer (vmmouse.c) --------------------------------------- */
bool vmmouse_enable(void);
/* Reads pending absolute packets and reports them; returns how many. */
unsigned vmmouse_poll(void);
