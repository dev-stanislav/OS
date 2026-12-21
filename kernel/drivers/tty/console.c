/* The text console: terminal emulator, keyboard and boot splash on the frame
 * buffer (or on VGA text mode while there is none).
 *
 * Writers only update the emulator's grid (from any context, under vt_lock);
 * drawing is deferred to the worker and compares the grid with what is on the
 * screen, so a burst of scrolling costs one repaint. */
#define LOG_CHANNEL "console"
#include <arch/io.h>
#include <kernel/dev.h>
#include <kernel/init.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/time.h>
#include <kernel/vfs.h>

#include "../input/input_core.h"
#include "../input/keymap.h"
#include "../video/draw.h"
#include "../video/font.h"
#include "../video/video.h"
#include "../video/vt.h"
#include "tty_devices.h"

#define FOREGROUND 0xd3d8e0
#define BACKGROUND 0x0f1217
#define ATTR_CURSOR 0x80000000u         /* only in `shown` */
#define FRAME_NS (16 * NSEC_PER_MSEC)

static struct spinlock vt_lock = SPINLOCK_INIT; /* vt, replies */
static struct vt vt;
static void *vt_memory;
static struct vt_cell *shown;           /* what the screen displays */
static struct fb_device *fb;            /* NULL: VGA text */
static volatile u16 *vga;
static s32 margin_x, margin_y;
static int cursor_row = -1;             /* where the drawn cursor is */
static struct tty *console_tty;

static enum { SPLASH, TEXT } screen = TEXT;
static bool suspended;                  /* a client owns the display */
static bool panicking, verbose, tty_used;
static unsigned progress;

/* --- VGA text mode ------------------------------------------------------------- */
static u8 cp437(u32 c)
{
    static const struct { u16 ch; u8 code; } map[] = {
        {0x2500, 196}, {0x2502, 179}, {0x250c, 218}, {0x2510, 191}, {0x2514, 192},
        {0x2518, 217}, {0x251c, 195}, {0x2524, 180}, {0x252c, 194}, {0x2534, 193},
        {0x253c, 197}, {0x2550, 205}, {0x2551, 186}, {0x2554, 201}, {0x2557, 187},
        {0x255a, 200}, {0x255d, 188}, {0x2560, 204}, {0x2563, 185}, {0x2566, 203},
        {0x2569, 202}, {0x256c, 206}, {0x2580, 223}, {0x2584, 220}, {0x2588, 219},
        {0x258c, 221}, {0x2590, 222}, {0x2591, 176}, {0x2592, 177}, {0x2593, 178},
        {0x25a0, 254}, {0x2022, 7}, {0x2190, 27}, {0x2191, 24}, {0x2192, 26}, {0x2193, 25},
        {0xa0, 255}, {0xb0, 248}, {0xb1, 241}, {0xb7, 250},
    };
    if (c >= 0x20 && c < 0x7f) return (u8)c;
    for (size_t i = 0; i < ARRAY_SIZE(map); i++)
        if (map[i].ch == c) return map[i].code;
    return '?';
}
static u8 vga_color(u32 rgb)
{
    u32 r = rgb >> 16 & 255, g = rgb >> 8 & 255, b = rgb & 255, top = MAX(MAX(r, g), b);
    if (top < 0x30) return 0;
    u32 threshold = top * 2 / 3;
    return (u8)((r > threshold) * 4 | (g > threshold) * 2 | (b > threshold) | (top > 0xd8) * 8);
}
static void vga_draw(int x, int y, const struct vt_cell *cell, u32 fg, u32 bg)
{
    u8 f = vga_color(fg), b = vga_color(bg) & 7;
    if (f == b && fg != bg) f ^= 8;
    vga[y * vt.cols + x] = (u16)((b << 4 | f) << 8 | cp437(cell->ch));
}
static void vga_cursor(int x, int y, bool visible)
{
    u16 at = (u16)(visible ? y * vt.cols + x : vt.rows * vt.cols);
    outb(0x3d4, 14), outb(0x3d5, (u8)(at >> 8));
    outb(0x3d4, 15), outb(0x3d5, (u8)at);
}

