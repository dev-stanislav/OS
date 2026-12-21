/* uniq - drop repeated lines. */
#include <cmd.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char help[] =
    "Usage: uniq [-cdui] [-f N] [-s N] [input [output]]\n"
    "Print lines that follow each other and are equal only once.\n\n"
    "  -c  with the number of repetitions   -d  only repeated lines\n"
    "  -u  only lines that are not repeated -i  ignore case\n"
    "  -f N  ignore the first N fields      -s N  ignore the first N characters\n";

static bool counts, repeated, single, fold;
static long long fields, chars;

static const char *key(const struct cbuf *line)
{
    const char *s = line->s;
    for (long long i = 0; i < fields; i++) {
        while (isblank((unsigned char)*s)) s++;
        while (*s && !isblank((unsigned char)*s)) s++;
    }
    for (long long i = 0; i < chars && *s; i++) s++;
    return s;
}

static void show(const struct cbuf *line, long count)
{
    if (!count || (repeated && count == 1) || (single && count > 1)) return;
    if (counts) printf("%7ld ", count);
    fwrite(line->s, 1, line->n, stdout);
    putchar('\n');
}

int main(int argc, char **argv)
{
    int c;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "cduif:s:", "count:c repeated:d unique:u ignore-case:i skip-fields:f "
                           "skip-chars:s")) != -1) {
        if (c == 'c') counts = true;
        if (c == 'd') repeated = true;
        if (c == 'u') single = true;
        if (c == 'i') fold = true;
        if (c == 'f' && !cmd_number(cmd_optarg, 0, 1 << 30, &fields)) cmd_usage("-f needs a number");
        if (c == 's' && !cmd_number(cmd_optarg, 0, 1 << 30, &chars)) cmd_usage("-s needs a number");
    }
    if (argc - cmd_optind > 2) cmd_usage("too many files");
    const char *input = cmd_optind < argc ? argv[cmd_optind] : "-";
    FILE *f = cmd_open(input);
    if (!f) return 1;
    if (argc - cmd_optind == 2 && !freopen(argv[cmd_optind + 1], "w", stdout)) cmd_die(1, "%s", argv[cmd_optind + 1]);
    struct cbuf previous = {0}, line = {0};
    long count = 0;
    while (cmd_getline(f, &line, NULL)) {
        if (count && !(fold ? strcasecmp(key(&line), key(&previous)) : strcmp(key(&line), key(&previous)))) {
            count++;
            continue;
        }
        show(&previous, count);
        struct cbuf t = previous;
        previous = line;
        line = t;
        count = 1;
    }
    show(&previous, count);
    cmd_close(f, input);
    return cmd_finish();
}
