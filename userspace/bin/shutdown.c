/* shutdown, reboot, poweroff - stop the system through init. */
#include <cmd.h>
#include <errno.h>
#include <minios.h>
#include <minios/syscall.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static const char help_shutdown[] =
    "Usage: shutdown [-r | -h | -H] [now | +MINUTES | HH:MM]\n"
    "Stop all programs, write everything to the disk and switch off.\n\n"
    "  -r  restart   -h, -P  switch off (default)   -H  stop without switching off\n"
    "Without a time, or with \"now\", it happens at once; while waiting, Ctrl-C\n"
    "cancels it.\n";
static const char help_simple[] =
    "Usage: %s [-f]\n"
    "Stop all programs, write everything to the disk and %s.\n\n"
    "  -f  at once, without stopping programs: only when nothing else helps\n";

/* Asks init; it knows who we are and accepts administrators. */
static void ask_init(const char *request, int signal)
{
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    const char *path = getenv("INIT_SOCKET");           /* for tests */
    char answer[128];
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", path ? path : "/Temporary/run/init.sock");
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd >= 0 && !connect(fd, (struct sockaddr *)&a, sizeof(a)) &&
        send(fd, request, strlen(request), MSG_NOSIGNAL) > 0) {
        ssize_t n = recv(fd, answer, sizeof(answer) - 1, 0);
        if (n > 0) {
            answer[n] = 0;
            if (!strncmp(answer, "error ", 6)) cmd_diex(1, "%s", answer + 6);
            return;
        }
    }
    /* Only on MiniOS is process 1 our init: the tests on the build machine
     * must never signal the one of that machine. */
#ifdef __minios__
    if (!path && !kill(1, signal)) return;
#else
    (void)signal;
#endif
    cmd_die(1, "cannot reach init");
}

static void wait_until(const char *when)
{
    time_t now = time(NULL), then;
    long long minutes;
    struct timespec t;
    if (when[0] == '+' && cmd_number(when + 1, 0, 1 << 20, &minutes)) then = now + minutes * 60;
    else if (strchr(when, ':') && !strpbrk(when, " -") && cmd_parse_date(when, &t)) {
        then = t.tv_sec;
        if (then <= now) then += 86400;
    } else cmd_usage("'%s' is not a time", when);
    while ((now = time(NULL)) < then) {
        long long left = then - now;
        printf("\rin %lld:%02lld:%02lld ", left / 3600, left / 60 % 60, left % 60);
        fflush(stdout);
        sleep(1);
    }
    putchar('\n');
}

int main(int argc, char **argv)
{
    int c, action = 'h';
    bool force = false;
    char text[400];
    const char *name = cmd_basename(argv[0]);
    if (!strcmp(name, "shutdown")) {
        cmd_init(argc, argv, help_shutdown);
        while ((c = cmd_getopt(argc, argv, "rhPH", "reboot:r poweroff:P halt:H")) != -1) action = c == 'P' ? 'h' : c;
        if (argc - cmd_optind > 1) cmd_usage("too many arguments");
        if (cmd_optind < argc && strcmp(argv[cmd_optind], "now")) wait_until(argv[cmd_optind]);
    } else {
        action = !strcmp(name, "reboot") ? 'r' : 'h';
        snprintf(text, sizeof(text), help_simple, name, action == 'r' ? "restart" : "switch off");
        cmd_init(argc, argv, text);
        while ((c = cmd_getopt(argc, argv, "f", "force:f")) != -1) force = true;
        if (cmd_optind < argc) cmd_usage("too many arguments");
    }
    fflush(stdout);
    if (force) {
        if (geteuid()) cmd_diex(1, "only root can do this");
        sync();
        minios_reboot(action == 'r' ? REBOOT_RESTART : REBOOT_POWEROFF);
        cmd_die(1, "failed");
    }
    ask_init(action == 'r' ? "reboot" : action == 'H' ? "halt" : "poweroff",
             action == 'r' ? SIGINT : action == 'H' ? SIGUSR2 : SIGTERM);
    return 0;
}
