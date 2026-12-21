/* Input, display, terminal and entropy interfaces between drivers and the
 * rest of the kernel. */
#pragma once

#include <kernel/file.h>
#include <kernel/sync.h>
#include <kernel/types.h>
#include <minios/fb.h>
#include <minios/input.h>
#include <minios/tty.h>

/* --- Input ------------------------------------------------------------------ */
/* Called by keyboard/mouse drivers from interrupt or thread context.  Finish
 * each logical packet with input_sync(). */
void input_report(u16 type, u16 code, s32 value);
static inline void input_key(u16 code, bool down) { input_report(EV_KEY, code, down); }
static inline void input_sync(void) { input_report(EV_SYN, 0, 0); }
void input_add_caps(u32 caps);          /* INPUT_CAP_* */
void input_set_led_hook(void (*hook)(u32 leds));

/* --- Display ------------------------------------------------------------------ */
struct fb_device;
struct fb_ops {
    int (*set_mode)(struct fb_device *fb, u32 width, u32 height);   /* updates info */
    int (*get_mode)(struct fb_device *fb, u32 index, struct fb_mode *out);
    void (*flush)(struct fb_device *fb, const struct fb_rect *rect);
    int (*pan)(struct fb_device *fb, u32 y);
    int (*blank)(struct fb_device *fb, bool blank);
};
struct fb_device {
    struct fb_info info;
    paddr_t phys;               /* scan-out memory (contiguous) */
    void *virt;                 /* kernel mapping (write combining) */
    const struct fb_ops *ops;   /* members may be NULL */
    void *priv;
    int priority;               /* the highest registered device wins */
};
int fb_register(struct fb_device *fb);          /* /dev/fb0 + text console */
struct fb_device *fb_primary(void);             /* may be NULL */

/* Kernel text console on the framebuffer (or VGA text as a fallback). */
void console_write(const char *text, size_t n);
void console_panic_mode(void);                  /* take the screen back */
void console_get_size(u16 *rows, u16 *cols);
/* While a client holds FBIO_ACQUIRE the console only updates its shadow. */
void console_suspend(bool suspended);
bool console_is_suspended(void);

/* --- Terminals ------------------------------------------------------------------ */
struct tty;
struct tty_ops {
    /* Output after OPOST processing; must not block for long. */
    void (*write)(struct tty *tty, const char *buf, size_t n);
    void (*hangup)(struct tty *tty);
};
struct tty *tty_create(const char *devname, const struct tty_ops *ops, void *priv);
/* Bytes typed by the user (or written to a pty master): line discipline. */
void tty_input(struct tty *tty, const char *buf, size_t n);
void tty_set_winsize(struct tty *tty, u16 rows, u16 cols);
void *tty_priv(struct tty *tty);
/* Session helpers used by spawn(SPAWN_SETCTTY), setsid() and exit. */
struct process;
int tty_set_controlling(struct file *f, struct process *p);     /* -ENOTTY */
void tty_disassociate(struct tty *tty, int sid);

/* --- Entropy ---------------------------------------------------------------------- */
void random_add_entropy(const void *data, size_t n, unsigned bits);
void random_bytes(void *buf, size_t n);         /* never blocks */
u32 random_u32(void);
