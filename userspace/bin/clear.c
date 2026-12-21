/* clear - empty the screen. */
#include <cmd.h>

static const char help[] =
    "Usage: clear\n"
    "Empty the screen of the terminal and its history.\n";

int main(int argc, char **argv)
{
    cmd_init(argc, argv, help);
    if (argc > 1) cmd_usage("no arguments are possible");
    fputs("\033[H\033[2J\033[3J", stdout);
    return cmd_finish();
}
