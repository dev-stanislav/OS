/* env - run a program with a changed environment. */
#include <cmd.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: env [-i] [-u NAME] [NAME=VALUE...] [command [argument...]]\n"
    "Run a command with changed variables, or print the environment.\n\n"
    "  -i  start with an empty environment   -u NAME  remove NAME\n"
    "  -0  end lines with a zero byte\n";

extern char **environ;

int main(int argc, char **argv)
{
    int c;
    char end = '\n';
    static char *nothing[] = {NULL};
    cmd_usage_status = 125;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "+iu:0", "ignore-environment:i unset:u null:0")) != -1) {
        if (c == 'i') environ = nothing;
        if (c == 'u' && unsetenv(cmd_optarg)) cmd_die(125, "%s", cmd_optarg);
        if (c == '0') end = 0;
    }
    if (cmd_optind < argc && !strcmp(argv[cmd_optind], "-")) environ = nothing, cmd_optind++;
    for (; cmd_optind < argc && strchr(argv[cmd_optind], '='); cmd_optind++) {
        char *value = strchr(argv[cmd_optind], '=');
        *value++ = 0;
        if (setenv(argv[cmd_optind], value, 1)) cmd_die(125, "%s", argv[cmd_optind]);
    }
    if (cmd_optind < argc) {
        execvp(argv[cmd_optind], argv + cmd_optind);
        cmd_die(errno == ENOENT ? 127 : 126, "%s", argv[cmd_optind]);
    }
    for (char **e = environ; *e; e++) printf("%s%c", *e, end);
    return cmd_finish();
}
