/* reset - repair a terminal after a program left it in a strange state. */
#include <cmd.h>
#include <termios.h>
#include <unistd.h>

static const char help[] =
    "Usage: reset\n"
    "Bring the terminal back to its normal state and empty the screen.\n";

int main(int argc, char **argv)
{
    struct termios t;
    cmd_init(argc, argv, help);
    if (tcgetattr(0, &t)) cmd_die(1, "terminal");
    t.c_iflag = (t.c_iflag | ICRNL | IXON) & ~(tcflag_t)(INLCR | IGNCR | ISTRIP);
    t.c_oflag |= OPOST | ONLCR;
    t.c_lflag |= ISIG | ICANON | ECHO | ECHOE | ECHOK | IEXTEN;
    t.c_cc[VINTR] = 3, t.c_cc[VQUIT] = 28, t.c_cc[VERASE] = 127, t.c_cc[VKILL] = 21, t.c_cc[VEOF] = 4;
    t.c_cc[VSUSP] = 26, t.c_cc[VSTART] = 17, t.c_cc[VSTOP] = 19, t.c_cc[VWERASE] = 23, t.c_cc[VLNEXT] = 22;
    t.c_cc[VMIN] = 1, t.c_cc[VTIME] = 0;
    if (tcsetattr(0, TCSANOW, &t)) cmd_err("terminal");
    /* Main screen, cursor on, no mouse or paste reports, default colours. */
    fputs("\033[?1049l\033[?25h\033[?1000l\033[?2004l\033[r\033[0m\033c\033[H\033[2J\033[3J", stdout);
    return cmd_finish();
}