/* --- Drawing ----------------------------------------------------------------------- */
static void draw_cell(int x, int y, const struct vt_cell *cell)
{
    u32 fg, bg;
    vt_cell_colors(&vt, cell, FOREGROUND, BACKGROUND, &fg, &bg);
    if (!fb) {
        vga_draw(x, y, cell, fg, bg);
        return;
    }
    if (cell->attr & ATTR_CURSOR) {
        fg = bg;
        bg = FOREGROUND;
    }
    s32 px = margin_x + x * FONT_WIDTH, py = margin_y + y * FONT_HEIGHT;
    if (cell->ch == ' ' || (cell->attr & VT_WIDE_TAIL)) {
        draw_fill(fb, px, py, FONT_WIDTH, FONT_HEIGHT, bg);
    } else {
        struct coverage glyph = {FONT_WIDTH, FONT_HEIGHT, font_glyph(cell->ch, cell->attr & VT_BOLD)};
        draw_coverage(fb, px, py, &glyph, fg, bg);
    }
    if (cell->attr & VT_UNDERLINE) draw_fill(fb, px, py + FONT_HEIGHT - 2, FONT_WIDTH, 1, fg);
    if (cell->attr & VT_STRIKE) draw_fill(fb, px, py + FONT_HEIGHT / 2, FONT_WIDTH, 1, fg);
}
static bool same_cell(const struct vt_cell *a, const struct vt_cell *b)
{
    return a->ch == b->ch && a->fg == b->fg && a->bg == b->bg && a->attr == b->attr;
}
static void flush_rows(int first, int last)
{
    if (!fb || !fb->ops->flush || first > last) return;
    struct fb_rect rect = {0, (u32)(margin_y + first * FONT_HEIGHT), fb->info.width,
                           (u32)((last - first + 1) * FONT_HEIGHT)};
    fb->ops->flush(fb, &rect);
}
/* Never blocks, so the kernel cannot switch to another drawing thread. */
static void render(void)
{
    static struct vt_cell line[VT_MAX_COLS];
    if (screen != TEXT || (suspended && !panicking) || !shown || (!fb && !vga)) return;
    int first = vt.rows, last = -1;
    for (int y = 0; y < vt.rows; y++) {
        irqflags_t flags = spin_lock(&vt_lock);
        bool here = vt.cursor.y == y && (vt.modes & VT_MODE_CURSOR_VISIBLE) && !panicking;
        bool draw = vt_row_dirty(&vt, y) || here || cursor_row == y;
        if (draw) {
            memcpy(line, vt_line(&vt, y), (size_t)vt.cols * sizeof(*line));
            if (here && fb) line[vt.cursor.x].attr |= ATTR_CURSOR;
            if (here) cursor_row = y;
            else if (cursor_row == y) cursor_row = -1;
            vt_clear_dirty(&vt, y);
        }
        spin_unlock(&vt_lock, flags);
        if (!draw) continue;
        struct vt_cell *old = shown + (size_t)y * (size_t)vt.cols;
        bool changed = false;
        for (int x = 0; x < vt.cols; x++) {
            if (same_cell(&line[x], &old[x])) continue;
            old[x] = line[x];
            draw_cell(x, y, &line[x]);
            changed = true;
        }
        if (changed) {
            first = MIN(first, y);
            last = y;
        }
    }
    if (!fb) vga_cursor(vt.cursor.x, vt.cursor.y, vt.modes & VT_MODE_CURSOR_VISIBLE);
    flush_rows(first, last);
}
static void repaint_all(void)
{
    if (!shown || (suspended && !panicking)) return;
    memset(shown, 0xff, (size_t)vt.cols * (size_t)vt.rows * sizeof(*shown));
    vt_mark_all_dirty(&vt);
    if (fb) {
        draw_fill(fb, 0, 0, (s32)fb->info.width, (s32)fb->info.height, BACKGROUND);
        if (fb->ops->flush) {
            struct fb_rect all = {0, 0, fb->info.width, fb->info.height};
            fb->ops->flush(fb, &all);
        }
    }
    render();
}

static u64 last_render;
static void render_work_fn(struct work *work)
{
    last_render = ktime_ns();
    render();
}
static struct work render_work = {LIST_INIT(render_work.node), render_work_fn};
static void render_timer_fn(struct ktimer *timer) { work_queue(&render_work); }
static struct ktimer render_timer = {.node = LIST_INIT(render_timer.node), .fn = render_timer_fn};
static void schedule_render(void)
{
    if (panicking) {
        render();
        return;
    }
    if (screen != TEXT || suspended) return;
    u64 now = ktime_ns();
    if (now - last_render >= FRAME_NS) work_queue(&render_work);
    else if (!list_linked(&render_timer.node)) ktimer_start(&render_timer, last_render + FRAME_NS);
}

