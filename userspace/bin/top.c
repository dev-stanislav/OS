/* top - watch the processes. */
#include <cmd.h>
#include <errno.h>
#include <minios.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: top [-d SECONDS] [-n TIMES] [-b]\n"
    "Show the processes that use the processor, again and again.\n\n"
    "  -d SECONDS  pause (2)   -n TIMES  stop after TIMES screens\n"
    "  -b          plain text for files and pipes (also used without a terminal)\n\n"
    "Keys: q quit, space now, P by processor, M by memory, T by time, N by number,\n"
    "k end a process, r change a priority, d change the pause.\n";

struct row {
    struct si_proc p;
    double load;                /* percent since the last screen */
};
static struct si_proc *before;
static size_t before_count;
static struct si_cpu last_cpu;
static uint64_t last_uptime;
static char order = 'P';
static double pause_time = 2;
static bool batch;

static int compare(const void *pa, const void *pb)
{
    const struct row *a = pa, *b = pb;
    double d = 0;
    if (order == 'P') d = b->load - a->load;
    if (order == 'M') d = (double)b->p.rss - (double)a->p.rss;
    if (order == 'T') d = (double)(b->p.user_ns + b->p.system_ns) - (double)(a->p.user_ns + a->p.system_ns);
    return d > 0 ? 1 : d < 0 ? -1 : (a->p.pid > b->p.pid) - (a->p.pid < b->p.pid);
}

static double percent(uint64_t part, uint64_t whole)
{
    return whole ? 100.0 * (double)part / (double)whole : 0;
}

/* One line of the screen; the rest of the old line is erased. */
static void end_line(int *left)
{
    fputs(batch ? "\n" : "\033[K\r\n", stdout);
    --*left;
}

static void draw(const char *message)
{
    struct si_system sys;
    struct si_memory m;
    struct si_cpu cpu;
    int rows = 0, cols = 0;
    size_t n = 0;
    char text[40], a[16], b[16], c[16];
    time_t now = time(NULL);
    if (minios_sysinfo(SYSINFO_SYSTEM, &sys, sizeof(sys), 0) < (ssize_t)sizeof(sys) ||
        minios_sysinfo(SYSINFO_MEMORY, &m, sizeof(m), 0) < (ssize_t)sizeof(m) ||
        minios_sysinfo(SYSINFO_CPU, &cpu, sizeof(cpu), 0) < (ssize_t)sizeof(cpu)) {
        cmd_raw_end();
        cmd_die(1, "no system information");
    }
    struct si_proc *p = minios_sysinfo_list(SYSINFO_PROCS, sizeof(*p), 0, &n);
    struct row *row = cmd_alloc((n + 1) * sizeof(*row));
    uint64_t period = sys.uptime_ns - last_uptime;
    int running = 0;
    for (size_t i = 0; i < n; i++) {
        uint64_t used = p[i].user_ns + p[i].system_ns, old = 0, time = period;
        for (size_t k = 0; k < before_count; k++)
            if (before[k].pid == p[i].pid && before[k].start_ns == p[i].start_ns)
                old = before[k].user_ns + before[k].system_ns;
        if (!last_uptime) time = sys.uptime_ns > p[i].start_ns ? sys.uptime_ns - p[i].start_ns : 1;
        row[i].p = p[i];
        row[i].load = percent(used > old ? used - old : 0, time);
        if (row[i].load > 100) row[i].load = 100;
        running += p[i].state == 'R';
    }
    qsort(row, n, sizeof(*row), compare);
    cmd_term_size(&rows, &cols);
    if (batch) rows = 1 << 30, cols = 200;
    else fputs("\033[H", stdout);
    int left = rows - 1;
    strftime(text, sizeof(text), "%H:%M:%S", localtime(&now));
    long long up = (long long)(sys.uptime_ns / 1000000000);
    printf("top - %s up %lld:%02lld:%02lld, %zu processes, %d running", text, up / 3600, up / 60 % 60, up % 60, n, running);
    end_line(&left);
    uint64_t user = cpu.user_ns - last_cpu.user_ns, system = cpu.system_ns - last_cpu.system_ns;
    uint64_t irq = cpu.irq_ns - last_cpu.irq_ns, idle = cpu.idle_ns - last_cpu.idle_ns, all = user + system + irq + idle;
    printf("cpu   %5.1f%% user, %5.1f%% system, %5.1f%% devices, %5.1f%% idle", percent(user, all), percent(system, all),
           percent(irq, all), percent(idle, all));
    end_line(&left);
    printf("mem   %s of %s used, %s cache", cmd_human(a, m.total - m.free - m.cache),
           cmd_human(b, m.total), cmd_human(c, m.cache));
    end_line(&left);
    if (message) printf("\033[1m%s\033[0m", message);
    end_line(&left);
    printf(batch ? "%s" : "\033[7m%s\033[K\033[0m", "  PID USER      NI S  %CPU  %MEM    RSS    TIME COMMAND");
    end_line(&left);
    for (size_t i = 0; i < n && left > 0; i++) {
        const struct si_proc *q = &row[i].p;
        long long used = (long long)((q->user_ns + q->system_ns) / 10000000);
        char line[256];
        int len = snprintf(line, sizeof(line), "%5d %-8.8s %3d %c %5.1f %5.1f %6s %4lld:%02lld ", (int)q->pid,
                           cmd_uid_name(q->uid), q->nice, q->state, row[i].load, percent(q->rss, m.total),
                           cmd_human(a, q->rss), used / 6000, used / 100 % 60);
        fputs(line, stdout);
        int space = cols - len - 1, size = (int)strnlen(q->name, sizeof(q->name));
        if (space > 0) cmd_print_safe(stdout, q->name, size < space ? size : space);
        end_line(&left);
    }
    if (!batch) fputs("\033[J", stdout);
    else putchar('\n');
    fflush(stdout);
    free(row);
    free(before);
    before = p;
    before_count = n;
    last_cpu = cpu;
    last_uptime = sys.uptime_ns;
}

