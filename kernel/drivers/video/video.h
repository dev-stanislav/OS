/* Shared by the display drivers, the frame buffer core and the console. */
#pragma once

#include <kernel/dev.h>

/* Driver priorities: the adapter the firmware shows its messages on wins over
 * an additional one; its boot mode is only a fallback. */
#define FB_PRIORITY_BOOT 10
#define FB_PRIORITY_VIRTIO 50
#define FB_PRIORITY_BOCHS 100

/* video=WxH from the command line, or 1280x800. */
void fb_preferred_mode(u32 *width, u32 *height);
/* Modes every driver with free timings offers, best aspect first.  Returns
 * false past the last one that fits into the limits. */
bool fb_standard_mode(u32 index, u32 max_width, u32 max_height, u64 max_bytes, struct fb_mode *out);

/* /dev/fb0; the display is the primary one when the file is opened. */
extern const struct file_ops fb_file_ops;

/* The console draws on `fb` from now on; also after every mode change. */
void console_attach(struct fb_device *fb);
