/* Drawing primitives for the console and the boot splash.  Colours are
 * 0xRRGGBB; everything is clipped to the visible screen. */
#pragma once

#include <kernel/dev.h>

struct coverage {               /* 4 bits per pixel, rows not padded, low nibble first */
    u16 width, height;
    const u8 *bits;
};
extern const struct coverage splash_sky, splash_sea, splash_word;

void draw_fill(struct fb_device *fb, s32 x, s32 y, s32 width, s32 height, u32 color);
/* Opaque: writes `width` x `height` pixels between bg (0) and fg (15). */
void draw_coverage(struct fb_device *fb, s32 x, s32 y, const struct coverage *image, u32 fg, u32 bg);
/* The same with a vertical gradient from fg_top to fg_bottom. */
void draw_gradient(struct fb_device *fb, s32 x, s32 y, const struct coverage *image,
                   u32 fg_top, u32 fg_bottom, u32 bg);
u32 color_mix(u32 a, u32 b, u32 num, u32 den);          /* a at 0, b at num == den */
