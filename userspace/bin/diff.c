/* diff - show the differences between files (unified format). */
#include <cmd.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char help[] =
    "Usage: diff [-u | -U N] [-qrNibw] old new\n"
    "Show the differences between two files or directories as a unified diff.\n\n"
    "  -U N  lines of context (3)       -q  only say that files differ\n"
    "  -r    also compare subdirectories  -N  missing files count as empty\n"
    "  -i    ignore case                -b  ignore changes in the amount of space\n"
    "  -w    ignore all space           --color  mark lines with colours\n\n"
    "Exit status: 0 equal, 1 different, 2 error.\n";

struct text {
    char *data;
    size_t size;
    struct line { const char *s; size_t len; uint32_t hash; } *lines;
    long n;
    bool no_newline, binary;
    char *deleted;              /* one flag for each line: not in the other text */
};
static bool brief, recursive, missing_empty, fold, blanks, no_space, color;
static long context = 3;
static int result;

static bool space(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

/* Next significant byte of a line under -i, -b and -w; -1 at the end. */
static int next(const char **s, const char *end)
{
    if ((blanks || no_space) && *s < end && space(**s)) {
        while (*s < end && space(**s)) ++*s;
        if (blanks && !no_space && *s < end) return ' ';
    }
    if (*s >= end) return -1;
    unsigned char c = *(*s)++;
    return fold ? tolower(c) : c;
}

static uint32_t hash(const struct line *l)
{
    const char *s = l->s, *end = s + l->len;
    uint32_t h = 2166136261u;
    for (int c; (c = next(&s, end)) >= 0;) h = (h ^ (uint32_t)c) * 16777619u;
    return h;
}

static bool same(const struct line *a, const struct line *b)
{
    if (a->hash != b->hash) return false;
    const char *s = a->s, *se = s + a->len, *t = b->s, *te = t + b->len;
    for (;;) {
        int x = next(&s, se), y = next(&t, te);
        if (x != y) return false;
        if (x < 0) return true;
    }
}

static bool load(const char *path, struct text *t)
{
    struct cbuf b = {0};
    char buf[8192];
    size_t n;
    memset(t, 0, sizeof(*t));
    cbuf_reset(&b);
    if (path) {
        FILE *f = cmd_open(path);
        if (!f) return false;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) cbuf_add(&b, buf, n);
        bool bad = ferror(f);
        cmd_close(f, path);
        if (bad) return cbuf_free(&b), false;
    }
    t->data = b.s;
    t->size = b.n;
    t->binary = memchr(b.s, 0, b.n < 4096 ? b.n : 4096) != NULL;
    t->no_newline = b.n && b.s[b.n - 1] != '\n';
    for (size_t i = 0; i < b.n; i++) t->n += b.s[i] == '\n';
    t->n += t->no_newline;
    t->lines = cmd_alloc((t->n + 1) * sizeof(*t->lines));
    t->deleted = cmd_alloc(t->n + 1);
    const char *s = b.s, *end = s + b.n;
    for (long i = 0; i < t->n; i++) {
        const char *stop = memchr(s, '\n', end - s);
        if (!stop) stop = end;
        t->lines[i] = (struct line){s, stop - s, 0};
        t->lines[i].hash = hash(&t->lines[i]);
        s = stop + 1;
    }
    return true;
}

static void unload(struct text *t)
{
    free(t->data);
    free(t->lines);
    free(t->deleted);
}

/* Myers' O(ND) algorithm in its linear space form: finds the middle of the
 * shortest edit script, then both halves are solved in the same way. */
static struct text *A, *B;
static long *forward, *backward;        /* furthest x on each diagonal */
static long offset;

/* Where diagonal k is entered with the d-th edit; -1 = outside of the texts. */
static long step(long *v, long d, long k, long n, long m)
{
    long x = d ? -1 : 0;
    if (k < -m || k > n) return -1;
    if (k < d && k < n && v[k + 1] >= 0 && v[k + 1] - k <= m) x = v[k + 1];
    if (k > -d && k > -m && v[k - 1] >= 0 && v[k - 1] < n && v[k - 1] + 1 > x) x = v[k - 1] + 1;
    return v[k] = x;
}

