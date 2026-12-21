/* getopt() and getopt_long() with GNU argument permutation. */
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *optarg;
int optind = 1, opterr = 1, optopt;
static int pos;                         /* inside a group such as -abc */

static int complain(char *const argv[], const char *opts, const char *msg, const char *opt, size_t n)
{
    if (opterr && *opts != ':') fprintf(stderr, "%s: %s -- '%.*s'\n", argv[0], msg, (int)n, opt);
    return '?';
}

static int short_option(int argc, char *const argv[], const char *opts)
{
    const char *arg = argv[optind];
    if (!pos) pos = 1;
    unsigned char c = (unsigned char)arg[pos++];
    const char *at = pos - 1 + arg;
    int last = !arg[pos];
    const char *spec = c == ':' ? 0 : strchr(opts, c);
    if (!spec) {
        optopt = c;
        if (last) optind++, pos = 0;
        return complain(argv, opts, "invalid option", at, 1);
    }
    if (spec[1] != ':') {
        if (last) optind++, pos = 0;
        return c;
    }
    optarg = last ? 0 : (char *)arg + pos;
    optind++;
    pos = 0;
    if (spec[2] == ':' || optarg) return c;     /* optional: only "-ovalue" */
    if (optind < argc) {
        optarg = argv[optind++];
        return c;
    }
    optopt = c;
    complain(argv, opts, "option requires an argument", at, 1);
    return *opts == ':' ? ':' : '?';
}

static int long_option(int argc, char *const argv[], const char *opts, const struct option *longs,
                       int *index, const char *name, int single)
{
    size_t len = strcspn(name, "=");
    int match = -1, ambiguous = 0;
    for (int i = 0; longs[i].name; i++) {
        if (strncmp(longs[i].name, name, len)) continue;
        if (!longs[i].name[len]) {
            match = i;
            ambiguous = 0;
            break;
        }
        if (match < 0) match = i;
        else if (longs[i].val != longs[match].val || longs[i].flag != longs[match].flag ||
                 longs[i].has_arg != longs[match].has_arg)
            ambiguous = 1;
    }
    if (match < 0 && single && strchr(opts, name[0]) && name[0] != ':') return -2;
    optind++;
    pos = 0;
    optopt = 0;
    if (match < 0 || ambiguous)
        return complain(argv, opts, ambiguous ? "ambiguous option" : "unrecognized option", name, len);
    const struct option *o = &longs[match];
    optopt = o->val;
    if (name[len]) {
        if (o->has_arg == no_argument)
            return complain(argv, opts, "option doesn't allow an argument", name, len);
        optarg = (char *)name + len + 1;
    } else if (o->has_arg == required_argument) {
        if (optind >= argc) {
            complain(argv, opts, "option requires an argument", name, len);
            return *opts == ':' ? ':' : '?';
        }
        optarg = argv[optind++];
    }
    if (index) *index = match;
    if (!o->flag) return o->val;
    *o->flag = o->val;
    return 0;
}

static int next_option(int argc, char *const argv[], const char *opts, const struct option *longs,
                       int *index, int single)
{
    const char *arg = argv[optind];
    if (!pos && longs && arg[1] == '-') return long_option(argc, argv, opts, longs, index, arg + 2, 0);
    if (!pos && longs && single) {
        int r = long_option(argc, argv, opts, longs, index, arg + 1, 1);
        if (r != -2) return r;
    }
    return short_option(argc, argv, opts);
}

/* Moves argv[from..to) in front of argv[dest]. */
static void rotate(char **argv, int dest, int from, int to)
{
    for (; from < to; from++, dest++) {
        char *item = argv[from];
        memmove(argv + dest + 1, argv + dest, (size_t)(from - dest) * sizeof(*argv));
        argv[dest] = item;
    }
}

static int is_option(const char *arg) { return arg[0] == '-' && arg[1]; }

static int parse(int argc, char *const argv[], const char *opts, const struct option *longs,
                 int *index, int single)
{
    if (!optind) optind = 1, pos = 0;
    int mode = *opts == '+' || *opts == '-' ? *opts++ : getenv("POSIXLY_CORRECT") ? '+' : 0;
    optarg = 0;
    if (pos) return next_option(argc, argv, opts, longs, index, single);
    int first = optind;
    if (!mode) while (optind < argc && !is_option(argv[optind])) optind++;
    if (optind >= argc) {
        optind = first < argc ? first : argc;
        return -1;
    }
    if (!is_option(argv[optind])) {
        if (mode != '-') return -1;
        optarg = argv[optind++];
        return 1;
    }
    int start = optind, r;
    if (!strcmp(argv[optind], "--")) {
        optind++;
        r = -1;
    } else {
        r = next_option(argc, argv, opts, longs, index, single);
    }
    if (first == start) return r;
    /* Operands were skipped: move what was consumed in front of them.  Inside
     * a group (-abc) the whole word moves now and is read further there. */
    int end = pos ? start + 1 : optind;
    rotate((char **)argv, first, start, end);
    optind = first + (end - start) - (pos ? 1 : 0);
    return r;
}

int getopt(int argc, char *const argv[], const char *opts) { return parse(argc, argv, opts, 0, 0, 0); }
int getopt_long(int argc, char *const argv[], const char *opts, const struct option *longs, int *index)
{
    return parse(argc, argv, opts, longs, index, 0);
}
int getopt_long_only(int argc, char *const argv[], const char *opts, const struct option *longs,
                     int *index)
{
    return parse(argc, argv, opts, longs, index, 1);
}
