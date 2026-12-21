/* tail - print the end of files. */
#include <cmd.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char help[] =
    "Usage: tail [-n N | -c N] [-f] [-s SECONDS] [-qv] [file...]\n"
    "Print the last 10 lines of each file.\n\n"
    "  -n N, -N  the last N lines (-n +N: from line N on)\n"
    "  -c N      the last N bytes (-c +N: from byte N on)\n"
    "  -f        wait for more text (Ctrl-C stops); -s: time between checks\n"
    "  -q, -v    never, always print file names\n";

static bool bytes, from_start;
static long long count = 10;

static size_t tail_start(const struct cbuf *b)
{
    if (bytes) return (long long)b->n > count ? b->n - (size_t)count : 0;
    if (!b->n || !count) return b->n;
    long long lines = 0;
    size_t from = b->s[b->n - 1] == '\n' ? b->n - 1 : b->n;
    while (from > 0 && !(b->s[from - 1] == '\n' && ++lines >= count)) from--;
    return from;
}

/* Prints the wanted part of everything that can be read from f. */
static void show(FILE *f)
{
    char buf[16384];
    size_t n;
    if (from_start) {
        for (long long skip = count > 0 ? count - 1 : 0; skip > 0;) {
            int c = getc(f);
            if (c == EOF) return;
            if (bytes || c == '\n') skip--;
        }
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) fwrite(buf, 1, n, stdout);
        return;
    }
    /* A big file is read from its end; a pipe has to be read as a whole,
     * but only the wanted tail is kept. */
    struct cbuf tail = {0};
    struct stat st;
    if (!fstat(fileno(f), &st) && S_ISREG(st.st_mode)) {
        off_t start = st.st_size;
        long long lines = 0;
        while (start > 0 && (bytes ? st.st_size - start < count : lines <= count)) {
            size_t step = start < (off_t)sizeof(buf) ? (size_t)start : sizeof(buf);
            if (fseeko(f, start - step, SEEK_SET) || fread(buf, 1, step, f) != step) break;
            start -= step;
            for (size_t i = 0; i < step; i++) lines += buf[i] == '\n';
        }
        fseeko(f, start, SEEK_SET);
    }
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        cbuf_add(&tail, buf, n);
        size_t from = tail_start(&tail);
        if (from > sizeof(buf) * 4) {
            memmove(tail.s, tail.s + from, tail.n - from + 1);
            tail.n -= from;
        }
    }
    size_t from = tail_start(&tail);
    if (tail.n) fwrite(tail.s + from, 1, tail.n - from, stdout);
    cbuf_free(&tail);
}

static void title(const char *name)
{
    static bool again;
    printf("%s==> %s <==\n", again ? "\n" : "", strcmp(name, "-") ? name : "standard input");
    again = true;
}

int main(int argc, char **argv)
{
    int c;
    bool follow = false, quiet = false, verbose = false;
    double pause = 0.5;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "n:c:fFs:qv#", "lines:n bytes:c follow:f quiet:q verbose:v "
                           "sleep-interval:s")) != -1) {
        if (c == 'q') quiet = true;
        if (c == 'v') verbose = true;
        if (c == 'f' || c == 'F') follow = true;
        if (c == 's' && !cmd_duration(cmd_optarg, &pause)) cmd_usage("-s needs a time");
        if (c != 'n' && c != 'c' && c != '#') continue;
        bytes = c == 'c';
        from_start = *cmd_optarg == '+';
        if (!cmd_size(cmd_optarg + (from_start || *cmd_optarg == '-'), &count) || count < 0)
            cmd_usage("'%s' is not a number", cmd_optarg);
    }
    int files = argc - cmd_optind, open_files = 0, last = -1;
    char *stdin_only[] = {"-", NULL}, **list = files ? argv + cmd_optind : stdin_only;
    if (!files) files = 1;
    bool titles = !quiet && (files > 1 || verbose);
    FILE **f = cmd_alloc(files * sizeof(*f));
    for (int i = 0; i < files; i++) {
        if (!(f[i] = cmd_open(list[i]))) continue;
        if (titles) title(list[i]);
        show(f[i]);
        last = i;
        if (follow) open_files++;
        else cmd_close(f[i], list[i]);
    }
    if (!follow || !open_files) return cmd_finish();
    if (pause < 0.05) pause = 0.05;
    struct timespec wait = {(time_t)pause, (long)((pause - (time_t)pause) * 1e9)};
    while (!fflush(stdout)) {
        nanosleep(&wait, NULL);
        for (int i = 0; i < files; i++) {
            char buf[4096];
            struct stat st;
            ssize_t n;
            if (!f[i]) continue;
            int fd = fileno(f[i]);
            /* A log that was cut off starts again from the beginning. */
            if (!fstat(fd, &st) && S_ISREG(st.st_mode) && lseek(fd, 0, SEEK_CUR) > st.st_size) {
                cmd_errx("%s: file truncated", list[i]);
                lseek(fd, 0, SEEK_SET);
            }
            while ((n = read(fd, buf, sizeof(buf))) > 0) {
                if (titles && last != i) title(list[i]);
                last = i;
                fwrite(buf, 1, n, stdout);
            }
        }
    }
    cmd_err("output");
    return 1;
}
