/* printenv - print environment variables. */
#include <cmd.h>
#include <stdlib.h>

static const char help[] =
    "Usage: printenv [name...]\n"
    "Print the values of variables, or the whole environment.\n\n"
    "Exit status: 1 if a variable does not exist.\n";

extern char **environ;

int main(int argc, char **argv)
{
    cmd_init(argc, argv, help);
    if (argc < 2) for (char **e = environ; *e; e++) puts(*e);
    for (int i = 1; i < argc; i++) {
        const char *value = getenv(argv[i]);
        if (value) puts(value);
        else cmd_status = 1;
    }
    return cmd_finish();
}
