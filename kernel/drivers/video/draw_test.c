#include <kernel/ktest.h>
#include <kernel/mm.h>
#include <kernel/string.h>

#include "draw.h"
#include "font.h"

enum { W = 40, H = 24, GUARD = 64 };
static const struct fb_ops no_ops;

static bool make_screen(struct fb_device *fb, u32 bpp)
{
    memset(fb, 0, sizeof(*fb));
    fb->ops = &no_ops;
    fb->info = (struct fb_info){.width = W, .height = H, .pitch = W * bpp / 8 + 4, .bpp = bpp,
                                .red_shift = 16, .green_shift = 8, .blue_shift = 0};
    if (bpp == 16) fb->info.red_shift = 11, fb->info.green_shift = 5;
    size_t size = fb->info.pitch * H;
    fb->virt = kmalloc(size + GUARD);
    if (fb->virt) memset(fb->virt, 0x55, size + GUARD);
    return fb->virt != NULL;
}
static bool guard_intact(const struct fb_device *fb)
{
    const u8 *p = (const u8 *)fb->virt + fb->info.pitch * H;
    for (int i = 0; i < GUARD; i++)
        if (p[i] != 0x55) return false;
    return true;
}
static u32 pixel(const struct fb_device *fb, u32 x, u32 y)
{
    const u8 *p = (const u8 *)fb->virt + y * fb->info.pitch + x * (fb->info.bpp / 8);
    u32 v = p[0] | (u32)p[1] << 8;
    if (fb->info.bpp > 16) v |= (u32)p[2] << 16;
    return v;
}

KTEST(draw_formats_and_clipping)
{
    static const struct { u32 bpp, red; } formats[] = {{32, 0xff0000}, {24, 0xff0000}, {16, 0xf800}};
    for (size_t i = 0; i < ARRAY_SIZE(formats); i++) {
        struct fb_device fb;
        KEXPECT(make_screen(&fb, formats[i].bpp));
        draw_fill(&fb, -5, -5, 1000, 1000, 0);
        KEXPECT(guard_intact(&fb));
        KEXPECT_EQ(((u8 *)fb.virt)[W * formats[i].bpp / 8], 0x55);      /* padding untouched */
        draw_fill(&fb, 2, 3, 4, 5, 0xff0000);
        KEXPECT_EQ(pixel(&fb, 2, 3), formats[i].red);
        KEXPECT_EQ(pixel(&fb, 5, 7), formats[i].red);
        KEXPECT_EQ(pixel(&fb, 6, 7), 0);
        KEXPECT_EQ(pixel(&fb, 5, 8), 0);
        struct coverage full = {FONT_WIDTH, FONT_HEIGHT, font_glyph(0x2588, false)};
        draw_coverage(&fb, W - FONT_WIDTH, H - 4, &full, 0xff0000, 0);
        draw_coverage(&fb, W - 3, 0, &full, 0xff0000, 0);       /* does not fit: skipped */
        draw_coverage(&fb, 0, -10, &full, 0xff0000, 0);
        KEXPECT_EQ(pixel(&fb, W - 1, H - 1), formats[i].red);
        KEXPECT_EQ(pixel(&fb, W - 1, 0), 0);
        KEXPECT_EQ(pixel(&fb, 0, 7), formats[i].red);
        KEXPECT_EQ(pixel(&fb, 0, 8), 0);
        KEXPECT(guard_intact(&fb));
        kfree(fb.virt);
    }
    KEXPECT_EQ(color_mix(0x000000, 0xffffff, 1, 2), 0x808080);
    KEXPECT_EQ(color_mix(0x102030, 0xffffff, 0, 15), 0x102030);
}
KTEST(font_lookup)
{
    const u8 *missing = font_glyph(0x4e00, false);
    KEXPECT(font_glyph(0, false) == missing && font_glyph(0xffffffff, false) == missing);
    static const u32 wanted[] = {'A', '~', 0xe9, 0x404, 0x407, 0x456, 0x491, 0x44f, 0x20b4,
                                 0x2116, 0x2014, 0x2026, 0x2500, 0x257f, 0x2580, 0x259f};
    for (size_t i = 0; i < ARRAY_SIZE(wanted); i++) {
        KEXPECT(font_glyph(wanted[i], false) != missing);
        KEXPECT(font_glyph(wanted[i], true) != font_glyph(wanted[i], false));
    }
    static const u8 blank[FONT_GLYPH_BYTES];
    KEXPECT(!memcmp(font_glyph(' ', false), blank, sizeof(blank)));
    KEXPECT(memcmp(font_glyph('A', false), blank, sizeof(blank)));
}
