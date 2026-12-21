/* free - memory use. */
#include <cmd.h>
#include <minios.h>

static const char help[] =
    "Usage: free [-h | -b | -m] [-v]\n"
    "Show how much memory is used, in KiB.\n\n"
    "  -h  sizes like 1.5M   -b  bytes   -m  MiB   -v  what the memory is used for\n\n"
    "\"available\" is free memory and the cache, which is given up when needed.\n";

static int unit = 'k';

static void print(uint64_t bytes)
{
    char text[16];
    if (unit == 'h') printf(" %11s", cmd_human(text, bytes));
    else printf(" %11llu", (unsigned long long)(unit == 'b' ? bytes : unit == 'm' ? bytes >> 20 : bytes >> 10));
}

int main(int argc, char **argv)
{
    int c;
    bool details = false;
    struct si_memory m;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "hbkmv", "human:h bytes:b kibi:k mebi:m verbose:v")) != -1) {
        if (c == 'v') details = true;
        else unit = c;
    }
    if (minios_sysinfo(SYSINFO_MEMORY, &m, sizeof(m), 0) < (ssize_t)sizeof(m)) cmd_die(1, "no memory information");
    puts("              total        used        free      shared       cache   available");
    fputs("Mem:   ", stdout);
    uint64_t rest = m.free + m.cache;
    print(m.total);
    print(m.total > rest ? m.total - rest : 0);
    print(m.free);
    print(m.shared);
    print(m.cache);
    print(rest);
    putchar('\n');
    if (details) {
        const struct { const char *name; uint64_t value; } parts[] = {
            {"programs", m.user}, {"kernel heap", m.kernel_heap}, {"kernel image", m.kernel_image},
            {"kernel stacks", m.kernel_stacks}, {"page tables", m.page_tables}, {"cache", m.cache}, {"free", m.free},
        };
        putchar('\n');
        for (size_t i = 0; i < CMD_COUNT(parts); i++) {
            printf("%-14s", parts[i].name);
            print(parts[i].value);
            putchar('\n');
        }
    }
    return cmd_finish();
}
