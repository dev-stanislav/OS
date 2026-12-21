/* cat - print files one after another. */
#include <cmd.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: cat [-nbsvET] [file...]\n"
    "Print files (or standard input, also as \"-\") one after another.\n\n"
    "  -n  number lines                -s  squeeze repeated empty lines\n"
    "  -b  number lines with text      -v  show control characters as ^X\n"
    "  -E  show line ends as $         -T  show tabs as ^I\n";

static bool number, number_text, squeeze, visible, show_ends, show_tabs;

static void show(int c)
{
    if (c == '\t' && show_tabs) fputs("^I", stdout);
    else if (visible && c != '\t' && (c < 32 || c == 127)) printf("^%c", c ^ 64);
    else if (visible && c >= 128) {
        /* UTF-8 stays readable; the M- notation is for other bytes. */
        putchar(c);
    } else putchar(c);
}

static void decorated(FILE *f)
{
    static long line;
    static bool start = true;
    static int blank;
    int c;
    while ((c = getc(f)) != EOF) {
        if (start) {
            blank = c == '\n' ? blank + 1 : 0;
            if (squeeze && blank > 1) continue;
            if (number_text ? c != '\n' : number) printf("%6ld\t", ++line);
        }
        start = c == '\n';
        if (start) {
            if (show_ends) putchar('$');
            putchar('\n');
        } else {
            show(c);
        }
    }
}

int main(int argc, char **argv)
{
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "nbsvETAetu", "number:n number-nonblank:b squeeze-blank:s "
                           "show-nonprinting:v show-ends:E show-tabs:T show-all:A")) != -1) {
        if (c == 'n') number = true;
        if (c == 'b') number_text = true;
        if (c == 's') squeeze = true;
        if (strchr("vAet", c)) visible = true;
        if (strchr("EAe", c)) show_ends = true;
        if (strchr("TAt", c)) show_tabs = true;
    }
    bool plain = !(number || number_text || squeeze || visible || show_ends || show_tabs);
    static char *stdin_only[] = {"-", NULL};
    for (char **p = cmd_optind < argc ? argv + cmd_optind : stdin_only; *p; p++) {
        if (!plain) {
            FILE *f = cmd_open(*p);
            if (!f) continue;
            decorated(f);
            cmd_close(f, *p);
            continue;
        }
        /* Unbuffered, so that "cat" on a terminal or a pipe answers at once. */
        bool in = !strcmp(*p, "-");
        int fd = in ? 0 : open(*p, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            cmd_err("%s", *p);
            continue;
        }
        cmd_copy_data(fd, 1, *p, "write error");
        if (!in) close(fd);
    }
    return cmd_finish();
}