static void compare(long a, long ae, long b, long be)
{
    while (a < ae && b < be && same(&A->lines[a], &B->lines[b])) a++, b++;
    while (a < ae && b < be && same(&A->lines[ae - 1], &B->lines[be - 1])) ae--, be--;
    if (a == ae || b == be) {
        while (a < ae) A->deleted[a++] = 1;
        while (b < be) B->deleted[b++] = 1;
        return;
    }
    long n = ae - a, m = be - b, delta = n - m;
    long *f = forward + offset, *r = backward + offset;
    for (long d = 0;; d++) {
        for (long k = -d; k <= d; k += 2) {
            long x = step(f, d, k, n, m), y = x - k, x0 = x, y0 = y, back = delta - k;
            if (x < 0) continue;
            while (x < n && y < m && same(&A->lines[a + x], &B->lines[b + y])) x++, y++;
            f[k] = x;
            if ((delta & 1) && back > -d && back < d && r[back] >= 0 && x + r[back] >= n) {
                compare(a, a + x0, b, b + y0);
                compare(a + x, ae, b + y, be);
                return;
            }
        }
        for (long k = -d; k <= d; k += 2) {
            long x = step(r, d, k, n, m), y = x - k, x0 = x, y0 = y, back = delta - k;
            if (x < 0) continue;
            while (x < n && y < m && same(&A->lines[ae - 1 - x], &B->lines[be - 1 - y])) x++, y++;
            r[k] = x;
            if (!(delta & 1) && back >= -d && back <= d && f[back] >= 0 && x + f[back] >= n) {
                compare(a, ae - x, b, be - y);
                compare(ae - x0, ae, be - y0, be);
                return;
            }
        }
    }
}

static void print_lines(const struct text *t, long from, long to, char mark)
{
    for (; from < to; from++) {
        if (color && mark != ' ') fputs(mark == '-' ? "\033[31m" : "\033[32m", stdout);
        putchar(mark);
        fwrite(t->lines[from].s, 1, t->lines[from].len, stdout);
        if (color && mark != ' ') fputs("\033[0m", stdout);
        putchar('\n');
        if (from == t->n - 1 && t->no_newline) puts("\\ No newline at end of file");
    }
}

static void print_range(char sign, long from, long count)
{
    /* An empty range names the line before it. */
    printf(count == 1 ? "%c%ld" : "%c%ld,%ld", sign, count ? from + 1 : from, count);
}

static void print_name(const char *mark, const char *name, const char *path)
{
    struct stat st;
    char when[40] = "1970-01-01 00:00:00 +0000";
    if (path && !(strcmp(path, "-") ? stat(path, &st) : fstat(0, &st)))
        strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S %z", localtime(&st.st_mtime));
    printf("%s%s %s\t%s%s\n", color ? "\033[1m" : "", mark, name, when, color ? "\033[0m" : "");
}

static void print_hunks(const struct text *a, const struct text *b)
{
    long i = 0, j = 0;
    while (i < a->n || j < b->n) {
        if (i < a->n && j < b->n && !a->deleted[i] && !b->deleted[j]) {
            i++, j++;
            continue;
        }
        /* A hunk goes on while the gaps are not longer than two contexts. */
        long from = i > context ? i - context : 0, from_b = j - (i - from), x = i, y = j, gap = 0;
        while (x < a->n || y < b->n) {
            bool change = (x < a->n && a->deleted[x]) || (y < b->n && b->deleted[y]);
            if (change) {
                while (x < a->n && a->deleted[x]) x++;
                while (y < b->n && b->deleted[y]) y++;
                gap = 0;
            } else {
                if (++gap > 2 * context) break;
                x++, y++;
            }
        }
        if (gap > 2 * context) gap = 2 * context;
        long cut = gap > context ? gap - context : 0;
        long to = x - cut, to_b = y - cut;
        if (color) fputs("\033[36m", stdout);
        fputs("@@ ", stdout);
        print_range('-', from, to - from);
        putchar(' ');
        print_range('+', from_b, to_b - from_b);
        puts(color ? " @@\033[0m" : " @@");
        for (x = from, y = from_b; x < to || y < to_b;) {
            long start = x;
            while (x < to && a->deleted[x]) x++;
            print_lines(a, start, x, '-');
            start = y;
            while (y < to_b && b->deleted[y]) y++;
            print_lines(b, start, y, '+');
            start = x;
            while (x < to && y < to_b && !a->deleted[x] && !b->deleted[y]) x++, y++;
            print_lines(a, start, x, ' ');
        }
        i = to;
        j = to_b;
    }
}

