/* printf - formatted output (the shell has the same one built in). */
#include <cmd.h>

static const char help[] =
    "Usage: printf format [argument...]\n"
    "Print the arguments as the format says; it is used again while there are\n"
    "arguments left.\n\n"
    "  %s text  %b text with escapes  %q quoted for the shell  %c character\n"
    "  %d %i %u %o %x %X integers     %f %e %g numbers         %% percent sign\n"
    "Escapes: \\n \\t \\r \\a \\b \\f \\v \\\\ \\033 \\x1b\n";

int main(int argc, char **argv)
{
    cmd_init(argc, argv, help);
    int status = cmd_printf(argc, argv);
    return cmd_finish() ? 1 : status;
}