/* Asks on the message line; false after Escape or Ctrl-C. */
static bool ask(const char *question, char *out, size_t size)
{
    size_t n = 0;
    for (;;) {
        printf("\033[4;1H\033[1m%s\033[0m%.*s\033[K", question, (int)n, out);
        fflush(stdout);
        int key = cmd_read_key(0, -1);
        if (key == '\r' || key == '\n') break;
        if (key == 27 || key == KEY_CTRL('c') || key == KEY_EOF) return false;
        if ((key == 127 || key == 8) && n) n--;
        else if (key >= 32 && key < 127 && n + 1 < size) out[n++] = (char)key;
    }
    out[n] = 0;
    return n > 0;
}

/* Returns false to quit. */
static bool command(int key, char message[160])
{
    char text[32];
    long long pid, value;
    double seconds;
    message[0] = 0;
    switch (key) {
    case 'q': case KEY_CTRL('c'): case KEY_EOF: return false;
    case 'P': case 'M': case 'T': case 'N': order = (char)key; break;
    case 'd': case 's':
        if (!ask("Seconds between screens: ", text, sizeof(text))) break;
        if (cmd_duration(text, &seconds) && seconds >= 0.1 && seconds <= 3600) pause_time = seconds;
        else snprintf(message, 160, "not a possible time");
        break;
    case 'k':
        if (!ask("End process number: ", text, sizeof(text))) break;
        if (!cmd_number(text, 2, 1 << 30, &pid)) snprintf(message, 160, "not a process number");
        else if (kill((pid_t)pid, SIGTERM)) snprintf(message, 160, "%lld: %s", pid, strerror(errno));
        else snprintf(message, 160, "asked process %lld to end", pid);
        break;
    case 'r':
        if (!ask("Change the priority of process number: ", text, sizeof(text))) break;
        if (!cmd_number(text, 1, 1 << 30, &pid)) snprintf(message, 160, "not a process number");
        else if (!ask("New priority, -20 (high) to 19 (low): ", text, sizeof(text))) break;
        else if (!cmd_number(text, -20, 19, &value)) snprintf(message, 160, "not a priority");
        else if (setpriority(PRIO_PROCESS, (id_t)pid, (int)value)) snprintf(message, 160, "%lld: %s", pid, strerror(errno));
        break;
    }
    return true;
}

static void leave(int sig)
{
    /* Signals from outside: give the terminal back before ending. */
    cmd_raw_end();
    signal(sig, SIG_DFL);
    raise(sig);
}

int main(int argc, char **argv)
{
    int c;
    long long times = -1;
    char message[160] = "";
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "d:n:b", "delay:d iterations:n batch:b")) != -1) {
        if (c == 'b') batch = true;
        if (c == 'n' && !cmd_number(cmd_optarg, 1, 1 << 30, &times)) cmd_usage("-n needs a number");
        if (c == 'd' && (!cmd_duration(cmd_optarg, &pause_time) || pause_time < 0.1))
            cmd_usage("-d needs a time of 0.1 s or more");
    }
    if (!isatty(0) || !isatty(1)) batch = true;
    if (batch && times < 0 && !isatty(1)) times = 1;
    if (!batch) {
        signal(SIGTERM, leave);
        signal(SIGHUP, leave);
        if (!cmd_raw_begin(0)) cmd_die(1, "terminal");
        fputs("\033[?25l\033[2J", stdout);
    }
    for (long long i = 0; times < 0 || i < times; i++) {
        draw(message[0] ? message : NULL);
        if (times > 0 && i + 1 == times) break;
        int ms = (int)(pause_time * 1000);
        if (batch) {
            struct timespec t = {ms / 1000, ms % 1000 * 1000000L};
            nanosleep(&t, NULL);
            if (ferror(stdout)) break;
            continue;
        }
        int key = cmd_read_key(0, ms);
        if (key == KEY_RESIZE) fputs("\033[2J", stdout);
        else if (key != KEY_NONE && !command(key, message)) break;
    }
    if (!batch) {
        int rows, cols;
        cmd_term_size(&rows, &cols);
        printf("\033[%d;1H\033[K\033[?25h", rows);
        fflush(stdout);
        cmd_raw_end();
    }
    return cmd_finish();
}
