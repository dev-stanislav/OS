/* HID reports: from a report descriptor (which describes, in a small language
 * of its own, what the bits of each report mean) to input events. */
#pragma once

#include <kernel/types.h>

#define HID_MAX_DESCRIPTOR 4096u
#define HID_MAX_REPORT_BYTES 1024u
#define HID_MAX_CONTROLS 192            /* a full bitmap keyboard needs about 120 */
#define HID_MAX_ARRAYS 8
#define HID_MAX_USAGES 128
#define HID_MAX_STATES 6                /* reports that contain keys or buttons */
#define HID_CODES 512                   /* KEY_* and BTN_* */

/* One value at a fixed place: an axis, a button, a modifier key. */
struct hid_control {
    u8 report_id, bits;
    u8 type;                            /* EV_KEY, EV_REL, EV_ABS */
    u16 code;
    u32 offset;                         /* in bits, not counting the report ID */
    s32 min, max;
};
/* A list of the keys that are down, each element naming one of many. */
struct hid_array {
    u8 report_id, bits;
    u16 count;
    u32 offset;
    s32 min, max;                       /* a value outside means "no key" */
    u32 usage_first, usage_last;        /* the usage of `min`, and of the last value */
    u16 list, list_count;               /* or: usages[list...] */
};
struct hid_map {
    bool uses_ids;                      /* reports start with their ID */
    u32 input_bytes;                    /* longest input report including the ID */
    u32 caps;                           /* INPUT_CAP_* */
    unsigned control_count, array_count, usage_count, state_count;
    struct hid_control control[HID_MAX_CONTROLS];
    struct hid_array array[HID_MAX_ARRAYS];
    u32 usages[HID_MAX_USAGES];
    /* Output report with the keyboard LEDs; bit offsets, -1 = no such LED. */
    u8 led_report;
    u32 led_bytes;                      /* without the ID; 0 = no LEDs */
    s32 led_offset[3];                  /* num, caps, scroll */
    /* Which keys are down, per report. */
    struct hid_state {
        u8 report_id;
        u32 down[HID_CODES / 32];
    } state[HID_MAX_STATES];
};

/* 0 when the descriptor makes sense and describes something this system can
 * use, -ENODEV when it describes something else, -EPROTO when it is broken. */
int hid_parse(const u8 *descriptor, size_t length, struct hid_map *map);
/* Reports the events of one input report; any context. */
void hid_input(struct hid_map *map, const u8 *data, size_t length);
/* Releases every key and button that is down (device removed). */
void hid_release(struct hid_map *map);
/* Builds the LED report for INPUT_LED_* bits; returns its length. */
size_t hid_led_report(const struct hid_map *map, u32 leds, u8 *out, size_t size);
/* HID usage (page << 16 | id) -> KEY_*, BTN_* or 0. */
u16 hid_usage_code(u32 usage);

/* What boot protocol devices send, as report descriptors. */
extern const u8 hid_boot_keyboard[], hid_boot_mouse[];
extern const size_t hid_boot_keyboard_size, hid_boot_mouse_size;
