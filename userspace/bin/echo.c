/* echo - print the arguments (the shell has the same one built in). */
#include <cmd.h>

int main(int argc, char **argv)
{
    cmd_init(1, argv, "");
    int status = cmd_echo(argc, argv);
    return cmd_finish() ? 1 : status;
}
