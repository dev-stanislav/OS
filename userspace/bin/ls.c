/* ls - list files. */
#include <cmd.h>
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: ls [options] [file...]\n"
    "List files, by default the current directory.\n\n"
    "  -a  also names that start with a dot      -l  details\n"
    "  -A  like -a without . and ..              -h  sizes like 1.5K, with -l\n"
    "  -1  one name per line                     -n  numeric owners, with -l\n"
    "  -C  columns even if not on a terminal     -i  file numbers\n"
    "  -d  directories themselves                -R  subdirectories, too\n"
    "  -t  newest first                          -S  largest first\n"
    "  -r  reverse order                         -F  mark types with / * @ | =\n"
    "  --color[=always|auto|never]\n";

struct entry {
    char *name, *link;
    struct stat st;
    bool target_ok;
};
static bool all, almost, longer, human, numeric, inode, self, recursive, by_time, by_size, reverse, classify;
static bool columns, color, on_terminal;
static int width;
static bool printed;            /* something came before: separate with a line */

static int compare(const void *pa, const void *pb)
{
    const struct entry *a = pa, *b = pb;
    long long d = 0;
    if (by_size) d = (long long)b->st.st_size - a->st.st_size;
    else if (by_time) {
        d = (long long)b->st.st_mtim.tv_sec - a->st.st_mtim.tv_sec;
        if (!d) d = (long long)b->st.st_mtim.tv_nsec - a->st.st_mtim.tv_nsec;
    }
    int c = d ? (d > 0) - (d < 0) : strcmp(a->name, b->name);
    return reverse ? -c : c;
}

static const char *color_of(const struct entry *e)
{
    static const struct { const char *suffix, *color; } kinds[] = {
        {".tar", "31"}, {".gz", "31"}, {".tgz", "31"}, {".zip", "31"}, {".xz", "31"}, {".mpk", "31"},
        {".png", "35"}, {".jpg", "35"}, {".jpeg", "35"}, {".gif", "35"}, {".bmp", "35"}, {".svg", "35"},
        {".wav", "36"}, {".mp3", "36"},
    };
    mode_t m = e->st.st_mode;
    if (S_ISDIR(m)) return m & S_ISVTX && m & S_IWOTH ? "30;42" : "1;34";
    if (S_ISLNK(m)) return e->target_ok ? "1;36" : "1;31";
    if (S_ISCHR(m) || S_ISBLK(m)) return "1;33";
    if (S_ISFIFO(m)) return "33";
    if (S_ISSOCK(m)) return "1;35";
    if (m & (S_ISUID | S_ISGID)) return "37;41";
    if (m & 0111) return "1;32";
    size_t n = strlen(e->name);
    for (size_t i = 0; i < CMD_COUNT(kinds); i++) {
        size_t k = strlen(kinds[i].suffix);
        if (n > k && !strcmp(e->name + n - k, kinds[i].suffix)) return kinds[i].color;
    }
    return NULL;
}

static void put_name(struct cbuf *b, const char *name)
{
    if (!on_terminal) {
        cbuf_str(b, name);
        return;
    }
    for (const char *s = name, *end = s + strlen(s); s < end;) {
        const char *start = s;
        uint32_t c = cmd_utf8_next(&s, end);
        if (c < 0x20 || (c >= 0x7f && c < 0xa0) || (c == 0xfffd && s == start + 1)) cbuf_putc(b, '?');
        else cbuf_add(b, start, s - start);
    }
}

/* Name with colour and type mark; the result is what a column holds. */
static struct cmd_cell cell_of(const struct entry *e)
{
    struct cbuf b = {0};
    const char *c = color ? color_of(e) : NULL;
    int extra = 0;
    if (inode && !longer) {
        cbuf_printf(&b, "%7llu ", (unsigned long long)e->st.st_ino);
        extra = (int)b.n;
    }
    if (c) cbuf_printf(&b, "\033[%sm", c);
    size_t start = b.n;
    put_name(&b, e->name);
    int w = extra + cmd_text_width(b.s + start, b.n - start);
    if (c) cbuf_str(&b, "\033[0m");
    if (classify) {
        mode_t m = e->st.st_mode;
        char mark = S_ISDIR(m) ? '/' : S_ISLNK(m) ? (longer ? 0 : '@') : S_ISFIFO(m) ? '|' : S_ISSOCK(m) ? '='
                  : S_ISREG(m) && (m & 0111) ? '*' : 0;
        if (mark) cbuf_putc(&b, mark), w++;
    }
    return (struct cmd_cell){b.s, w};
}

