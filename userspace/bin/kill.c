/* kill, killall - send signals. */
#include <cmd.h>
#include <ctype.h>
#include <minios.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char help_kill[] =
    "Usage: kill [-s SIGNAL | -SIGNAL] PID...\n"
    "       kill -l\n"
    "Send a signal (TERM: please end) to processes; -PID means a process group.\n"
    "-l lists the signals.  KILL (9) cannot be ignored.\n";
static const char help_killall[] =
    "Usage: killall [-s SIGNAL | -SIGNAL] [-q] NAME...\n"
    "Send a signal (TERM: please end) to all processes with this name.\n\n"
    "  -q  no message if there is none   -l  list the signals\n";

int main(int argc, char **argv)
{
    int sig = SIGTERM, i = 1;
    bool by_name = !strcmp(cmd_basename(argv[0]), "killall"), quiet = false;
    cmd_init(argc, argv, by_name ? help_killall : help_kill);
    /* Not cmd_getopt(): "-9", "-TERM" and the group "-123". */
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *s = argv[i] + 1;
        if (!strcmp(s, "-")) {
            i++;
            break;
        }
        if (!strcmp(s, "l")) {
            for (int k = 1; k < 32; k++) if (cmd_signal_name(k)) printf("%2d %s\n", k, cmd_signal_name(k));
            return cmd_finish();
        }
        if (by_name && !strcmp(s, "q")) {
            quiet = true;
            continue;
        }
        if (*s == 's' && !islower((unsigned char)s[1])) {
            s = s[1] ? s + 1 : i + 1 < argc ? argv[++i] : "";
        } else if (i > 1 && isdigit((unsigned char)*s)) {
            break;                                      /* a group after the signal */
        }
        if ((sig = cmd_signal_number(s)) < 0) cmd_usage("unknown signal '%s'", s);
    }
    if (i == argc) cmd_usage(by_name ? "missing name" : "missing process number");
    size_t n = 0;
    struct si_proc *list = by_name ? minios_sysinfo_list(SYSINFO_PROCS, sizeof(*list), 0, &n) : NULL;
    if (by_name && !list) cmd_die(1, "no process information");
    for (; i < argc; i++) {
        long long pid;
        bool found = false;
        if (!by_name) {
            if (!cmd_number(argv[i], -(1 << 30), 1 << 30, &pid)) cmd_errx("'%s' is not a process number", argv[i]);
            else if (kill((pid_t)pid, sig)) cmd_err("%s", argv[i]);
            continue;
        }
        for (size_t k = 0; k < n; k++) {
            if (strncmp(list[k].name, argv[i], sizeof(list[k].name)) || list[k].pid == getpid() || list[k].pid == 1) continue;
            found = true;
            if (kill(list[k].pid, sig)) cmd_err("%s (%d)", argv[i], (int)list[k].pid);
        }
        if (!found) {
            if (!quiet) cmd_errx("%s: no such process", argv[i]);
            cmd_status = 1;
        }
    }
    free(list);
    return cmd_finish();
}
