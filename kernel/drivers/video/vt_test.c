#include "vt.h"

#include <kernel/ktest.h>
#include <kernel/mm.h>
#include <kernel/string.h>

static struct vt vt;
static void *memory;
static char replies[64];
static char scrolled[8][8];
static int scrolled_count, bells;

static void on_reply(void *ctx, const char *data, size_t n)
{
    size_t have = strlen(replies);
    n = MIN(n, sizeof(replies) - 1 - have);
    memcpy(replies + have, data, n);
    replies[have + n] = 0;
}
static void on_bell(void *ctx) { bells++; }
static void on_scrolled(void *ctx, const struct vt_cell *line, int cols)
{
    if (scrolled_count < 8)
        for (int x = 0; x < 7 && x < cols; x++) scrolled[scrolled_count][x] = (char)line[x].ch;
    scrolled_count++;
}
static const struct vt_callbacks callbacks = {
    .reply = on_reply, .bell = on_bell, .scrolled_out = on_scrolled,
};

static bool open_vt(int cols, int rows)
{
    kfree(memory);
    memory = kmalloc(vt_memory_size(cols, rows));
    if (!memory) return false;
    memset(replies, 0, sizeof(replies));
    memset(scrolled, 0, sizeof(scrolled));
    scrolled_count = bells = 0;
    vt_init(&vt, memory, cols, rows, &callbacks, NULL);
    return true;
}
static void w(const char *text) { vt_write(&vt, text, strlen(text)); }
/* The row as ASCII without trailing blanks; other characters appear as '?'. */
static const char *row(int y)
{
    static char text[VT_MAX_COLS + 1];
    int n = 0;
    for (int x = 0; x < vt.cols; x++) {
        uint32_t c = vt_line(&vt, y)[x].ch;
        text[x] = c < 0x7f ? (char)c : '?';
        if (c != ' ') n = x + 1;
    }
    text[n] = 0;
    return text;
}
#define ROW(y, text) KEXPECT(!strcmp(row(y), text))
#define CURSOR(cx, cy) KEXPECT(vt.cursor.x == (cx) && vt.cursor.y == (cy))

