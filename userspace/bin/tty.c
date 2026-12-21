/* tty - name of the terminal. */
#include <cmd.h>
#include <unistd.h>

static const char help[] =
    "Usage: tty [-s]\n"
    "Print the name of the terminal the input comes from.\n\n"
    "  -s  print nothing: status 0 for a terminal, 1 otherwise\n";

int main(int argc, char **argv)
{
    bool silent = false;
    cmd_usage_status = 2;
    cmd_init(argc, argv, help);
    while (cmd_getopt(argc, argv, "s", "silent:s quiet:s") != -1) silent = true;
    const char *name = isatty(0) ? ttyname(0) : NULL;
    if (!silent) puts(name ? name : isatty(0) ? "a terminal" : "not a tty");
    cmd_status = !isatty(0);
    return cmd_finish();
}
