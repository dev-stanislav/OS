/* cut - select parts of lines. */
#include <cmd.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: cut -f LIST [-d CHAR] [-s] [file...]\n"
    "       cut -c LIST | -b LIST [file...]\n"
    "Print selected fields, characters or bytes of each line.\n\n"
    "LIST is 1,3-5,-2,7-.\n"
    "  -d CHAR  field separator, a tab by default\n"
    "  -s  drop lines without a separator\n"
    "  --complement  everything except LIST\n"
    "  --output-delimiter=TEXT  put TEXT between the fields\n";

static struct { long from, to; } ranges[64];
static int range_count;
static bool complement;

static void parse_list(const char *s)
{
    range_count = 0;
    while (*s) {
        long from = 1, to = LONG_MAX;
        char *end;
        const char *start = s;
        if (*s >= '0' && *s <= '9') {
            from = to = strtol(s, &end, 10);
            s = end;
        }
        if (*s == '-') {
            to = LONG_MAX;
            if (*++s >= '0' && *s <= '9') to = strtol(s, &end, 10), s = end;
            else if (s == start + 1) cmd_usage("bad list");
        }
        if (s == start || from < 1 || to < from || (*s && *s++ != ',')) cmd_usage("bad list");
        if (range_count == (int)CMD_COUNT(ranges)) cmd_usage("list too long");
        ranges[range_count].from = from;
        ranges[range_count++].to = to;
    }
    if (!range_count) cmd_usage("empty list");
}

static bool wanted(long i)
{
    for (int k = 0; k < range_count; k++)
        if (i >= ranges[k].from && i <= ranges[k].to) return !complement;
    return complement;
}

int main(int argc, char **argv)
{
    int c, mode = 0;
    char separator = '\t';
    const char *joiner = NULL;
    bool only_separated = false;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "f:c:b:d:sCO:n", "fields:f characters:c bytes:b delimiter:d only-delimited:s "
                           "complement:C output-delimiter:O")) != -1) {
        if (c == 'f' || c == 'c' || c == 'b') {
            if (mode) cmd_usage("only one of -f, -c and -b is possible");
            mode = c;
            parse_list(cmd_optarg);
        }
        if (c == 'd') {
            if (!cmd_optarg[0] || cmd_optarg[1]) cmd_usage("-d needs a single character");
            separator = *cmd_optarg;
        }
        if (c == 's') only_separated = true;
        if (c == 'C') complement = true;
        if (c == 'O') joiner = cmd_optarg;
    }
    if (!mode) cmd_usage("one of -f, -c and -b is needed");
    char joiner_text[2] = {separator, 0};
    if (!joiner) joiner = joiner_text;
    char *stdin_only[] = {"-", NULL}, **files = cmd_optind < argc ? argv + cmd_optind : stdin_only;
    struct cbuf line = {0};
    for (; *files; files++) {
        FILE *f = cmd_open(*files);
        if (!f) continue;
        while (cmd_getline(f, &line, NULL)) {
            const char *s = line.s, *end = s + line.n;
            if (mode != 'f') {
                for (long i = 1; s < end; i++) {
                    const char *start = s;
                    if (mode == 'c') cmd_utf8_next(&s, end);
                    else s++;
                    if (wanted(i)) fwrite(start, 1, s - start, stdout);
                }
            } else if (!memchr(s, separator, line.n)) {
                if (only_separated) continue;
                fwrite(s, 1, line.n, stdout);
            } else {
                bool first = true;
                for (long i = 1; s <= end; i++) {
                    const char *stop = memchr(s, separator, end - s);
                    if (!stop) stop = end;
                    if (wanted(i)) {
                        if (!first) fputs(joiner, stdout);
                        fwrite(s, 1, stop - s, stdout);
                        first = false;
                    }
                    s = stop + 1;
                }
            }
            putchar('\n');
        }
        cmd_close(f, *files);
    }
    return cmd_finish();
}
