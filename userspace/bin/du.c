/* du - space used by files and directories. */
#include <cmd.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: du [-s | -a | -d N] [-h | -k | -m] [-cbx] [file...]\n"
    "Show how much space directories use, in KiB.\n\n"
    "  -s    only the total of each argument   -a  every file as well\n"
    "  -d N  directories down to depth N       -c  a grand total\n"
    "  -h    sizes like 1.5M   -m  MiB         -b  lengths of the files in bytes\n"
    "  -x    stay on one filesystem\n";

static int unit = 'k', max_depth = INT_MAX;
static bool all, bytes;
static uint64_t *sum;                   /* for each depth */
static int sums;
static struct link { uint64_t dev, ino; struct link *next; } *links[256];

static void print(uint64_t size, const char *path)
{
    char text[16];
    if (unit == 'h') printf("%s\t%s\n", cmd_human(text, size), path);
    else {
        int shift = unit == 'k' ? 10 : unit == 'm' ? 20 : 0;
        printf("%llu\t%s\n", (unsigned long long)((size + (1ull << shift) - 1) >> shift), path);
    }
}

/* Files with several names count once. */
static bool seen(const struct stat *st)
{
    if (S_ISDIR(st->st_mode) || st->st_nlink < 2) return false;
    struct link **slot = &links[st->st_ino & 255];
    for (struct link *l = *slot; l; l = l->next) if (l->dev == st->st_dev && l->ino == st->st_ino) return true;
    struct link *new = cmd_alloc(sizeof(*new));
    *new = (struct link){st->st_dev, st->st_ino, *slot};
    *slot = new;
    return false;
}

static int visit(const struct cmd_entry *e, void *context)
{
    (void)context;
    if (e->depth + 1 >= sums) {
        int old = sums;
        sums = e->depth + 32;
        sum = cmd_realloc(sum, sums * sizeof(*sum));
        memset(sum + old, 0, (sums - old) * sizeof(*sum));
    }
    uint64_t size = bytes ? (uint64_t)e->st.st_size : (uint64_t)e->st.st_blocks * 512;
    if (S_ISDIR(e->st.st_mode) && !e->post) {
        sum[e->depth + 1] = 0;
        return CMD_WALK_NEXT;
    }
    if (!e->post && seen(&e->st)) return CMD_WALK_NEXT;
    if (e->post) size += sum[e->depth + 1];
    sum[e->depth] += size;
    if (e->depth <= max_depth && (e->post || all || !e->depth)) print(size, e->path);
    return CMD_WALK_NEXT;
}

int main(int argc, char **argv)
{
    int c;
    bool total = false;
    unsigned flags = CMD_WALK_POST;
    long long n;
    uint64_t grand = 0;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "sad:hkmcbx", "summarize:s all:a max-depth:d human-readable:h total:c bytes:b "
                           "one-file-system:x")) != -1) {
        switch (c) {
        case 's': max_depth = 0; break;
        case 'a': all = true; break;
        case 'd':
            if (!cmd_number(cmd_optarg, 0, INT_MAX, &n)) cmd_usage("-d needs a number");
            max_depth = (int)n;
            break;
        case 'c': total = true; break;
        case 'b': bytes = true, unit = 'b'; break;
        case 'x': flags |= CMD_WALK_XDEV; break;
        default: unit = c;
        }
    }
    char *here[] = {".", NULL}, **files = cmd_optind < argc ? argv + cmd_optind : here;
    for (; *files; files++) {
        if (sums) sum[0] = 0;
        cmd_walk(*files, flags, visit, NULL);
        if (sums) grand += sum[0];
    }
    if (total) print(grand, "total");
    return cmd_finish();
}
