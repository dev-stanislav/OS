/* lsblk - disks and partitions. */
#include <cmd.h>
#include <minios.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: lsblk [-b] [-s]\n"
    "List disks, their partitions and where they are mounted.\n\n"
    "  -b  sizes in bytes   -s  what was read and written since the start\n";

static struct si_blockdev *d;
static struct si_mount *m;
static size_t n, mounts;
static bool bytes, statistics;

static void print(const struct si_blockdev *b, bool part, bool last)
{
    char text[24], tree[32], r[16], w[16];
    if (bytes) snprintf(text, sizeof(text), "%llu", (unsigned long long)b->size);
    else cmd_human(text, b->size);
    snprintf(tree, sizeof(tree), "%s%s", part ? (last ? "`-" : "|-") : "", b->name);
    printf("%-10s %*s %-5s %-3s", tree, bytes ? 13 : 6, text, b->flags & 4 && !part ? "rem" : part ? "part" : "disk",
           b->flags & 1 ? "ro" : "rw");
    if (statistics) {
        printf(" %8s %8s %6llu", cmd_human(r, b->read_bytes), cmd_human(w, b->write_bytes), (unsigned long long)b->errors);
    } else {
        const char *target = "";
        for (size_t i = 0; i < mounts; i++)
            if (!strncmp(m[i].source, "/dev/", 5) && !strcmp(m[i].source + 5, b->name)) target = m[i].target;
        if (part) printf(" %02x", b->part_type);
        else if (b->model[0] || *target) printf(" %s", b->model);
        if (*target) printf("  %s", target);
    }
    putchar('\n');
}

int main(int argc, char **argv)
{
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "bs", "bytes:b")) != -1) {
        if (c == 'b') bytes = true;
        else statistics = true;
    }
    d = minios_sysinfo_list(SYSINFO_BLOCKDEVS, sizeof(*d), 0, &n);
    m = minios_sysinfo_list(SYSINFO_MOUNTS, sizeof(*m), 0, &mounts);
    if (!d) cmd_die(1, "no information about disks");
    printf("%-10s %*s %-5s %-3s %s\n", "NAME", bytes ? 13 : 6, "SIZE", "TYPE", "RW",
           statistics ? "    READ  WRITTEN ERRORS" : "MODEL OR PARTITION TYPE, MOUNTED ON");
    for (size_t i = 0; i < n; i++) {
        if (d[i].flags & 2) continue;
        print(&d[i], false, false);
        size_t last = 0;
        for (size_t k = 0; k < n; k++) if ((d[k].flags & 2) && !strcmp(d[k].parent, d[i].name)) last = k;
        for (size_t k = 0; k <= last && last; k++)
            if ((d[k].flags & 2) && !strcmp(d[k].parent, d[i].name)) print(&d[k], true, k == last);
    }
    free(d);
    free(m);
    return cmd_finish();
}
