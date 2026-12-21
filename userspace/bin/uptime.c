/* uptime - how long the system has been running. */
#include <cmd.h>
#include <minios.h>
#include <time.h>

static const char help[] =
    "Usage: uptime [-s]\n"
    "Print the time since the start of the system and how busy the processor was.\n\n"
    "  -s  print when the system was started\n";

int main(int argc, char **argv)
{
    int c;
    bool since = false;
    struct si_system s;
    struct si_cpu cpu;
    char text[40];
    time_t now = time(NULL);
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "s", "since:s")) != -1) since = true;
    if (minios_sysinfo(SYSINFO_SYSTEM, &s, sizeof(s), 0) < (ssize_t)sizeof(s) ||
        minios_sysinfo(SYSINFO_CPU, &cpu, sizeof(cpu), 0) < (ssize_t)sizeof(cpu)) cmd_die(1, "no system information");
    long long up = (long long)(s.uptime_ns / 1000000000);
    if (since) {
        time_t start = now - up;
        strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", localtime(&start));
        puts(text);
        return cmd_finish();
    }
    strftime(text, sizeof(text), "%H:%M:%S", localtime(&now));
    printf("%s up ", text);
    if (up >= 86400) printf("%lld day%s, ", up / 86400, up / 86400 == 1 ? "" : "s");
    if (up >= 3600) printf("%lld:%02lld", up / 3600 % 24, up / 60 % 60);
    else printf("%lld min", up / 60);
    uint64_t busy = cpu.user_ns + cpu.system_ns + cpu.irq_ns, all = busy + cpu.idle_ns;
    printf(", %u threads, processor %.1f%% busy since the start\n", cpu.threads, all ? 100.0 * busy / all : 0.0);
    return cmd_finish();
}
