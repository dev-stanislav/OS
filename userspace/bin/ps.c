/* ps - list processes. */
#include <cmd.h>
#include <minios.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: ps [-e] [-f | -l] [-u USER] [-p PID,...]\n"
    "       ps aux\n"
    "List processes, by default those of this session.\n\n"
    "  -e, -A   all processes        -f  parent, start time and more\n"
    "  -u USER  only those of USER   -l  groups, priority and memory\n"
    "  -p PID   only these           aux  all, with processor and memory use\n\n"
    "STAT: R running, S sleeping, D waiting for a device, T stopped, Z ended;\n"
    "< and N mean a high or low priority, s the leader of a session.\n";

static struct si_system sys;

static void print_start(const struct si_proc *p)
{
    char text[16];
    time_t start = (time_t)sys.boot_time + (time_t)(p->start_ns / 1000000000), now = time(NULL);
    strftime(text, sizeof(text), now - start < 86400 ? "%H:%M" : "%b%d", localtime(&start));
    printf("%5s ", text);
}

static void print_time(const struct si_proc *p)
{
    long long s = (long long)((p->user_ns + p->system_ns) / 1000000000);
    printf("%4lld:%02lld ", s / 60, s % 60);
}

static void print_state(const struct si_proc *p)
{
    char text[8] = {p->state, 0};
    if (p->nice) strcat(text, p->nice < 0 ? "<" : "N");
    if (p->sid == p->pid) strcat(text, "s");
    if (p->threads > 1) strcat(text, "l");
    printf("%-4s ", text);
}

static void print_name(const struct si_proc *p)
{
    cmd_print_safe(stdout, p->name, strnlen(p->name, sizeof(p->name)));
    puts(p->state == 'Z' ? " <ended>" : "");
}

/* "1,2 3" */
static bool in_list(const char *list, int pid)
{
    for (const char *s = list; *s;) {
        char *end;
        long n = strtol(s, &end, 10);
        if (end == s || (*end && *end != ',' && *end != ' ')) cmd_usage("-p: '%s' is not a list of numbers", list);
        if (n == pid) return true;
        s = end + (*end != 0);
    }
    return false;
}

int main(int argc, char **argv)
{
    int c;
    bool all = false, full = false, longer = false, use = false, found = false;
    const char *user = NULL, *pids = NULL;
    cmd_init(argc, argv, help);
    if (argc > 1 && argv[1][0] != '-') {                /* "ps aux" */
        if (argv[1][strspn(argv[1], "aux")]) cmd_usage("unknown option '%s'", argv[1]);
        use = strchr(argv[1], 'u') != NULL;
        all = strpbrk(argv[1], "ax") != NULL;
        if (!all) user = cmd_uid_name(geteuid());
        argv++, argc--;
    }
    while ((c = cmd_getopt(argc, argv, "eAflu:p:", "")) != -1) {
        if (c == 'e' || c == 'A') all = true;
        if (c == 'f') full = true;
        if (c == 'l') longer = true;
        if (c == 'u') user = cmd_optarg;
        if (c == 'p') pids = cmd_optarg;
    }
    if (cmd_optind < argc) cmd_usage("unexpected '%s'", argv[cmd_optind]);
    struct cmd_user u = {0};
    long long number;
    if (user && !cmd_user_find(user, &u)) {
        if (!cmd_number(user, 0, 0xfffffffeLL, &number)) cmd_diex(1, "no user %s", user);
        u.uid = (uid_t)number;
    }
    size_t n = 0;
    struct si_memory memory = {0};
    struct si_proc *list = minios_sysinfo_list(SYSINFO_PROCS, sizeof(*list), 0, &n);
    if (!list || minios_sysinfo(SYSINFO_SYSTEM, &sys, sizeof(sys), 0) < (ssize_t)sizeof(sys))
        cmd_die(1, "no process information");
    minios_sysinfo(SYSINFO_MEMORY, &memory, sizeof(memory), 0);
    pid_t session = getsid(0);
    if (use) puts("USER       PID  %CPU %MEM    VSZ    RSS STAT START    TIME COMMAND");
    else if (full) puts("UID        PID  PPID START    TIME CMD");
    else if (longer) puts("S   UID   PID  PPID  PGID   SID  NI    VSZ    RSS FDS    TIME CMD");
    else puts("  PID STAT    TIME CMD");
    for (size_t i = 0; i < n; i++) {
        const struct si_proc *p = &list[i];
        if (pids ? !in_list(pids, p->pid) : user ? p->uid != u.uid : !all && p->sid != session) continue;
        found = true;
        if (use) {
            uint64_t alive = sys.uptime_ns > p->start_ns ? sys.uptime_ns - p->start_ns : 1;
            printf("%-8.8s %5d %5.1f %4.1f %6llu %6llu ", cmd_uid_name(p->uid), (int)p->pid,
                   100.0 * (p->user_ns + p->system_ns) / alive, memory.total ? 100.0 * p->rss / memory.total : 0,
                   (unsigned long long)p->vsize >> 10, (unsigned long long)p->rss >> 10);
            print_state(p);
            print_start(p);
        } else if (full) {
            printf("%-8.8s %5d %5d ", cmd_uid_name(p->uid), (int)p->pid, (int)p->ppid);
            print_start(p);
        } else if (longer) {
            printf("%c %5u %5d %5d %5d %5d %3d %6llu %6llu %3u ", p->state, p->uid, (int)p->pid, (int)p->ppid,
                   (int)p->pgid, (int)p->sid, p->nice, (unsigned long long)p->vsize >> 10,
                   (unsigned long long)p->rss >> 10, p->fds);
        } else {
            printf("%5d ", (int)p->pid);
            print_state(p);
        }
        print_time(p);
        print_name(p);
    }
    if (!found) cmd_status = 1;
    free(list);
    return cmd_finish();
}
