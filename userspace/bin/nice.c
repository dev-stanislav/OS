/* nice - run a program with another priority. */
#include <cmd.h>
#include <errno.h>
#include <sys/resource.h>
#include <unistd.h>

static const char help[] =
    "Usage: nice [-n N] [command [argument...]]\n"
    "Run a command with a changed priority, or print the current one.\n\n"
    "  -n N  add N (default 10): -20 is the highest priority, 19 the lowest;\n"
    "        only root can raise the priority\n";

int main(int argc, char **argv)
{
    int c;
    long long add = 10;
    bool given = false;
    cmd_usage_status = 125;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "+n:#", "adjustment:n")) != -1) {
        given = true;
        if (!cmd_number(cmd_optarg, -40, 40, &add)) cmd_usage("'%s' is not a number from -40 to 40", cmd_optarg);
    }
    errno = 0;
    int now = getpriority(PRIO_PROCESS, 0);
    if (now == -1 && errno) cmd_die(125, "cannot read the priority");
    if (cmd_optind >= argc) {
        if (given) cmd_usage("missing command");
        printf("%d\n", now);
        return cmd_finish();
    }
    int wanted = now + (int)add;
    wanted = wanted < -20 ? -20 : wanted > 19 ? 19 : wanted;
    if (setpriority(PRIO_PROCESS, 0, wanted)) cmd_err("cannot set the priority");
    execvp(argv[cmd_optind], argv + cmd_optind);
    cmd_die(errno == ENOENT ? 127 : 126, "%s", argv[cmd_optind]);
}
