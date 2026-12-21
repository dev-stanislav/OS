/* df - free space on the filesystems. */
#include <cmd.h>
#include <limits.h>
#include <minios.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: df [-h] [-T] [-i] [-a] [file...]\n"
    "Show the free space of all filesystems, or of those with the files.\n\n"
    "  -h  sizes like 1.5G   -T  types   -i  numbers of files instead of sizes\n"
    "  -a  also filesystems without storage\n";

static bool human, types, inodes;

static void number(uint64_t v, bool bytes)
{
    char text[16];
    if (bytes && human) printf(" %10s", cmd_human(text, v));
    else printf(" %10llu", (unsigned long long)(bytes ? v >> 10 : v));
}

static void print(const struct si_mount *m)
{
    uint64_t all = inodes ? m->files : m->blocks, unused = inodes ? m->files_free : m->blocks_free;
    if (unused > all) unused = all;
    uint64_t used = all - unused, scale = inodes ? 1 : m->block_size;
    printf("%-14s", m->source);
    if (types) printf(" %-7s", m->fstype);
    number(all * scale, !inodes);
    number(used * scale, !inodes);
    number(unused * scale, !inodes);
    if (all) printf(" %4llu%%", (unsigned long long)((used * 100 + all - 1) / all));
    else printf("     -");
    printf(" %s\n", m->target);
}

/* The filesystem with the longest mount point above the path. */
static const struct si_mount *find(const struct si_mount *m, size_t n, const char *path)
{
    const struct si_mount *best = NULL;
    size_t length = 0;
    for (size_t i = 0; i < n; i++) {
        size_t len = strlen(m[i].target);
        if (len == 1) len = 0;                          /* "/" */
        if (strncmp(m[i].target, path, len) || (path[len] && path[len] != '/')) continue;
        if (!best || len >= length) best = &m[i], length = len;
    }
    return best;
}

int main(int argc, char **argv)
{
    int c;
    bool all = false;
    size_t n = 0;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "hTiak", "human-readable:h print-type:T inodes:i all:a")) != -1) {
        if (c == 'h') human = true;
        if (c == 'T') types = true;
        if (c == 'i') inodes = true;
        if (c == 'a') all = true;
    }
    struct si_mount *m = minios_sysinfo_list(SYSINFO_MOUNTS, sizeof(*m), 0, &n);
    if (!m) cmd_die(1, "no information about filesystems");
    printf("%-14s%s", "Filesystem", types ? " Type   " : "");
    printf(" %10s %10s %10s %5s Mounted on\n", inodes ? "Files" : human ? "Size" : "1K-blocks", "Used",
           inodes ? "Free" : "Available", "Use%");
    if (cmd_optind == argc) {
        for (size_t i = 0; i < n; i++) if (all || m[i].blocks) print(&m[i]);
    } else for (int i = cmd_optind; i < argc; i++) {
        char *path = realpath(argv[i], NULL);
        const struct si_mount *found = path ? find(m, n, path) : NULL;
        if (!path) cmd_err("%s", argv[i]);
        else if (found) print(found);
        else cmd_errx("%s: unknown filesystem", argv[i]);
        free(path);
    }
    free(m);
    return cmd_finish();
}
