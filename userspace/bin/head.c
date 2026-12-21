/* head - print the beginning of files. */
#include <cmd.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: head [-n N | -c N] [-qv] [file...]\n"
    "Print the first 10 lines of each file.\n\n"
    "  -n N, -N  the first N lines (-n -N: all but the last N)\n"
    "  -c N      the first N bytes (10k, 1M)\n"
    "  -q, -v    never, always print file names\n";

/* All but the last `skip` lines: a ring of the lines not printed yet. */
static void all_but(FILE *f, long long skip)
{
    struct cbuf *ring = NULL, line = {0};
    size_t held = 0, first = 0;
    bool newline = true;
    while (cmd_getline(f, &line, &newline)) {
        if (newline) cbuf_putc(&line, '\n');
        if (held == (size_t)skip) {
            if (!skip) {
                fwrite(line.s, 1, line.n, stdout);
                continue;
            }
            fwrite(ring[first].s, 1, ring[first].n, stdout);
            struct cbuf t = ring[first];
            ring[first] = line;
            line = t;
            first = (first + 1) % held;
        } else {
            if (!(held & 63)) ring = cmd_realloc(ring, (held + 64) * sizeof(*ring));
            ring[held++] = line;
            line = (struct cbuf){0};
        }
    }
    for (size_t i = 0; i < held; i++) cbuf_free(&ring[i]);
    free(ring);
    cbuf_free(&line);
}

int main(int argc, char **argv)
{
    int c;
    bool bytes = false, from_end = false, quiet = false, verbose = false;
    long long count = 10;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "n:c:qv#", "lines:n bytes:c quiet:q verbose:v")) != -1) {
        if (c == 'q') quiet = true;
        if (c == 'v') verbose = true;
        if (c != 'n' && c != 'c' && c != '#') continue;
        const char *s = cmd_optarg;
        bytes = c == 'c';
        from_end = *s == '-';
        if (!cmd_size(s + from_end, &count) || count < 0) cmd_usage("'%s' is not a number", cmd_optarg);
    }
    int files = argc - cmd_optind;
    char *stdin_only[] = {"-", NULL}, **list = files ? argv + cmd_optind : stdin_only;
    bool titles = !quiet && (files > 1 || verbose), first = true;
    for (; *list; list++) {
        FILE *f = cmd_open(*list);
        if (!f) continue;
        if (titles) printf("%s==> %s <==\n", first ? "" : "\n", strcmp(*list, "-") ? *list : "standard input");
        first = false;
        if (from_end && !bytes) {
            all_but(f, count);
        } else if (from_end) {
            struct cbuf all = {0};
            char buf[8192];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), f)) > 0) cbuf_add(&all, buf, n);
            if ((long long)all.n > count) fwrite(all.s, 1, all.n - count, stdout);
            cbuf_free(&all);
        } else if (bytes) {
            char buf[8192];
            long long left = count;
            size_t n;
            while (left > 0 && (n = fread(buf, 1, left < (long long)sizeof(buf) ? (size_t)left : sizeof(buf), f)) > 0)
                fwrite(buf, 1, n, stdout), left -= n;
        } else {
            for (long long i = 0; i < count && (c = getc(f)) != EOF;) {
                putchar(c);
                i += c == '\n';
            }
        }
        cmd_close(f, *list);
    }
    return cmd_finish();
}
