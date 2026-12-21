/* Terminal size, raw mode and key decoding (xterm/VT sequences, UTF-8). */
#include <cmd.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

bool cmd_term_size(int *rows, int *cols)
{
    struct winsize ws = {0};
    *rows = 24;
    *cols = 80;
    for (int fd = 1; fd >= 0; fd--)
        if (!ioctl(fd, TIOCGWINSZ, &ws) && ws.ws_col && ws.ws_row) {
            *rows = ws.ws_row;
            *cols = ws.ws_col;
            return true;
        }
    return false;
}

bool cmd_want_color(FILE *out)
{
    const char *term = getenv("TERM");
    return isatty(fileno(out)) && term && *term && strcmp(term, "dumb") && !getenv("NO_COLOR");
}

static struct termios saved;
static int raw_fd = -1;

bool cmd_raw_begin(int fd)
{
    if (raw_fd >= 0) return true;
    if (tcgetattr(fd, &saved)) return false;
    struct termios raw = saved;
    raw.c_iflag &= ~(tcflag_t)(ICRNL | INLCR | IGNCR | IXON);
    raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG | IEXTEN);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSADRAIN, &raw)) return false;
    raw_fd = fd;
    return true;
}

void cmd_raw_end(void)
{
    if (raw_fd < 0) return;
    tcsetattr(raw_fd, TCSADRAIN, &saved);
    raw_fd = -1;
}

static unsigned char queue[256];
static size_t queue_pos, queue_len;

static bool wait_input(int fd, int timeout_ms, bool *interrupted)
{
    struct pollfd p = {.fd = fd, .events = POLLIN};
    int n = poll(&p, 1, timeout_ms);
    if (n < 0 && errno == EINTR) *interrupted = true;
    return n > 0;
}

/* The next byte, KEY_NONE after the timeout, KEY_EOF or KEY_RESIZE. */
static int next_byte(int fd, int timeout_ms)
{
    if (queue_pos < queue_len) return queue[queue_pos++];
    bool interrupted = false;
    if (!wait_input(fd, timeout_ms, &interrupted)) return interrupted ? KEY_RESIZE : KEY_NONE;
    ssize_t n = read(fd, queue, sizeof(queue));
    if (n < 0 && errno == EINTR) return KEY_RESIZE;
    if (n < 0 && errno == EAGAIN) return KEY_NONE;
    if (n <= 0) return KEY_EOF;
    queue_pos = 1;
    queue_len = n;
    return queue[0];
}

bool cmd_key_pending(int fd)
{
    bool ignored = false;
    return queue_pos < queue_len || wait_input(fd, 0, &ignored);
}

static int csi_key(int final, const int *arg, int count)
{
    bool ctrl = count > 1 && (arg[1] == 5 || arg[1] == 3);      /* ctrl or alt */
    switch (final) {
    case 'A': return KEY_UP;
    case 'B': return KEY_DOWN;
    case 'C': return ctrl ? KEY_WORD_RIGHT : KEY_RIGHT;
    case 'D': return ctrl ? KEY_WORD_LEFT : KEY_LEFT;
    case 'H': return ctrl ? KEY_CTRL_HOME : KEY_HOME;
    case 'F': return ctrl ? KEY_CTRL_END : KEY_END;
    case 'P': return KEY_F1;
    case '~':
        switch (arg[0]) {
        case 1: case 7: return ctrl ? KEY_CTRL_HOME : KEY_HOME;
        case 4: case 8: return ctrl ? KEY_CTRL_END : KEY_END;
        case 2: return KEY_INS;
        case 3: return KEY_DEL;
        case 5: return KEY_PGUP;
        case 6: return KEY_PGDN;
        case 11: return KEY_F1;
        case 200: return KEY_PASTE_BEGIN;
        case 201: return KEY_PASTE_END;
        }
    }
    return KEY_UNKNOWN;
}

int cmd_read_key(int fd, int timeout_ms)
{
    /* After ESC the rest of a sequence follows at once; a human does not. */
    enum { ESCAPE_MS = 60 };
    int c = next_byte(fd, timeout_ms);
    if (c < 0 || c >= 0x100) return c;
    if (c == 0x1b) {
        c = next_byte(fd, ESCAPE_MS);
        if (c < 0 || c >= 0x100) return 0x1b;
        if (c == '[' || c == 'O') {
            int arg[4] = {0}, count = 1, b;
            bool ss3 = c == 'O';
            for (int length = 0; length < 32; length++) {
                b = next_byte(fd, ESCAPE_MS);
                if (b < 0 || b >= 0x100) return length ? KEY_UNKNOWN : KEY_ALT + c;
                if (b >= '0' && b <= '9') {
                    if (arg[count - 1] < 10000) arg[count - 1] = arg[count - 1] * 10 + (b - '0');
                } else if (b == ';') {
                    if (count < 4) count++;
                } else if (b == '[' && length == 0) {   /* Linux console F1-F5 */
                    b = next_byte(fd, ESCAPE_MS);
                    return b == 'A' ? KEY_F1 : KEY_UNKNOWN;
                } else if (b >= 0x40 && b < 0x7f) {
                    if (ss3 && b == 'P') return KEY_F1;
                    return csi_key(b, arg, count);
                }
            }
            return KEY_UNKNOWN;
        }
        if (c == 0x1b) return 0x1b;
        return c < 0x80 ? KEY_ALT + c : KEY_UNKNOWN;
    }
    if (c < 0x80) return c;
    /* Collect a UTF-8 character; wrong continuation bytes are left queued. */
    char bytes[4] = {(char)c};
    int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0, n = 1;
    while (n <= extra) {
        int b = next_byte(fd, ESCAPE_MS);
        if (b < 0 || b >= 0x100) break;
        if ((b & 0xc0) != 0x80) {
            queue_pos--;
            break;
        }
        bytes[n++] = (char)b;
    }
    const char *p = bytes;
    return (int)cmd_utf8_next(&p, bytes + n);
}
