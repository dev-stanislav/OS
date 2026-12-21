/* Software drawing on linear frame buffers.  Only writes: reading write
 * combined memory is very slow. */
#include "draw.h"

u32 color_mix(u32 a, u32 b, u32 num, u32 den)
{
    u32 out = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        u32 ca = a >> shift & 255, cb = b >> shift & 255;
        out |= (ca * (den - num) + cb * num + den / 2) / den << shift;
    }
    return out;
}

/* 0xRRGGBB in the pixel format of the device. */
static u32 encode(const struct fb_info *info, u32 rgb)
{
    u32 r = rgb >> 16 & 255, g = rgb >> 8 & 255, b = rgb & 255;
    if (info->bpp == 16) {
        u32 green_bits = info->red_shift == 11 ? 6 : 5;
        return (r >> 3) << info->red_shift | (g >> (8 - green_bits)) << info->green_shift |
               (b >> 3) << info->blue_shift;
    }
    return r << info->red_shift | g << info->green_shift | b << info->blue_shift;
}
static inline u8 *store(u8 *p, u32 bpp, u32 pixel)
{
    if (bpp == 32) {
        *(volatile u32 *)p = pixel;
        return p + 4;
    }
    if (bpp == 16) {
        *(volatile u16 *)p = (u16)pixel;
        return p + 2;
    }
    p[0] = (u8)pixel, p[1] = (u8)(pixel >> 8), p[2] = (u8)(pixel >> 16);
    return p + 3;
}
static u8 *address(struct fb_device *fb, s32 x, s32 y)
{
    return (u8 *)fb->virt + (size_t)y * fb->info.pitch + (size_t)x * (fb->info.bpp / 8);
}

void draw_fill(struct fb_device *fb, s32 x, s32 y, s32 width, s32 height, u32 color)
{
    s32 x1 = MIN(x + width, (s32)fb->info.width), y1 = MIN(y + height, (s32)fb->info.height);
    x = MAX(x, 0), y = MAX(y, 0);
    u32 pixel = encode(&fb->info, color), bpp = fb->info.bpp;
    for (; y < y1; y++) {
        u8 *p = address(fb, x, y);
        for (s32 i = x; i < x1; i++) p = store(p, bpp, pixel);
    }
}

static void draw_rows(struct fb_device *fb, s32 x, s32 y, const struct coverage *image,
                      u32 fg_top, u32 fg_bottom, u32 bg)
{
    u32 bpp = fb->info.bpp, shades[16], fg = ~0u;
    if (x < 0 || x + image->width > (s32)fb->info.width) return;
    for (s32 row = 0; row < image->height; row++) {
        if (y + row < 0 || y + row >= (s32)fb->info.height) continue;
        u32 color = fg_top == fg_bottom ? fg_top
                                        : color_mix(fg_top, fg_bottom, (u32)row, image->height);
        if (color != fg) {
            fg = color;
            for (u32 i = 0; i < 16; i++) shades[i] = encode(&fb->info, color_mix(bg, fg, i, 15));
        }
        u32 index = (u32)row * image->width;
        u8 *p = address(fb, x, y + row);
        for (u32 end = index + image->width; index < end; index++)
            p = store(p, bpp, shades[image->bits[index / 2] >> (index & 1) * 4 & 15]);
    }
}
void draw_coverage(struct fb_device *fb, s32 x, s32 y, const struct coverage *image, u32 fg, u32 bg)
{
    draw_rows(fb, x, y, image, fg, fg, bg);
}
void draw_gradient(struct fb_device *fb, s32 x, s32 y, const struct coverage *image,
                   u32 fg_top, u32 fg_bottom, u32 bg)
{
    draw_rows(fb, x, y, image, fg_top, fg_bottom, bg);
}
