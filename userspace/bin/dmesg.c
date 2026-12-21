/* dmesg - messages of the kernel. */
#include <cmd.h>
#include <minios.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: dmesg [-n N]\n"
    "Print the messages of the kernel since the start (the newest ones, if there\n"
    "were very many).\n\n"
    "  -n N  only the last N lines\n";

int main(int argc, char **argv)
{
    int c;
    long long lines = -1;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "n:#", "lines:n")) != -1)
        if (!cmd_number(cmd_optarg, 0, 1 << 30, &lines)) cmd_usage("-n needs a number");
    size_t size = 1 << 20;
    char *text = cmd_alloc(size + 1);
    ssize_t n = minios_klog_read(text, size);
    if (n < 0) cmd_die(1, "cannot read the kernel log");
    if ((size_t)n > size) n = (ssize_t)size;
    const char *s = text, *end = text + n;
    if (lines >= 0) {
        s = end;
        if (s > text && s[-1] == '\n') s--;
        for (; s > text && lines > 0; s--) if (s[-1] == '\n' && !--lines) break;
        if (!lines && s == end - 1) s = end;
    }
    while (s < end) {
        const char *stop = memchr(s, '\n', end - s);
        if (!stop) stop = end;
        cmd_print_safe(stdout, s, stop - s);
        putchar('\n');
        s = stop + 1;
    }
    free(text);
    return cmd_finish();
}
