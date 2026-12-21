/* minifetch - a summary of this computer next to a small logo.  Every value
 * comes from the kernel; what it does not know is left out. */
#include <cmd.h>
#include <minios.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char help[] =
    "Usage: minifetch\n"
    "Show the logo of MiniOS and a summary of this computer.\n";

static const char *const logo[] = {
    "    .-------------.   ",
    "   /  .---------.  \\  ",
    "  |  /   _   _   \\  | ",
    "  | |   | \\_/ |   | | ",
    "  | |   |     |   | | ",
    "  | |   | |_| |   | | ",
    "  |  \\           /  | ",
    "   \\  '---------'  /  ",
    "    '-------------'   ",
};
static bool color;
static size_t line;

static void row(const char *name, const char *fmt, ...) CMD_PRINTF(2, 3);
static void row(const char *name, const char *fmt, ...)
{
    va_list ap;
    printf(color ? "\033[1;36m%-22s\033[0m" : "%-22s", line < CMD_COUNT(logo) ? logo[line] : "");
    line++;
    if (name) printf(color ? "\033[1m%-9s\033[0m " : "%-9s ", name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
}

int main(int argc, char **argv)
{
    struct si_system s;
    struct si_memory m;
    size_t n = 0;
    char a[16], b[16];
    cmd_init(argc, argv, help);
    if (argc > 1) cmd_usage("no arguments are possible");
    if (minios_sysinfo(SYSINFO_SYSTEM, &s, sizeof(s), 0) < (ssize_t)sizeof(s)) cmd_die(1, "no system information");
    color = cmd_want_color(stdout);
    row(NULL, "%s@%s", cmd_uid_name(geteuid()), s.hostname);
    row("System", "%s %s (%s)", s.os_name, s.version, s.arch);
    row("Build", "%s", s.build);
    long long up = (long long)(s.uptime_ns / 1000000000);
    row("Uptime", "%lld d %lld h %lld min", up / 86400, up / 3600 % 24, up / 60 % 60);
    if (s.cpu_brand[0]) row("Processor", "%s", s.cpu_brand + strspn(s.cpu_brand, " "));
    else if (s.cpu_vendor[0]) row("Processor", "%s", s.cpu_vendor);
    if (minios_sysinfo(SYSINFO_MEMORY, &m, sizeof(m), 0) >= (ssize_t)sizeof(m))
        row("Memory", "%s of %s used", cmd_human(a, m.total - m.free - m.cache), cmd_human(b, m.total));
    struct si_mount *mounts = minios_sysinfo_list(SYSINFO_MOUNTS, sizeof(*mounts), 0, &n);
    for (size_t i = 0; i < n; i++)
        if (!strcmp(mounts[i].target, "/") && mounts[i].blocks)
            row("Disk", "%s of %s used (%s%s)", cmd_human(a, (mounts[i].blocks - mounts[i].blocks_free) * mounts[i].block_size),
                cmd_human(b, mounts[i].blocks * mounts[i].block_size), mounts[i].fstype,
                s.flags & SI_FLAG_LIVE ? ", in memory" : "");
    free(mounts);
    struct si_netif *nif = minios_sysinfo_list(SYSINFO_NETIFS, sizeof(*nif), 0, &n);
    for (size_t i = 0; i < n; i++)
        if (!(nif[i].flags & 1) && nif[i].up && nif[i].ipv4[0])
            row("Network", "%s %d.%d.%d.%d", nif[i].name, nif[i].ipv4[0], nif[i].ipv4[1], nif[i].ipv4[2], nif[i].ipv4[3]);
    free(nif);
    struct si_proc *p = minios_sysinfo_list(SYSINFO_PROCS, sizeof(*p), 0, &n);
    if (p) row("Processes", "%zu", n);
    free(p);
    const char *shell = getenv("SHELL");
    if (shell) row("Shell", "%s", cmd_basename(shell));
    while (line < CMD_COUNT(logo)) row(NULL, " ");
    return cmd_finish();
}