/* --- Boot splash -------------------------------------------------------------------- */
#define SPLASH_BG 0x0f1217
#define BAR_WIDTH 220
#define BAR_HEIGHT 4
static void draw_bar(s32 x, s32 y, s32 width, u32 color)
{
    if (width < 2) return;
    draw_fill(fb, x + 1, y, width - 2, BAR_HEIGHT, color);      /* soft ends */
    draw_fill(fb, x, y + 1, width, BAR_HEIGHT - 2, color);
}
static void draw_splash(bool everything)
{
    s32 cx = (s32)fb->info.width / 2, top = (s32)fb->info.height / 2 - 110;
    if (everything) {
        draw_fill(fb, 0, 0, (s32)fb->info.width, (s32)fb->info.height, SPLASH_BG);
        s32 x = cx - splash_sky.width / 2;
        /* Two partial masks: the lower one must not overwrite the upper. */
        struct coverage sky = splash_sky, sea = splash_sea;
        s32 split = splash_sky.height * 57 / 100;
        for (s32 row = 0; row < splash_sky.height; row++) {
            u32 index = (u32)row * splash_sky.width;
            struct coverage strip = {splash_sky.width, 1, sky.bits + index / 2};
            u32 color = color_mix(0xffcf5c, 0xf0921e, (u32)MIN(row, split), (u32)split);
            for (int layer = 0; layer < 2; layer++) {
                bool any = false;
                strip.bits = (layer ? sea.bits : sky.bits) + index / 2;
                for (u32 i = 0; i < splash_sky.width / 2 && !any; i++) any = strip.bits[i] != 0;
                if (layer) color = color_mix(0x2b9cb2, 0x0d6176, (u32)MAX(row - split, 0), (u32)split);
                if (any) draw_coverage(fb, x, top + row, &strip, color, SPLASH_BG);
            }
        }
        draw_coverage(fb, cx - splash_word.width / 2, top + 122, &splash_word, 0xeef1f5, SPLASH_BG);
        draw_bar(cx - BAR_WIDTH / 2, top + 186, BAR_WIDTH, 0x262c36);
    }
    draw_bar(cx - BAR_WIDTH / 2, top + 186, (s32)(BAR_WIDTH * progress / 100), 0xe9edf3);
    if (fb->ops->flush) {
        struct fb_rect all = {0, (u32)MAX(top, 0), fb->info.width, MIN(200u, fb->info.height)};
        if (everything) all.y = 0, all.height = fb->info.height;
        fb->ops->flush(fb, &all);
    }
}
static void show_text(void)
{
    if (screen == TEXT) return;
    screen = TEXT;
    repaint_all();
}
static void show_text_work(struct work *work) { show_text(); }
static struct work text_work = {LIST_INIT(text_work.node), show_text_work};
static void text_timer_fn(struct ktimer *timer) { work_queue(&text_work); }
static struct ktimer text_timer = {.node = LIST_INIT(text_timer.node), .fn = text_timer_fn};

void boot_progress(unsigned percent, const char *what)
{
    percent = MIN(percent, 100u);
    if (percent < progress) return;             /* the bar never runs back */
    progress = percent;
    if (what) kdebug("%u%% %s", percent, what);
    if (screen == SPLASH && !suspended && fb) draw_splash(false);
    /* The worker hardly runs while drivers are probed. */
    if (screen == TEXT && !in_interrupt()) render_work_fn(NULL);
}

/* --- Output ---------------------------------------------------------------------------- */
static char replies[64];                /* answers to status requests */
static u32 reply_count;
static void vt_reply(void *ctx, const char *data, size_t n)
{
    /* Called under vt_lock; the line discipline must run later. */
    for (size_t i = 0; i < n && reply_count < sizeof(replies); i++) replies[reply_count++] = data[i];
}
static const struct vt_callbacks vt_hooks = {.reply = vt_reply};
static struct work key_work;