KTEST(vt_text_wrap_scroll)
{
    KEXPECT(open_vt(5, 3));
    w("abcde");
    CURSOR(4, 0);                       /* the wrap waits for the next character */
    w("f\r\nxy\r\n12\r\n34");
    ROW(0, "xy");
    ROW(1, "12");
    ROW(2, "34");
    KEXPECT_EQ(scrolled_count, 2);
    KEXPECT(!strcmp(scrolled[0], "abcde") && !strncmp(scrolled[1], "f    ", 5));
    w("\033[?7l\r123456");              /* no autowrap: overwrite the last cell */
    ROW(2, "12346");
    w("\b\b\bZ\a\t!");
    ROW(2, "1Z34!");
    KEXPECT_EQ(bells, 1);
}
KTEST(vt_cursor_addressing)
{
    KEXPECT(open_vt(10, 5));
    w("\033[3;4H");
    CURSOR(3, 2);
    w("\033[A\033[2C");
    CURSOR(5, 1);
    w("\033[99B\033[99D");
    CURSOR(0, 4);
    w("\033[99;99H");
    CURSOR(9, 4);
    w("\033[H\033[5G\033[4d");
    CURSOR(4, 3);
    w("\033[2E");
    CURSOR(0, 4);
    w("\033[F\033[;5f");
    CURSOR(4, 0);
    w("\033[6n\033[5n\033[c");
    KEXPECT(!strcmp(replies, "\033[1;5R\033[0n\033[?62;22c"));
    w("\0337\033[HA\0338B");
    ROW(0, "A   B");
}
KTEST(vt_erase_insert_delete)
{
    KEXPECT(open_vt(8, 4));
    w("abcdefgh\033[1;3H\033[2P");
    ROW(0, "abefgh");
    w("\033[2@");
    ROW(0, "ab  efgh");
    w("\033[3X");
    ROW(0, "ab   fgh");
    w("\033[1K");
    ROW(0, "     fgh");
    w("\033[K");
    ROW(0, "");
    w("\033[H1\r\n2\r\n3\r\n4\033[2;1H\033[L");
    ROW(1, "");
    ROW(2, "2");
    ROW(3, "3");
    w("\033[2M");
    ROW(1, "3");
    ROW(2, "");
    KEXPECT_EQ(scrolled_count, 0);      /* deleted lines are not history */
    w("\033[2J");
    for (int y = 0; y < 4; y++) ROW(y, "");
    w("\033[Habc\033[4h\033[HX\033[4lY");
    ROW(0, "XYbc");
    w("\r-\033[4b");
    ROW(0, "-----");
}
KTEST(vt_scroll_region)
{
    KEXPECT(open_vt(4, 5));
    w("a\r\nb\r\nc\r\nd\r\ne\033[2;4r");
    CURSOR(0, 0);
    w("\033[4;1H\n");
    ROW(0, "a");
    ROW(1, "c");
    ROW(2, "d");
    ROW(3, "");
    ROW(4, "e");
    w("\033[2;1H\033M");
    ROW(1, "");
    ROW(2, "c");
    KEXPECT_EQ(scrolled_count, 0);
    w("\033[?6h\033[1;1Hz\033[9;1Hy\033[?6l");
    ROW(1, "z");
    ROW(3, "y");
    w("\033[3;3r\033[5;1Hx\n");         /* invalid region is ignored */
    ROW(4, "x");
    w("\033[r\033[2S");
    ROW(0, "c");
    w("\033[2T");
    ROW(0, "");
    ROW(2, "c");
}
KTEST(vt_colors_and_attributes)
{
    KEXPECT(open_vt(20, 2));
    w("\033[1;31;44mA\033[38;5;200;48;2;1;2;3mB\033[38:2::10:20:30mC\033[0;7mD\033[mE\033[97;4:3mF\033[4:0mG");
    const struct vt_cell *c = vt_line(&vt, 0);
    KEXPECT(c[0].attr == VT_BOLD && c[0].fg == (VT_COLOR_INDEXED | 1) && c[0].bg == (VT_COLOR_INDEXED | 4));
    KEXPECT(c[1].fg == (VT_COLOR_INDEXED | 200) && c[1].bg == 0x010203);
    KEXPECT_EQ(c[2].fg, 0x0a141e);
    KEXPECT(c[3].attr == VT_INVERSE && c[3].fg == VT_COLOR_DEFAULT);
    KEXPECT(c[4].attr == 0 && c[5].attr == VT_UNDERLINE && c[5].fg == (VT_COLOR_INDEXED | 15));
    KEXPECT_EQ(c[6].attr, 0);
    uint32_t fg, bg;
    vt_cell_colors(&vt, &c[3], 0xffffff, 0x000000, &fg, &bg);
    KEXPECT(fg == 0 && bg == 0xffffff);
    vt_cell_colors(&vt, &c[0], 0, 0, &fg, &bg);
    KEXPECT(fg == vt_palette(9) && bg == vt_palette(4));
    w("\033[38;5;999m\033[38;2;1m\033[38mH");   /* malformed: ignored */
    KEXPECT_EQ(vt_line(&vt, 0)[7].fg, VT_COLOR_INDEXED | 15);
    KEXPECT(vt_palette(16) == 0 && vt_palette(231) == 0xffffff && vt_palette(232) == 0x080808);
    w("\033[41m\033[2K");               /* erasing keeps the background */
    KEXPECT_EQ(vt_line(&vt, 0)[3].bg, VT_COLOR_INDEXED | 1);
}
KTEST(vt_alternate_screen)
{
    KEXPECT(open_vt(8, 3));
    w("shell\033[?1049h");
    KEXPECT(vt.alternate);
    ROW(0, "");
    w("\033[Heditor\r\n\n\n\n");
    KEXPECT_EQ(scrolled_count, 0);
    w("\033[?1h\033[?25l\033[?2004h\033[?1000;1006h");
    KEXPECT(!(vt.modes & VT_MODE_CURSOR_VISIBLE) && (vt.modes & VT_MODE_APP_CURSOR));
    KEXPECT((vt.modes & VT_MODE_MOUSE_CLICK) && (vt.modes & VT_MODE_MOUSE_SGR));
    w("\033[?1049l");
    ROW(0, "shell");
    CURSOR(5, 0);
    w("\033c");
    ROW(0, "");
    KEXPECT_EQ(vt.modes, VT_MODE_AUTOWRAP | VT_MODE_CURSOR_VISIBLE);
}
KTEST(vt_utf8)
{
    KEXPECT(open_vt(12, 2));
    w("Її€\U0001F600|");
    const struct vt_cell *c = vt_line(&vt, 0);
    KEXPECT(c[0].ch == 0x407 && c[1].ch == 0x457 && c[2].ch == 0x20ac);
    KEXPECT(c[3].ch == 0x1f600 && (c[3].attr & VT_WIDE) && (c[4].attr & VT_WIDE_TAIL));
    KEXPECT(c[5].ch == '|');
    w("\033[1;5Hx");                    /* overwriting half erases the other */
    KEXPECT(vt_line(&vt, 0)[3].ch == ' ' && !(vt_line(&vt, 0)[3].attr & VT_WIDE));
    w("\033[2;1H\xc3(\xff\xe2\x82|\xc0\xaf\xed\xa0\x80");
    c = vt_line(&vt, 1);
    KEXPECT(c[0].ch == 0xfffd && c[1].ch == '(' && c[2].ch == 0xfffd && c[3].ch == 0xfffd);
    KEXPECT(c[4].ch == '|' && c[5].ch == 0xfffd && c[6].ch == 0xfffd && c[7].ch == 0xfffd);
    w("\033[He\xcc\x81z");              /* a combining accent takes no cell */
    KEXPECT(vt_line(&vt, 0)[1].ch == 'z');
}
KTEST(vt_strings_and_charsets)
{
    KEXPECT(open_vt(10, 2));
    w("\033]0;My title\a\033]2;Other\033\\ok");
    KEXPECT(!strcmp(vt.title, "Other"));
    ROW(0, "ok");
    w("\033P1;2qignored\033\\\033_x\033\\!\033]52;c;zzz\a");
    ROW(0, "ok!");
    w("\r\033(0lqk\033(Bq");
    KEXPECT(vt_line(&vt, 0)[0].ch == 0x250c && vt_line(&vt, 0)[1].ch == 0x2500);
    KEXPECT(vt_line(&vt, 0)[3].ch == 'q');
    w("\r\033[3\x18" "A\033[1\033[31mB\033[4 q");
    KEXPECT(vt_line(&vt, 0)[0].ch == 'A' && vt_line(&vt, 0)[1].ch == 'B');
    KEXPECT_EQ(vt.cursor_style, 4);
    w("\033[3g\r\tX");
    KEXPECT(vt_line(&vt, 0)[9].ch == 'X');
    w("\033#8");
    ROW(1, "EEEEEEEEEE");
}
KTEST(vt_resize_keeps_text)
{
    KEXPECT(open_vt(6, 4));
    w("1\r\n2\r\n3\r\nlonger");
    void *next = kmalloc(vt_memory_size(3, 2));
    KEXPECT(next != NULL);
    vt_resize(&vt, next, 3, 2);
    kfree(memory);
    memory = next;
    ROW(0, "3");
    ROW(1, "lon");
    CURSOR(2, 1);
    KEXPECT_EQ(scrolled_count, 2);
    next = kmalloc(vt_memory_size(10, 6));
    KEXPECT(next != NULL);
    vt_resize(&vt, next, 10, 6);
    kfree(memory);
    memory = next;
    ROW(1, "lon");
    w("\033[6;10H.");
    ROW(5, "         .");
}
KTEST(vt_survives_garbage)
{
    static const char alphabet[] = "\033\033[[;:?0123456789 !#()\a\b\t\n\r\\]PABCDEFGHIJKLMPSTXZ@`abcdefghilmnpqrsu"
                                   "\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80\xff\x80\x0e\x0f\x18w";
    static const int sizes[][2] = {{1, 1}, {2, 1}, {1, 3}, {3, 2}, {13, 7}, {80, 25}};
    u32 seed = 12345;
    for (size_t s = 0; s < ARRAY_SIZE(sizes); s++) {
        KEXPECT(open_vt(sizes[s][0], sizes[s][1]));
        for (int i = 0; i < 60000; i++) {
            seed = seed * 1103515245 + 12345;
            vt_write(&vt, &alphabet[(seed >> 16) % (sizeof(alphabet) - 1)], 1);
            KEXPECT(vt.cursor.x >= 0 && vt.cursor.x < vt.cols);
            KEXPECT(vt.cursor.y >= 0 && vt.cursor.y < vt.rows);
            KEXPECT(vt.top >= 0 && vt.top < vt.bottom && vt.bottom <= vt.rows);
        }
        for (int y = 0; y < vt.rows; y++)
            for (int x = 0; x < vt.cols; x++) {
                const struct vt_cell *c = &vt_line(&vt, y)[x];
                if (c->attr & VT_WIDE) KEXPECT(x + 1 < vt.cols && (c[1].attr & VT_WIDE_TAIL));
                if (c->attr & VT_WIDE_TAIL) KEXPECT(x > 0 && (c[-1].attr & VT_WIDE));
            }
    }
    kfree(memory);
    memory = NULL;
}