/* NULL paths stand for a missing file under -N. */
static void compare_files(const char *old, const char *new, const char *old_name, const char *new_name, bool title)
{
    struct text a, b;
    if (!load(old, &a)) {
        result = 2;
        return;
    }
    if (!load(new, &b)) {
        unload(&a);
        result = 2;
        return;
    }
    bool equal = a.size == b.size && !memcmp(a.data, b.data, a.size), marked = false;
    if (!equal && (a.binary || b.binary)) {
        printf("Binary files %s and %s differ\n", old_name, new_name);
        if (!result) result = 1;
    } else if (!equal) {
        A = &a;
        B = &b;
        offset = a.n + b.n + 2;
        forward = cmd_alloc((2 * offset + 1) * sizeof(*forward));
        backward = cmd_alloc((2 * offset + 1) * sizeof(*backward));
        /* "x" and "x\n" are different unless white space is ignored. */
        if (a.no_newline != b.no_newline && !blanks && !no_space) {
            struct text *t = a.no_newline ? &a : &b;
            t->lines[t->n - 1].hash ^= 0x5bd1e995;
        }
        compare(0, a.n, 0, b.n);
        free(forward);
        free(backward);
        for (long i = 0; i < a.n; i++) marked = marked || a.deleted[i];
        for (long i = 0; i < b.n; i++) marked = marked || b.deleted[i];
        if (marked && brief) printf("Files %s and %s differ\n", old_name, new_name);
        else if (marked) {
            if (title) printf("diff -r %s %s\n", old_name, new_name);
            print_name("---", old_name, old);
            print_name("+++", new_name, new);
            print_hunks(&a, &b);
        }
        if (marked && !result) result = 1;
    }
    unload(&a);
    unload(&b);
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static char **list(const char *path, size_t *n)
{
    char **names = NULL;
    DIR *d = opendir(path);
    *n = 0;
    if (!d) {
        cmd_err("%s", path);
        result = 2;
        return NULL;
    }
    for (struct dirent *e; (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (!(*n & 63)) names = cmd_realloc(names, (*n + 64) * sizeof(*names));
        names[(*n)++] = cmd_strdup(e->d_name);
    }
    closedir(d);
    if (*n) qsort(names, *n, sizeof(*names), by_name);
    return names;
}

static void compare_paths(const char *old, const char *new, bool title);

static void compare_directories(const char *old, const char *new)
{
    size_t n, m, i = 0, j = 0;
    char **a = list(old, &n), **b = list(new, &m);
    while (i < n || j < m) {
        int d = i == n ? 1 : j == m ? -1 : strcmp(a[i], b[j]);
        const char *name = d <= 0 ? a[i] : b[j];
        char *x = cmd_join(old, name), *y = cmd_join(new, name);
        if (!d) compare_paths(x, y, true);
        else if (missing_empty && !cmd_is_dir(d < 0 ? x : y)) compare_files(d < 0 ? x : NULL, d < 0 ? NULL : y, x, y, true);
        else {
            printf("Only in %s: %s\n", d < 0 ? old : new, name);
            if (!result) result = 1;
        }
        free(x);
        free(y);
        if (d <= 0) free(a[i++]);
        if (d >= 0) free(b[j++]);
    }
    free(a);
    free(b);
}

static void compare_paths(const char *old, const char *new, bool title)
{
    bool a = cmd_is_dir(old), b = cmd_is_dir(new);
    if (a && b) {
        if (!title || recursive) compare_directories(old, new);
        else printf("Common subdirectories: %s and %s\n", old, new);
    } else if (title && a != b) {
        printf("File %s is a %s while file %s is a %s\n", old, a ? "directory" : "regular file", new,
               b ? "directory" : "regular file");
        if (!result) result = 1;
    } else if (a || b) {
        /* "diff file directory" means the file of that name in it. */
        char *path = a ? cmd_join(old, cmd_basename(new)) : cmd_join(new, cmd_basename(old));
        if (a) compare_files(path, new, path, new, false);
        else compare_files(old, path, old, path, false);
        free(path);
    } else {
        compare_files(old, new, old, new, title && !brief);
    }
}

int main(int argc, char **argv)
{
    int c;
    long long n;
    cmd_usage_status = 2;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "uU:qrNibwC?", "unified:u brief:q recursive:r new-file:N ignore-case:i "
                           "ignore-space-change:b ignore-all-space:w color:C")) != -1) {
        switch (c) {
        case 'U':
            if (!cmd_number(cmd_optarg, 0, 100000, &n)) cmd_usage("-U needs a number");
            context = (long)n;
            break;
        case 'q': brief = true; break;
        case 'r': recursive = true; break;
        case 'N': missing_empty = true; break;
        case 'i': fold = true; break;
        case 'b': blanks = true; break;
        case 'w': no_space = true; break;
        case 'C':
            color = !cmd_optarg || !strcmp(cmd_optarg, "always") ||
                    (!strcmp(cmd_optarg, "auto") && cmd_want_color(stdout));
            break;
        }
    }
    if (argc - cmd_optind != 2) cmd_usage("two files are needed");
    compare_paths(argv[cmd_optind], argv[cmd_optind + 1], false);
    int bad = cmd_finish();
    return bad ? 2 : result;
}
