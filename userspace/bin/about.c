/* about - version and licence of MiniOS. */
#include <cmd.h>
#include <minios.h>

static const char help[] =
    "Usage: about\n"
    "Print the version of MiniOS and where to find more.\n";

int main(int argc, char **argv)
{
    struct si_system s;
    cmd_init(argc, argv, help);
    if (argc > 1) cmd_usage("no arguments are possible");
    if (minios_sysinfo(SYSINFO_SYSTEM, &s, sizeof(s), 0) < (ssize_t)sizeof(s)) cmd_die(1, "no system information");
    printf("%s %s (%s) for %s\n", s.os_name, s.version, s.build, s.arch);
    puts("An independent operating system: its own kernel, drivers, C library,\n"
         "graphics and desktop, written from scratch.\n");
    puts("help       lists the commands, COMMAND --help explains one\n"
         "minifetch  shows this computer\n"
         "dmesg      shows the messages of the kernel");
    return cmd_finish();
}
