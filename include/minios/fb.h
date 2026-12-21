/* Display device: /dev/fb0.
 *
 * mmap() maps the scan-out memory.  Drivers that need explicit updates
 * (virtio-gpu) set FB_FLAG_NEEDS_FLUSH and require FBIO_FLUSH after drawing.
 * Pixels are 32-bit little-endian 0xXXRRGGBB unless stated otherwise. */
#ifndef _MINIOS_FB_H
#define _MINIOS_FB_H

#include <stdint.h>

struct fb_info {
    uint32_t width, height;
    uint32_t pitch;             /* bytes per scan line */
    uint32_t bpp;               /* 32 (24 and 16 only from odd firmware) */
    uint8_t red_shift, green_shift, blue_shift, __pad;
    uint32_t flags;             /* FB_FLAG_* */
    uint64_t map_size;          /* bytes available to mmap */
    uint32_t virtual_height;    /* >= 2*height when page flipping works */
    char driver[20];
};
#define FB_FLAG_MODESET 1       /* FBIO_SETMODE works */
#define FB_FLAG_NEEDS_FLUSH 2
#define FB_FLAG_PAN 4           /* FBIO_PAN works (double buffering) */

struct fb_mode {
    uint32_t width, height, bpp, refresh;
};
struct fb_rect {
    uint32_t x, y, width, height;
};

#define FBIO_GETINFO 0x4601     /* struct fb_info * */
#define FBIO_GETMODE 0x4602     /* struct fb_mode *: in: .refresh = index,
                                 * out: mode; ENOENT past the last one */
#define FBIO_SETMODE 0x4603     /* const struct fb_mode *; remap afterwards */
#define FBIO_FLUSH 0x4604       /* const struct fb_rect * */
#define FBIO_PAN 0x4605         /* uint32_t y offset (by value) */
#define FBIO_ACQUIRE 0x4606     /* take the display from the text console */
#define FBIO_RELEASE 0x4607     /* give it back (automatic on close) */
#define FBIO_BLANK 0x4608       /* arg 1 = blank, 0 = unblank */

#endif
