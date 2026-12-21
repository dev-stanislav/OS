/* gzip and gunzip.  The same source builds both: gunzip/gunzip.c defines GUNZIP. */
#include <archive/deflate.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef GUNZIP
#define GUNZIP 0
#endif
#define NAME (GUNZIP ? "gunzip" : "gzip")

static bool decompress = GUNZIP, to_stdout, keep, force, test, verbose, no_name;
static int level = 6;

static void usage(FILE *f)
{
    fprintf(f, "usage: %s [-cdfkntv] [-1 ... -9] [file ...]\n"
               "  -c  write to standard output, keep the files\n"
               "  -d  decompress\n"
               "  -f  overwrite existing files\n"
               "  -k  keep the original files\n"
               "  -n  do not store the name and time\n"
               "  -t  test the integrity\n"
               "  -v  show sizes\n"
               "Without files standard input is processed.\n", NAME);
}
static bool complain(const char *path, const char *what)
{
    fprintf(stderr, "%s: %s: %s\n", NAME, path, what);
    return false;
}

static ssize_t read_some(int fd, void *buf, size_t n)
{
    ssize_t r;
    do r = read(fd, buf, n);
    while (r < 0 && errno == EINTR);
    return r;
}
static bool write_all(int fd, const uint8_t *p, size_t n)
{
    while (n) {
        ssize_t r = write(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        p += r;
        n -= (size_t)r;
    }
    return true;
}

struct totals { uint64_t in, out; };
static uint8_t in_buf[65536], out_buf[65536];

static bool pack(int in, int out, const char *path, const char *name, uint32_t mtime,
                 struct totals *t)
{
    arc_deflate *s = arc_deflate_new(ARC_GZIP, level);
    if (!s) return complain(path, "out of memory");
    if (!no_name) arc_deflate_gzip_header(s, name, mtime);
    const char *problem = NULL;
    size_t left = 0;
    const uint8_t *next = in_buf;
    bool end = false;
    for (int result = ARC_OK; result != ARC_END && !problem;) {
        if (!left && !end) {
            ssize_t n = read_some(in, in_buf, sizeof(in_buf));
            if (n < 0) { problem = strerror(errno); break; }
            end = n == 0;
            left = (size_t)n;
            next = in_buf;
            t->in += left;
        }
        uint8_t *to = out_buf;
        size_t room = sizeof(out_buf);
        result = arc_deflate_run(s, &next, &left, &to, &room, end);
        size_t n = sizeof(out_buf) - room;
        t->out += n;
        if (n && !write_all(out, out_buf, n)) problem = strerror(errno);
    }
    arc_deflate_free(s);
    return problem ? complain(path, problem) : true;
}

/* out = -1 only tests. */
static bool unpack(int in, int out, const char *path, struct totals *t)
{
    arc_inflate *s = arc_inflate_new(ARC_GZIP);
    if (!s) return complain(path, "out of memory");
    const char *problem = NULL;
    size_t left = 0;
    const uint8_t *next = in_buf;
    bool end = false;
    for (;;) {
        if (!left && !end) {
            ssize_t n = read_some(in, in_buf, sizeof(in_buf));
            if (n < 0) { problem = strerror(errno); break; }
            end = n == 0;
            left = (size_t)n;
            next = in_buf;
            t->in += left;
        }
        uint8_t *to = out_buf;
        size_t room = sizeof(out_buf);
        int result = arc_inflate_run(s, &next, &left, &to, &room);
        size_t n = sizeof(out_buf) - room;
        t->out += n;
        if (n && out >= 0 && !write_all(out, out_buf, n)) { problem = strerror(errno); break; }
        if (result == ARC_ERROR) { problem = arc_inflate_error(s); break; }
        if (result == ARC_OK && end && !n) { problem = "unexpected end of file"; break; }
        if (result != ARC_END) continue;
        /* Another member may follow; padding and other data are ignored. */
        int first = arc_inflate_peek(s);
        if (first < 0 && !left && !end) {
            ssize_t more = read_some(in, in_buf, sizeof(in_buf));
            if (more < 0) { problem = strerror(errno); break; }
            end = more == 0;
            left = (size_t)more;
            next = in_buf;
            t->in += left;
        }
        if (first < 0 && left) first = next[0];
        if (first != 0x1F) break;
        arc_inflate_next(s);
    }
    bool ok = problem ? complain(path, problem) : true;
    arc_inflate_free(s);
    return ok;
}

static void report(const char *path, const struct totals *t)
{
    uint64_t plain = decompress ? t->out : t->in, packed = decompress ? t->in : t->out;
    int tenths = plain ? (int)(1000 - (int64_t)(packed * 1000 / plain)) : 0;
    fprintf(stderr, "%s: %s%d.%d%% smaller (%llu -> %llu bytes)\n", path, tenths < 0 ? "-" : "",
            abs(tenths) / 10, abs(tenths) % 10, (unsigned long long)plain, (unsigned long long)packed);
}

static bool output_name(const char *path, char *out, size_t size)
{
    size_t n = strlen(path);
    if (!decompress) return (size_t)snprintf(out, size, "%s.gz", path) < size;
    if (n > 4 && !strcmp(path + n - 4, ".tgz"))
        return (size_t)snprintf(out, size, "%.*s.tar", (int)(n - 4), path) < size;
    if (n > 3 && !strcmp(path + n - 3, ".gz") && path[n - 4] != '/')
        return (size_t)snprintf(out, size, "%.*s", (int)(n - 3), path) < size;
    return false;
}

static bool process(const char *path)
{
    struct totals t = {0, 0};
    struct stat st;
    char target[1100];
    int in = open(path, O_RDONLY | O_CLOEXEC);
    if (in < 0 || fstat(in, &st) < 0) {
        complain(path, strerror(errno));
        if (in >= 0) close(in);
        return false;
    }
    const char *problem = NULL;
    size_t n = strlen(path);
    if (S_ISDIR(st.st_mode)) problem = "is a directory";
    else if (!to_stdout && !test && !S_ISREG(st.st_mode)) problem = "is not a regular file";
    else if (!decompress && !to_stdout && n > 3 && !strcmp(path + n - 3, ".gz") && !force)
        problem = "already has the ending .gz";
    else if (!to_stdout && !test && !output_name(path, target, sizeof(target)))
        problem = "unknown ending, use -c";
    if (problem) {
        close(in);
        return complain(path, problem);
    }
    const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path;
    bool ok;
    if (to_stdout || test) {
        ok = decompress ? unpack(in, test ? -1 : STDOUT_FILENO, path, &t)
                        : pack(in, STDOUT_FILENO, path, name, (uint32_t)st.st_mtime, &t);
    } else {
        if (force) unlink(target);
        int out = open(target, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (out < 0) {
            close(in);
            return complain(target, errno == EEXIST ? "exists already (use -f)" : strerror(errno));
        }
        ok = decompress ? unpack(in, out, path, &t)
                        : pack(in, out, path, name, (uint32_t)st.st_mtime, &t);
        fchmod(out, st.st_mode & 0777);
        if (close(out) < 0 && ok) ok = complain(target, strerror(errno));
        struct timespec times[2] = {{.tv_sec = st.st_mtime}, {.tv_sec = st.st_mtime}};
        utimensat(AT_FDCWD, target, times, 0);
        if (!ok) unlink(target);
        else if (!keep) unlink(path);
    }
    close(in);
    if (ok && verbose) report(path, &t);
    return ok;
}

int main(int argc, char **argv)
{
    int c;
    while ((c = getopt(argc, argv, "cdfhkntv123456789")) != -1) {
        switch (c) {
        case 'c': to_stdout = true; break;
        case 'd': decompress = true; break;
        case 'f': force = true; break;
        case 'k': keep = true; break;
        case 'n': no_name = true; break;
        case 't': test = decompress = true; break;
        case 'v': verbose = true; break;
        case 'h': usage(stdout); return 0;
        case '?': usage(stderr); return 2;
        default: level = c - '0'; break;
        }
    }
    if (optind == argc) {
        struct totals t = {0, 0};
        if (!decompress && isatty(STDOUT_FILENO) && !force) {
            fprintf(stderr, "%s: compressed data is not written to a terminal\n", NAME);
            return 2;
        }
        bool ok = decompress ? unpack(STDIN_FILENO, test ? -1 : STDOUT_FILENO, "standard input", &t)
                             : pack(STDIN_FILENO, STDOUT_FILENO, "standard input", "", 0, &t);
        return !ok;
    }
    bool ok = true;
    for (int i = optind; i < argc; i++) ok = process(argv[i]) && ok;
    return !ok;
}
