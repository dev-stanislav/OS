/* grep - print lines that match a pattern. */
#include <cmd.h>
#include <errno.h>
#include <regex.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static const char help[] =
    "Usage: grep [options] pattern [file...]\n"
    "Print the lines that match a regular expression.\n\n"
    "  -i  ignore case                  -v  lines that do not match\n"
    "  -n  line numbers                 -c  only count the lines\n"
    "  -l  only names of matching files -L  names of files without a match\n"
    "  -r  search directories           -o  only the matching part\n"
    "  -w  whole words                  -x  whole lines\n"
    "  -E  extended expressions: + ? | ( ) { }\n"
    "  -F  plain text, no expression    -q  no output, only the exit status\n"
    "  -e PATTERN  (several are possible)    -f FILE  patterns from a file\n"
    "  -h, -H  never, always print file names\n"
    "  -s  no messages about missing files\n"
    "  -m N  stop after N lines         -A N, -B N, -C N  lines of context\n"
    "  --color[=always|auto|never]      --include=PATTERN  with -r\n\n"
    "Exit status: 0 if something matched, 1 if nothing, 2 after an error.\n";

struct pattern {
    char *text;
    size_t len;
    regex_t re;
};
static struct pattern *patterns;
static int count_patterns;
static bool ignore_case, invert, numbers, count_only, names_only, names_without, recursive, only_match, word,
            line_match, fixed, quiet, silent, color;
static int with_names = -1, before, after;
static long long max_lines = -1;
static const char *include;
static bool matched_any, had_error;

static void add_patterns(const char *text)
{
    /* Each line is a pattern of its own. */
    for (;;) {
        size_t n = strcspn(text, "\n");
        patterns = cmd_realloc(patterns, (count_patterns + 1) * sizeof(*patterns));
        patterns[count_patterns++] = (struct pattern){.text = cmd_strndup(text, n), .len = n};
        if (!text[n]) break;
        text += n + 1;
    }
}

static bool is_word_char(const char *line, size_t len, size_t at)
{
    if (at >= len) return false;
    unsigned char c = line[at];
    return c == '_' || c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static const char *find_text(const char *hay, size_t n, const struct pattern *p)
{
    if (!ignore_case) return p->len ? memmem(hay, n, p->text, p->len) : hay;
    for (size_t i = 0; i + p->len <= n; i++)
        if (!strncasecmp(hay + i, p->text, p->len)) return hay + i;
    return NULL;
}

/* First match of any pattern at or after `from`. */
static bool find_match(const char *line, size_t len, size_t from, size_t *start, size_t *end)
{
    bool found = false;
    for (int i = 0; i < count_patterns; i++) {
        struct pattern *p = &patterns[i];
        for (size_t at = from; at <= len;) {
            size_t so, eo;
            if (fixed) {
                const char *hit = find_text(line + at, len - at, p);
                if (!hit) break;
                so = hit - line;
                eo = so + p->len;
            } else {
                regmatch_t m;
                if (regexec(&p->re, line + at, 1, &m, at ? REG_NOTBOL : 0)) break;
                so = at + m.rm_so;
                eo = at + m.rm_eo;
            }
            bool good = true;
            if (word) good = !(so && is_word_char(line, len, so - 1)) && !is_word_char(line, len, eo);
            if (line_match) good = so == 0 && eo == len;
            if (!good) {
                /* A shorter match at the same place might be a word, but a
                 * later start covers the cases people meet. */
                at = so + 1;
                continue;
            }
            if (!found || so < *start || (so == *start && eo > *end)) *start = so, *end = eo;
            found = true;
            break;
        }
    }
    return found;
}

static void prefix(const char *name, long number, char mark)
{
    if (with_names > 0) printf(color ? "\033[35m%s\033[36m%c\033[0m" : "%s%c", name, mark);
    if (numbers) printf(color ? "\033[32m%ld\033[36m%c\033[0m" : "%ld%c", number, mark);
}

static void print_line(const char *name, long number, const struct cbuf *line, bool hit)
{
    size_t so, eo, at = 0;
    if (only_match) {
        if (!hit || invert) return;
        while (at <= line->n && find_match(line->s, line->n, at, &so, &eo)) {
            if (eo > so) {
                prefix(name, number, ':');
                if (color) printf("\033[1;31m%.*s\033[0m\n", (int)(eo - so), line->s + so);
                else printf("%.*s\n", (int)(eo - so), line->s + so);
            }
            at = eo > so ? eo : eo + 1;
        }
        return;
    }
    prefix(name, number, hit ? ':' : '-');
    if (color && hit && !invert)
        while (at <= line->n && find_match(line->s, line->n, at, &so, &eo)) {
            fwrite(line->s + at, 1, so - at, stdout);
            if (eo > so) printf("\033[1;31m%.*s\033[0m", (int)(eo - so), line->s + so);
            else if (so < line->n) putchar(line->s[so]), eo++;
            else break;
            at = eo;
        }
    if (at < line->n) fwrite(line->s + at, 1, line->n - at, stdout);
    putchar('\n');
}

static void search(FILE *f, const char *name)
{
    struct cbuf line = {0}, *ring = cmd_alloc((before + 1) * sizeof(*ring));
    long number = 0, hits = 0, last_printed = 0;
    int pending = 0;
    bool binary = false, stop = false;
    size_t so, eo;
    while (!stop && cmd_getline(f, &line, NULL)) {
        number++;
        if (!binary && memchr(line.s, 0, line.n)) binary = true;
        bool hit = find_match(line.s, line.n, 0, &so, &eo) != invert;
        if (hit) {
            hits++;
            matched_any = true;
            if (quiet || names_only || names_without) break;
            if (max_lines >= 0 && hits >= max_lines) stop = true;
            if (count_only) continue;
            if (binary) {
                fprintf(stderr, "grep: %s: binary file matches\n", name);
                break;
            }
            if ((before || after) && last_printed && number - before > last_printed + 1) puts("--");
            for (long k = number - before; k < number; k++)
                if (k > last_printed && k > 0) print_line(name, k, &ring[k % (before + 1)], false);
            print_line(name, number, &line, true);
            last_printed = number;
            pending = after;
        } else if (pending > 0 && !count_only) {
            print_line(name, number, &line, false);
            last_printed = number;
            pending--;
        }
        if (before) {
            struct cbuf *slot = &ring[number % (before + 1)];
            cbuf_reset(slot);
            cbuf_add(slot, line.s, line.n);
        }
    }
    if (count_only && !quiet && !names_only && !names_without) {
        if (with_names > 0) printf("%s:", name);
        printf("%ld\n", hits);
    }
    if (names_only && hits) puts(name);
    if (names_without && !hits) puts(name);
    cbuf_free(&line);
    for (int i = 0; i <= before; i++) cbuf_free(&ring[i]);
    free(ring);
}

static void search_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        if (!silent) cmd_err("%s", path);
        had_error = true;
        return;
    }
    search(f, path);
    if (ferror(f)) {
        if (!silent) cmd_err("%s", path);
        had_error = true;
    }
    fclose(f);
}