static void print_long(const struct entry *list, size_t n)
{
    int links = 1, owner = 1, group = 1, size = 1;
    char text[64], buf[24];
    for (size_t i = 0; i < n; i++) {
        const struct stat *s = &list[i].st;
        int w = snprintf(text, sizeof(text), "%u", (unsigned)s->st_nlink);
        if (w > links) links = w;
        w = numeric ? snprintf(text, sizeof(text), "%u", (unsigned)s->st_uid) : (int)strlen(cmd_uid_name(s->st_uid));
        if (w > owner) owner = w;
        w = numeric ? snprintf(text, sizeof(text), "%u", (unsigned)s->st_gid) : (int)strlen(cmd_gid_name(s->st_gid));
        if (w > group) group = w;
        if (S_ISCHR(s->st_mode) || S_ISBLK(s->st_mode))
            w = snprintf(text, sizeof(text), "%u, %3u", (unsigned)major(s->st_rdev), (unsigned)minor(s->st_rdev));
        else if (human) w = (int)strlen(cmd_human(buf, s->st_size));
        else w = snprintf(text, sizeof(text), "%lld", (long long)s->st_size);
        if (w > size) size = w;
    }
    time_t now = time(NULL);
    for (size_t i = 0; i < n; i++) {
        const struct stat *s = &list[i].st;
        char mode[11];
        if (inode) printf("%7llu ", (unsigned long long)s->st_ino);
        printf("%s %*u ", cmd_mode_string(mode, s->st_mode), links, (unsigned)s->st_nlink);
        if (numeric) printf("%-*u %-*u ", owner, (unsigned)s->st_uid, group, (unsigned)s->st_gid);
        else printf("%-*s %-*s ", owner, cmd_uid_name(s->st_uid), group, cmd_gid_name(s->st_gid));
        if (S_ISCHR(s->st_mode) || S_ISBLK(s->st_mode))
            snprintf(text, sizeof(text), "%u, %3u", (unsigned)major(s->st_rdev), (unsigned)minor(s->st_rdev));
        else if (human) cmd_human(text, s->st_size);
        else snprintf(text, sizeof(text), "%lld", (long long)s->st_size);
        printf("%*s ", size, text);
        time_t t = s->st_mtim.tv_sec;
        struct tm tm;
        /* The year matters only for files older than half a year. */
        bool recent = t <= now + 3600 && t > now - 15778476;
        if (localtime_r(&t, &tm) && strftime(text, sizeof(text), recent ? "%b %e %H:%M" : "%b %e  %Y", &tm)) printf("%s ", text);
        struct cmd_cell c = cell_of(&list[i]);
        fputs(c.text, stdout);
        free((char *)c.text);
        if (list[i].link) {
            struct cbuf b = {0};
            put_name(&b, list[i].link);
            printf(" -> %s", b.s ? b.s : "");
            cbuf_free(&b);
        }
        putchar('\n');
    }
}

static void print_entries(struct entry *list, size_t n)
{
    if (n) qsort(list, n, sizeof(*list), compare);
    if (longer) {
        print_long(list, n);
    } else {
        struct cmd_cell *cells = cmd_alloc(n * sizeof(*cells));
        for (size_t i = 0; i < n; i++) cells[i] = cell_of(&list[i]);
        if (columns) cmd_columns(stdout, cells, n, width);
        else for (size_t i = 0; i < n; i++) puts(cells[i].text);
        for (size_t i = 0; i < n; i++) free((char *)cells[i].text);
        free(cells);
    }
    printed |= n > 0;
}

static bool load(struct entry *e, const char *path, bool follow)
{
    if (follow ? stat(path, &e->st) && lstat(path, &e->st) : lstat(path, &e->st)) {
        cmd_err("%s", path);
        return false;
    }
    if (S_ISLNK(e->st.st_mode)) {
        struct stat target;
        char text[1100];
        e->target_ok = !stat(path, &target);
        ssize_t n = longer ? readlink(path, text, sizeof(text) - 1) : -1;
        if (n >= 0) e->link = cmd_strndup(text, n);
    }
    return true;
}

static void free_entries(struct entry *list, size_t n)
{
    for (size_t i = 0; i < n; i++) free(list[i].name), free(list[i].link);
    free(list);
}

