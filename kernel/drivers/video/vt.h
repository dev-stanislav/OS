/* Terminal emulator core: xterm-compatible escape sequences on a cell grid.
 *
 * Pure C without any kernel dependency; the kernel console and the graphical
 * terminal share it.  The caller owns the memory and draws the cells:
 *
 *     void *mem = alloc(vt_memory_size(cols, rows));
 *     vt_init(&vt, mem, cols, rows, &callbacks, ctx);
 *     vt_write(&vt, bytes, n);
 *     for each row with vt_row_dirty(): draw vt_line(&vt, row)[0..cols)
 */
#ifndef MINIOS_VT_H
#define MINIOS_VT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VT_MAX_COLS 512
#define VT_MAX_ROWS 256

/* Colours: 0xRRGGBB, a palette index, or the default of the terminal. */
#define VT_COLOR_DEFAULT 0x01000000u
#define VT_COLOR_INDEXED 0x02000000u    /* | 0..255 */

#define VT_BOLD 0x001
#define VT_DIM 0x002
#define VT_ITALIC 0x004
#define VT_UNDERLINE 0x008
#define VT_BLINK 0x010
#define VT_INVERSE 0x020
#define VT_HIDDEN 0x040
#define VT_STRIKE 0x080
#define VT_WIDE 0x100                   /* first cell of a double-width glyph */
#define VT_WIDE_TAIL 0x200              /* second cell: nothing to draw */

struct vt_cell {
    uint32_t ch;                        /* code point; ' ' when empty */
    uint32_t fg, bg;
    uint32_t attr;
};

struct vt_callbacks {                   /* members may be NULL */
    void (*reply)(void *ctx, const char *data, size_t n);       /* to the program */
    void (*bell)(void *ctx);
    void (*title)(void *ctx, const char *title);
    /* A line left the top of the main screen: append it to the scrollback. */
    void (*scrolled_out)(void *ctx, const struct vt_cell *line, int cols);
};

struct vt_cursor {
    int x, y;
    bool wrap_pending;                  /* the last column was just written */
    bool origin;                        /* DECOM */
    uint32_t fg, bg, attr;
    uint8_t charset[2], shift;          /* '0' = line drawing, 'B' = ASCII */
};

/* Private modes the owner needs to know about. */
#define VT_MODE_APP_CURSOR 0x001        /* arrows send ESC O A */
#define VT_MODE_AUTOWRAP 0x002
#define VT_MODE_CURSOR_VISIBLE 0x004
#define VT_MODE_INSERT 0x008
#define VT_MODE_NEWLINE 0x010           /* LF implies CR */
#define VT_MODE_APP_KEYPAD 0x020
#define VT_MODE_BRACKETED_PASTE 0x040
#define VT_MODE_MOUSE_CLICK 0x080       /* ?1000 */
#define VT_MODE_MOUSE_DRAG 0x100        /* ?1002 */
#define VT_MODE_MOUSE_MOVE 0x200        /* ?1003 */
#define VT_MODE_MOUSE_SGR 0x400         /* ?1006 */
#define VT_MODE_REVERSE_SCREEN 0x800    /* ?5 */
#define VT_MODE_FOCUS 0x1000            /* ?1004 */

#define VT_MAX_PARAMS 24
struct vt {
    int cols, rows;
    uint32_t modes;
    struct vt_cursor cursor;
    bool alternate;                     /* the alternate screen is shown */
    uint8_t cursor_style;               /* DECSCUSR 0..6 */
    char title[128];

    /* private */
    struct vt_cell **lines, **main_lines, **alt_lines;
    uint8_t *dirty, *tabs;
    int top, bottom;                    /* scroll region [top, bottom) */
    struct vt_cursor saved, main_saved;
    uint32_t last_char;                 /* for REP */
    uint32_t utf8, utf8_min;
    uint8_t utf8_left;
    uint8_t state, intermediate, private_marker;
    uint32_t params[VT_MAX_PARAMS];
    uint32_t sub_params;                /* bit i: param i followed a ':' */
    uint8_t nparams;
    char osc[160];
    uint8_t osc_len;
    const struct vt_callbacks *cb;
    void *ctx;
};

size_t vt_memory_size(int cols, int rows);
void vt_init(struct vt *vt, void *mem, int cols, int rows, const struct vt_callbacks *cb, void *ctx);
/* Moves the contents into new memory; afterwards the old one can be freed. */
void vt_resize(struct vt *vt, void *mem, int cols, int rows);
void vt_reset(struct vt *vt);
void vt_write(struct vt *vt, const char *data, size_t n);

static inline const struct vt_cell *vt_line(const struct vt *vt, int row) { return vt->lines[row]; }
static inline bool vt_row_dirty(const struct vt *vt, int row) { return vt->dirty[row]; }
static inline void vt_clear_dirty(struct vt *vt, int row) { vt->dirty[row] = 0; }
void vt_mark_all_dirty(struct vt *vt);

/* Terminal columns used by a character: 0, 1 or 2. */
int vt_char_width(uint32_t c);
/* 0xRRGGBB of a palette index. */
uint32_t vt_palette(unsigned index);
/* Colours to draw a cell with, after bold, dim, inverse and hidden. */
void vt_cell_colors(const struct vt *vt, const struct vt_cell *cell, uint32_t default_fg,
                    uint32_t default_bg, uint32_t *fg, uint32_t *bg);

#endif
