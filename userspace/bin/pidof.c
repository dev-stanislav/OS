/* pidof - process numbers of a program. */
#include <cmd.h>
#include <minios.h>
#include <string.h>

static const char help[] =
    "Usage: pidof [-s] NAME...\n"
    "Print the numbers of the processes with this name, the newest first.\n\n"
    "  -s  only one number\n";

int main(int argc, char **argv)
{
    bool single = false, found = false;
    size_t n = 0;
    cmd_init(argc, argv, help);
    while (cmd_getopt(argc, argv, "s", "single-shot:s") != -1) single = true;
    if (cmd_optind == argc) cmd_usage("missing name");
    struct si_proc *list = minios_sysinfo_list(SYSINFO_PROCS, sizeof(*list), 0, &n);
    if (!list) cmd_die(1, "no process information");
    for (int i = cmd_optind; i < argc; i++)
        for (size_t k = n; k-- > 0 && !(single && found);) {
            if (strncmp(list[k].name, cmd_basename(argv[i]), sizeof(list[k].name))) continue;
            printf("%s%d", found ? " " : "", (int)list[k].pid);
            found = true;
        }
    if (found) putchar('\n');
    cmd_status = !found;
    return cmd_finish();
}
