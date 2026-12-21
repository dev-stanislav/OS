/* stty - settings of the terminal. */
#include <cmd.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

static const char help[] =
    "Usage: stty [-a]\n"
    "       stty size | sane | raw | cooked\n"
    "       stty [-]SETTING... | rows N | cols N | NAME KEY\n"
    "Show or change the settings of the terminal.\n\n"
    "Settings, with - in front to switch them off: echo echoe echok echonl\n"
    "echoctl icanon isig iexten noflsh tostop icrnl inlcr igncr istrip ixon\n"
    "iutf8 opost onlcr.  Keys, for example \"stty erase ^H\": intr quit erase kill\n"
    "eof susp start stop werase lnext.\n";

static const struct { const char *name; int field; tcflag_t bit; } flags[] = {
    {"echo", 3, ECHO}, {"echoe", 3, ECHOE}, {"echok", 3, ECHOK}, {"echonl", 3, ECHONL}, {"echoctl", 3, ECHOCTL},
    {"icanon", 3, ICANON}, {"isig", 3, ISIG}, {"iexten", 3, IEXTEN}, {"noflsh", 3, NOFLSH}, {"tostop", 3, TOSTOP},
    {"icrnl", 0, ICRNL}, {"inlcr", 0, INLCR}, {"igncr", 0, IGNCR}, {"istrip", 0, ISTRIP}, {"ixon", 0, IXON},
    {"iutf8", 0, IUTF8}, {"opost", 1, OPOST}, {"onlcr", 1, ONLCR},
};
static const struct { const char *name; int index; cc_t sane; } keys[] = {
    {"intr", VINTR, 3}, {"quit", VQUIT, 28}, {"erase", VERASE, 127}, {"kill", VKILL, 21}, {"eof", VEOF, 4},
    {"susp", VSUSP, 26}, {"start", VSTART, 17}, {"stop", VSTOP, 19}, {"werase", VWERASE, 23}, {"lnext", VLNEXT, 22},
};

static tcflag_t *field(struct termios *t, int i)
{
    return i == 0 ? &t->c_iflag : i == 1 ? &t->c_oflag : &t->c_lflag;
}

static void print_key(cc_t c)
{
    if (!c) fputs("undef", stdout);
    else if (c == 127) fputs("^?", stdout);
    else if (c < 32) printf("^%c", c + 64);
    else printf("%c", c);
}

static void show(struct termios *t, const struct winsize *w)
{
    printf("rows %d; columns %d;\n", w->ws_row, w->ws_col);
    for (size_t i = 0; i < CMD_COUNT(keys); i++) {
        printf("%s = ", keys[i].name);
        print_key(t->c_cc[keys[i].index]);
        fputs(i + 1 < CMD_COUNT(keys) ? "; " : ";\n", stdout);
    }
    for (size_t i = 0; i < CMD_COUNT(flags); i++)
        printf("%s%s%s", *field(t, flags[i].field) & flags[i].bit ? "" : "-", flags[i].name, i % 9 == 8 ? "\n" : " ");
    if (CMD_COUNT(flags) % 9) putchar('\n');
}

static void sane(struct termios *t)
{
    t->c_iflag = (t->c_iflag | ICRNL | IXON) & ~(tcflag_t)(INLCR | IGNCR | ISTRIP);
    t->c_oflag |= OPOST | ONLCR;
    t->c_lflag = (t->c_lflag | ISIG | ICANON | ECHO | ECHOE | ECHOK | IEXTEN) & ~(tcflag_t)(ECHONL | NOFLSH | TOSTOP);
    t->c_cc[VMIN] = 1;
    t->c_cc[VTIME] = 0;
    for (size_t i = 0; i < CMD_COUNT(keys); i++) t->c_cc[keys[i].index] = keys[i].sane;
}

int main(int argc, char **argv)
{
    struct termios t;
    struct winsize w = {0};
    bool changed = false;
    cmd_init(argc, argv, help);
    if (tcgetattr(0, &t)) cmd_die(1, "standard input");
    ioctl(0, TIOCGWINSZ, &w);
    if (argc < 2 || !strcmp(argv[1], "-a")) return show(&t, &w), cmd_finish();
    for (int i = 1; i < argc; i++) {
        const char *s = argv[i];
        long long n;
        bool on = *s != '-';
        size_t k;
        if (!strcmp(s, "size")) printf("%d %d\n", w.ws_row, w.ws_col);
        else if (!strcmp(s, "sane") || !strcmp(s, "cooked") || !strcmp(s, "-raw")) sane(&t), changed = true;
        else if (!strcmp(s, "raw")) {
            t.c_iflag &= ~(tcflag_t)(ICRNL | INLCR | IGNCR | IXON | ISTRIP);
            t.c_oflag &= ~(tcflag_t)OPOST;
            t.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG | IEXTEN);
            t.c_cc[VMIN] = 1, t.c_cc[VTIME] = 0;
            changed = true;
        } else if (!strcmp(s, "rows") || !strcmp(s, "cols") || !strcmp(s, "columns")) {
            if (i + 1 == argc || !cmd_number(argv[++i], 1, 1000, &n)) cmd_usage("%s needs a number", s);
            if (*s == 'r') w.ws_row = (unsigned short)n;
            else w.ws_col = (unsigned short)n;
            if (ioctl(0, TIOCSWINSZ, &w)) cmd_err("cannot change the size");
        } else {
            for (k = 0; k < CMD_COUNT(flags) && strcmp(flags[k].name, s + !on); k++) {}
            if (k < CMD_COUNT(flags)) {
                tcflag_t *f = field(&t, flags[k].field);
                *f = on ? *f | flags[k].bit : *f & ~flags[k].bit;
                changed = true;
                continue;
            }
            for (k = 0; k < CMD_COUNT(keys) && strcmp(keys[k].name, s); k++) {}
            if (k == CMD_COUNT(keys)) cmd_usage("unknown setting '%s'", s);
            const char *key = i + 1 < argc ? argv[++i] : "";
            cc_t value = (cc_t)key[0];
            if (key[0] == '^' && key[1]) value = key[1] == '?' ? 127 : key[1] == '-' ? 0 : key[1] & 31;
            else if (!strcmp(key, "undef")) value = 0;
            else if (!key[0] || key[1]) cmd_usage("%s needs a key such as ^C", s);
            t.c_cc[keys[k].index] = value;
            changed = true;
        }
    }
    if (changed && tcsetattr(0, TCSADRAIN, &t)) cmd_die(1, "standard input");
    return cmd_finish();
}
