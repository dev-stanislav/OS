/* service - control the services of init. */
#include <cmd.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: service [list]\n"
    "       service status|start|stop|restart NAME...\n"
    "       service reload        read /System/Config/services again\n"
    "Show and control the background programs that init supervises.  Changes\n"
    "need root and last until the next start.\n";

static int fd;

static void connect_init(void)
{
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    const char *path = getenv("INIT_SOCKET");           /* for tests */
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", path ? path : "/Temporary/run/init.sock");
    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    struct timeval limit = {.tv_sec = 10};
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof(a))) cmd_die(1, "cannot reach init");
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
}

static void print_time(long long s)
{
    if (s >= 86400) printf("%lldd %02lldh", s / 86400, s / 3600 % 24);
    else if (s >= 3600) printf("%lldh %02lldm", s / 3600, s / 60 % 60);
    else printf("%lldm %02llds", s / 60, s % 60);
}

/* Sends a request and prints the services in the answer.  Returns the state
 * of the last one ("" if there was none). */
static const char *request(const char *verb, const char *name, bool print)
{
    static char state[24];
    char text[300];
    snprintf(text, sizeof(text), "%s%s%s", verb, name ? " " : "", name ? name : "");
    if (send(fd, text, strlen(text), MSG_NOSIGNAL) < 0) cmd_die(1, "cannot reach init");
    state[0] = 0;
    for (;;) {
        char service[40], end[80] = "";
        int pid = 0, restarts = 0;
        long long seconds = 0;
        ssize_t n = recv(fd, text, sizeof(text) - 1, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) cmd_diex(1, "init does not answer");
        text[n] = 0;
        if (!strcmp(text, "ok")) return state;
        if (!strncmp(text, "error ", 6)) {
            cmd_errx("%s%s%s", name ? name : "", name ? ": " : "", text + 6);
            return "error";
        }
        if (sscanf(text, "service %39s %23s %d %lld %d %79[^\n]", service, state, &pid, &seconds, &restarts, end) < 5) continue;
        if (!print) continue;
        printf("%-16s %-9s ", service, state);
        if (pid) {
            printf("%6d  ", pid);
            print_time(seconds);
        } else {
            printf("%6s  %s", "-", strcmp(end, "-") ? end : "");
        }
        if (restarts) printf("  (%d restart%s)", restarts, restarts == 1 ? "" : "s");
        putchar('\n');
    }
}

int main(int argc, char **argv)
{
    cmd_init(argc, argv, help);
    cmd_getopt(argc, argv, "+", "");
    const char *verb = cmd_optind < argc ? argv[cmd_optind++] : "list";
    bool list = !strcmp(verb, "list"), reload = !strcmp(verb, "reload"), status = !strcmp(verb, "status");
    bool stop = !strcmp(verb, "stop"), restart = !strcmp(verb, "restart");
    if (!list && !reload && !status && !stop && !restart && strcmp(verb, "start")) cmd_usage("unknown action '%s'", verb);
    if ((list || reload) != (cmd_optind == argc)) cmd_usage(cmd_optind == argc ? "missing service name" : "too many arguments");
    connect_init();
    if (list) printf("%-16s %-9s %6s  %s\n", "SERVICE", "STATE", "PID", "TIME");
    if (list || reload) request(verb, NULL, true);
    for (; cmd_optind < argc; cmd_optind++) {
        const char *name = argv[cmd_optind], *state = request(verb, name, status);
        if (!strcmp(state, "error") || status || (!stop && !restart)) continue;
        /* Init answers at once; wait for the result, it takes at most 5 s. */
        for (int i = 0; i < 140; i++) {
            state = request("status", name, false);
            if (strcmp(state, "stopping")) break;
            nanosleep(&(struct timespec){.tv_nsec = 50000000}, NULL);
        }
        if (stop ? !strcmp(state, "running") : strcmp(state, "running") != 0) cmd_errx("%s is %s", name, state);
    }
    return cmd_finish();
}