static int visit(const struct cmd_entry *e, void *context)
{
    (void)context;
    if (S_ISREG(e->st.st_mode) && (!include || cmd_match(include, cmd_basename(e->path), 0))) search_file(e->path);
    return quiet && matched_any ? CMD_WALK_STOP : CMD_WALK_NEXT;
}

static int count_argument(const char *s)
{
    long long n;
    if (!cmd_number(s, 0, 100000, &n)) cmd_usage("'%s' is not a line count", s);
    return (int)n;
}

int main(int argc, char **argv)
{
    int c, flags = 0;
    cmd_usage_status = 2;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "ivnclLrRowxEFGe:f:qhHsm:A:B:C:k?I:#",
                           "ignore-case:i invert-match:v line-number:n count:c files-with-matches:l "
                           "files-without-match:L recursive:r only-matching:o word-regexp:w line-regexp:x "
                           "extended-regexp:E fixed-strings:F regexp:e file:f quiet:q silent:q no-filename:h "
                           "with-filename:H no-messages:s max-count:m after-context:A before-context:B "
                           "context:C color:k colour:k include:I")) != -1) {
        switch (c) {
        case 'i': ignore_case = true; break;
        case 'v': invert = true; break;
        case 'n': numbers = true; break;
        case 'c': count_only = true; break;
        case 'l': names_only = true; break;
        case 'L': names_without = true; break;
        case 'r': case 'R': recursive = true; break;
        case 'o': only_match = true; break;
        case 'w': word = true; break;
        case 'x': line_match = true; break;
        case 'E': flags |= REG_EXTENDED; fixed = false; break;
        case 'G': flags &= ~REG_EXTENDED; fixed = false; break;
        case 'F': fixed = true; break;
        case 'e': add_patterns(cmd_optarg); break;
        case 'f': {
            FILE *f = cmd_open(cmd_optarg);
            struct cbuf line = {0};
            if (!f) return 2;
            while (cmd_getline(f, &line, NULL)) add_patterns(line.s);
            if (!patterns) patterns = cmd_alloc(1);     /* matches nothing */
            cbuf_free(&line);
            cmd_close(f, cmd_optarg);
            break;
        }
        case 'q': quiet = true; break;
        case 'h': with_names = 0; break;
        case 'H': with_names = 1; break;
        case 's': silent = true; break;
        case 'm': max_lines = count_argument(cmd_optarg); break;
        case 'A': after = count_argument(cmd_optarg); break;
        case 'B': before = count_argument(cmd_optarg); break;
        case 'C': case '#': before = after = count_argument(cmd_optarg); break;
        case 'I': include = cmd_optarg; break;
        case 'k':
            if (!cmd_optarg || !strcmp(cmd_optarg, "always")) color = true;
            else if (!strcmp(cmd_optarg, "never")) color = false;
            else if (!strcmp(cmd_optarg, "auto")) color = cmd_want_color(stdout);
            else cmd_usage("--color=%s: use always, auto or never", cmd_optarg);
        }
    }
    if (!patterns) {
        if (cmd_optind >= argc) cmd_usage("missing pattern");
        add_patterns(argv[cmd_optind++]);
    }
    if (ignore_case) flags |= REG_ICASE;
    for (int i = 0; i < count_patterns && !fixed; i++) {
        int code = regcomp(&patterns[i].re, patterns[i].text, flags);
        if (code) {
            char text[128];
            regerror(code, &patterns[i].re, text, sizeof(text));
            cmd_diex(2, "%s: %s", patterns[i].text, text);
        }
    }
    int files = argc - cmd_optind;
    if (max_lines == 0) return 1;
    if (with_names < 0) with_names = files > 1 || recursive;
    if (!files && recursive) cmd_walk(".", 0, visit, NULL);
    else if (!files) search(stdin, "(standard input)");
    for (int i = cmd_optind; i < argc && !(quiet && matched_any); i++) {
        if (!strcmp(argv[i], "-")) search(stdin, "(standard input)");
        else if (!cmd_is_dir(argv[i])) search_file(argv[i]);
        else if (recursive) cmd_walk(argv[i], CMD_WALK_FOLLOW_ROOT, visit, NULL);
        else if (!silent) fprintf(stderr, "grep: %s: is a directory (use -r)\n", argv[i]);
    }
    int written = cmd_finish();
    if (quiet && matched_any) return 0;
    if (had_error || (cmd_status && written)) return 2;
    return !matched_any;
}