static void list_directory(const char *path, bool title, int depth)
{
    DIR *d = opendir(path);
    if (!d) {
        cmd_err("%s", path);
        return;
    }
    struct entry *list = NULL;
    size_t n = 0, cap = 0;
    long long blocks = 0;
    struct dirent *e;
    errno = 0;
    while ((e = readdir(d))) {
        bool dots = !strcmp(e->d_name, ".") || !strcmp(e->d_name, "..");
        if (e->d_name[0] == '.' && !all && (!almost || dots)) continue;
        if (n == cap) list = cmd_realloc(list, (cap = cap ? cap * 2 : 32) * sizeof(*list));
        list[n] = (struct entry){.name = cmd_strdup(e->d_name)};
        char *full = cmd_join(path, e->d_name);
        if (load(&list[n], full, false)) blocks += list[n++].st.st_blocks;
        else free(list[n].name);
        free(full);
        errno = 0;
    }
    if (errno) cmd_err("%s", path);
    closedir(d);
    if (title) printf("%s%s:\n", printed ? "\n" : "", path);
    printed = true;
    if (longer) {
        char text[16];
        if (human) printf("total %s\n", cmd_human(text, blocks * 512));
        else printf("total %lld\n", blocks / 2);
    }
    print_entries(list, n);
    printed = true;
    if (recursive && depth < 200)
        for (size_t i = 0; i < n; i++) {
            if (!S_ISDIR(list[i].st.st_mode) || !strcmp(list[i].name, ".") || !strcmp(list[i].name, "..")) continue;
            char *full = cmd_join(path, list[i].name);
            list_directory(full, true, depth + 1);
            free(full);
        }
    free_entries(list, n);
}

int main(int argc, char **argv)
{
    int c, rows;
    cmd_usage_status = 2;
    cmd_init(argc, argv, help);
    on_terminal = isatty(1);
    columns = on_terminal;
    color = cmd_want_color(stdout);
    cmd_term_size(&rows, &width);
    while ((c = cmd_getopt(argc, argv, "aAlhn1CdiRtSrFGpk?", "all:a almost-all:A human-readable:h directory:d inode:i "
                           "recursive:R reverse:r classify:F numeric-uid-gid:n color:k")) != -1) {
        switch (c) {
        case 'a': all = true; break;
        case 'A': almost = true; break;
        case 'l': longer = true; columns = false; break;
        case 'h': human = true; break;
        case 'n': numeric = longer = true; break;
        case '1': columns = false; break;
        case 'C': columns = true; longer = false; break;
        case 'd': self = true; break;
        case 'i': inode = true; break;
        case 'R': recursive = true; break;
        case 't': by_time = true; by_size = false; break;
        case 'S': by_size = true; by_time = false; break;
        case 'r': reverse = true; break;
        case 'F': case 'p': classify = true; break;
        case 'G': color = true; break;
        case 'k':
            if (!cmd_optarg || !strcmp(cmd_optarg, "always")) color = true;
            else if (!strcmp(cmd_optarg, "never")) color = false;
            else if (strcmp(cmd_optarg, "auto")) cmd_usage("--color=%s: use always, auto or never", cmd_optarg);
        }
    }
    int n = argc - cmd_optind;
    if (!n) {
        if (!self) {
            list_directory(".", recursive, 0);
            return cmd_finish();
        }
        argv[cmd_optind] = ".";                 /* the slot of the final NULL */
        n = 1;
    }
    /* Files first, together; then each directory with a title. */
    struct entry *files = cmd_alloc(n * sizeof(*files));
    char **dirs = cmd_alloc(n * sizeof(*dirs));
    size_t nfiles = 0, ndirs = 0;
    for (int i = 0; i < n; i++) {
        struct entry e = {.name = cmd_strdup(argv[cmd_optind + i])};
        if (!load(&e, e.name, !longer && !self)) {
            cmd_status = 2;
            free(e.name);
        } else if (S_ISDIR(e.st.st_mode) && !self) {
            dirs[ndirs++] = e.name;
        } else {
            files[nfiles++] = e;
        }
    }
    print_entries(files, nfiles);
    for (size_t i = 0; i < ndirs; i++) {
        list_directory(dirs[i], n > 1 || recursive, 0);
        free(dirs[i]);
    }
    free(dirs);
    free_entries(files, nfiles);
    return cmd_finish();
}
