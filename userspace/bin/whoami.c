/* whoami - name of the current user. */
#include <cmd.h>
#include <unistd.h>

static const char help[] =
    "Usage: whoami\n"
    "Print the name of the user whose rights are in effect.\n";

int main(int argc, char **argv)
{
    cmd_init(argc, argv, help);
    if (argc > 1) cmd_usage("no arguments are possible");
    puts(cmd_uid_name(geteuid()));
    return cmd_finish();
}