static void emulate(const char *text, size_t n)
{
    /* Long output is cut into pieces to keep interrupts responsive. */
    while (n) {
        size_t part = MIN(n, (size_t)256);
        irqflags_t flags = spin_lock(&vt_lock);
        vt_write(&vt, text, part);
        spin_unlock(&vt_lock, flags);
        text += part, n -= part;
    }
    if (reply_count) work_queue(&key_work);
    schedule_render();
}
void console_write(const char *text, size_t n)
{
    if (!vt_memory) return;
    while (n) {
        const char *newline = memchr(text, '\n', n);
        size_t part = newline ? (size_t)(newline - text) : n;
        if (part) emulate(text, part);
        if (!newline) break;
        emulate("\r\n", 2);
        text = newline + 1, n -= part + 1;
    }
}
static void log_sink(enum log_level level, const char *line, size_t n)
{
    static const char *const colors[] = {"\033[1;91m", "\033[91m", "\033[93m", "\033[0m", "\033[90m"};
    if (!vt_memory) return;
    if (!panicking) {
        /* Do not scribble over programs that use the terminal. */
        if (vt.alternate && level > LOG_ERR) return;
        if (tty_used && level > LOG_WARN && !verbose) return;
    }
    if (vt.cursor.x) emulate("\r\n", 2);
    /* A panic report is long: only its headings stand out. */
    if (panicking && n && line[0] != '*') level = LOG_INFO;
    const char *color = colors[MIN((unsigned)level, 4u)];
    if (n > 15 && line[0] == '[') {                     /* dim time stamp */
        emulate("\033[90m", 5);
        emulate(line, 15);
        line += 15, n -= 15;
    }
    emulate(color, strlen(color));
    console_write(line, n);
    emulate("\033[0m", 4);
    if (level <= LOG_ERR && screen == SPLASH && !panicking) work_queue(&text_work);
}
void console_get_size(u16 *rows, u16 *cols)
{
    *rows = (u16)vt.rows, *cols = (u16)vt.cols;
}

void console_suspend(bool on)
{
    if (suspended == on) return;
    suspended = on;
    if (on) return;
    screen = TEXT;
    repaint_all();
}
bool console_is_suspended(void) { return suspended; }

void console_panic_mode(void)
{
    static const char reset[] = "\030\033[?1049l\033[r\033[?6l\033[?5l\033[4l\033[0m\033[?7h\033(B\017\033[H\033[2J";
    if (panicking) return;
    panicking = true;
    vt_lock.locked = 0;                 /* its holder will never run again */
    if (!vt_memory) return;
    if (fb && fb->ops->pan) fb->ops->pan(fb, 0);
    if (fb && fb->ops->blank) fb->ops->blank(fb, false);
    screen = TEXT;
    vt_write(&vt, reset, sizeof(reset) - 1);
    repaint_all();
}

/* --- Keyboard -------------------------------------------------------------------------------- */
static struct { u16 code; s16 value; } keys[64];
static volatile u32 key_head, key_tail;
static struct keymap_state keymap;

static void on_key(u16 code, s32 value)         /* interrupt context */
{
    if (key_head - key_tail == ARRAY_SIZE(keys)) {
        /* Make room for a release by forgetting an old event of any kind:
         * a lost press is a typo, a lost release is a stuck modifier. */
        if (value) return;
        key_tail++;
    }
    keys[key_head % ARRAY_SIZE(keys)].code = code;
    keys[key_head % ARRAY_SIZE(keys)].value = (s16)value;
    key_head++;
    work_queue(&key_work);
}
static void process_keys(struct work *work)
{
    char out[KEYMAP_MAX], reply[sizeof(replies)];
    irqflags_t flags = spin_lock(&vt_lock);
    u32 n = reply_count;
    memcpy(reply, replies, n);
    reply_count = 0;
    spin_unlock(&vt_lock, flags);
    if (n && console_tty) tty_input(console_tty, reply, n);

    for (;;) {
        flags = irq_save();
        if (key_head == key_tail) {
            irq_restore(flags);
            return;
        }
        u16 code = keys[key_tail % ARRAY_SIZE(keys)].code;
        s16 value = keys[key_tail % ARRAY_SIZE(keys)].value;
        key_tail++;
        irq_restore(flags);

        keymap.app_cursor = vt.modes & VT_MODE_APP_CURSOR;
        u32 leds = keymap_leds(&keymap);
        int count = keymap_translate(&keymap, code, value, out);
        if (keymap_leds(&keymap) != leds) input_set_leds(keymap_leds(&keymap));
        if (suspended) continue;
        if (value == 1 && screen == SPLASH) show_text();
        else if (count && console_tty) tty_input(console_tty, out, (size_t)count);
    }
}
static struct work key_work = {LIST_INIT(key_work.node), process_keys};

