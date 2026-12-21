/* uname - name and version of the system. */
#include <cmd.h>
#include <sys/utsname.h>

static const char help[] =
    "Usage: uname [-asnrvm]\n"
    "Print information about the system (by default the name).\n\n"
    "  -a  everything   -s  system name   -n  host name   -r  version\n"
    "  -v  build        -m  machine architecture\n";

int main(int argc, char **argv)
{
    int c;
    struct utsname u;
    bool show[5] = {false};
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "asnrvmpo", "all:a kernel-name:s nodename:n kernel-release:r kernel-version:v "
                           "machine:m operating-system:o")) != -1) {
        for (int i = 0; i < 5; i++) if (c == 'a' || c == "snrvm"[i]) show[i] = true;
        if (c == 'p') show[4] = true;
        if (c == 'o') show[0] = true;
    }
    if (cmd_optind < argc) cmd_usage("too many arguments");
    if (uname(&u)) cmd_die(1, "uname");
    if (!show[0] && !show[1] && !show[2] && !show[3] && !show[4]) show[0] = true;
    const char *text[5] = {u.sysname, u.nodename, u.release, u.version, u.machine};
    bool first = true;
    for (int i = 0; i < 5; i++) {
        if (!show[i]) continue;
        printf("%s%s", first ? "" : " ", text[i]);
        first = false;
    }
    putchar('\n');
    return cmd_finish();
}