/* --- Terminal device ---------------------------------------------------------------------------- */
static void console_tty_write(struct tty *tty, const char *buf, size_t n)
{
    tty_used = true;
    emulate(buf, n);
    if (screen != SPLASH) return;
    /* A shell on the console ends the splash, but messages of services that
     * start before the desktop takes the display should not. */
    if (progress >= 100) show_text();
    else ktimer_start(&text_timer, ktime_ns() + 3 * NSEC_PER_SEC);
}
static void console_tty_hangup(struct tty *tty)
{
    static const char reset[] = "\030\033[!p\033[?1049l\033[0m";
    emulate(reset, sizeof(reset) - 1);
}
static const struct tty_ops console_tty_ops = {
    .write = console_tty_write, .hangup = console_tty_hangup,
};

/* --- Set-up ---------------------------------------------------------------------------------------- */
static bool allocate_grid(int cols, int rows)
{
    void *memory = vmalloc(vt_memory_size(cols, rows));
    struct vt_cell *cells = vmalloc((size_t)cols * (size_t)rows * sizeof(*cells));
    if (!memory || !cells) {
        vfree(memory);
        vfree(cells);
        return false;
    }
    void *old = vt_memory;
    irqflags_t flags = spin_lock(&vt_lock);
    if (old) vt_resize(&vt, memory, cols, rows);
    else vt_init(&vt, memory, cols, rows, &vt_hooks, NULL);
    vt_memory = memory;
    spin_unlock(&vt_lock, flags);
    vfree(old);
    vfree(shown);
    shown = cells;
    cursor_row = -1;
    return true;
}
void console_attach(struct fb_device *device)
{
    bool first = fb == NULL;
    int cols = CLAMP((int)device->info.width / FONT_WIDTH, 20, VT_MAX_COLS);
    int rows = CLAMP((int)device->info.height / FONT_HEIGHT, 5, VT_MAX_ROWS);
    if (cols != vt.cols || rows != vt.rows) {
        if (!allocate_grid(cols, rows)) kwarn("no memory for %dx%d characters", cols, rows);
        /* So far only messages were shown, broken for the narrow text screen. */
        if (first && !tty_used && !panicking) {
            emulate("\033[H\033[2J\033[3J", 11);
            log_replay(log_sink, 500);
        }
    }
    fb = device;
    margin_x = MAX(((s32)fb->info.width - vt.cols * FONT_WIDTH) / 2, 0);
    margin_y = MAX(((s32)fb->info.height - vt.rows * FONT_HEIGHT) / 2, 0);
    if (first && !verbose && !panicking && !tty_used) screen = SPLASH;
    if (console_tty) tty_set_winsize(console_tty, (u16)vt.rows, (u16)vt.cols);
    if (suspended) return;
    if (screen == SPLASH) draw_splash(true);
    else repaint_all();
}

static int console_init(void)
{
    verbose = cmdline_has("verbose") || cmdline_has("ktest");
    if (!allocate_grid(80, 25)) return -ENOMEM;
    /* The firmware leaves text mode behind unless a boot loader changed it. */
    if (!boot_fb.valid) vga = ioremap(0xb8000, 80 * 25 * 2, IOMAP_UC);
    log_register_sink(log_sink);
    if (verbose) log_replay(log_sink, 500);     /* from before the console existed */
    return 0;
}
INITCALL_CORE(console_init);

static int console_tty_init(void)
{
    struct tty *tty = tty_create("tty0", &console_tty_ops, NULL);
    if (!tty || IS_ERR(tty)) return tty ? (int)PTR_ERR(tty) : -ENOMEM;
    tty_set_winsize(tty, (u16)vt.rows, (u16)vt.cols);
    console_tty = tty;
    input_set_console_handler(on_key);
    return 0;
}
INITCALL_DRIVER(console_tty_init);

/* /dev/console is a second name for the terminal that init talks to: the
 * screen, or the serial line with "console=ttyS0". */
static int console_alias_init(void)
{
    char name[16];
    struct tty *tty = console_tty;
    if (cmdline_value("console", name, sizeof(name)) && !strcmp(name, "ttyS0")) {
        if (serial_console_tty()) tty = serial_console_tty();
        else kwarn("console=ttyS0, but there is no serial port");
    }
    return tty ? devfs_register("console", S_IFCHR | 0600, &tty_file_ops, tty) : -ENODEV;
}
INITCALL_LATE(console_alias_init);
