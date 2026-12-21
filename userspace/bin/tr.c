/* tr - replace or delete characters. */
#include <cmd.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: tr [-c] SET1 SET2      replace characters\n"
    "       tr [-c] -d SET1        delete characters\n"
    "       tr [-c] -s SET1        write repeated characters once\n"
    "Copy the input to the output and change characters.\n\n"
    "A set is a list with ranges (a-z), classes ([:upper:]) and escapes\n"
    "(\\n \\t \\\\ \\101).  -c uses all characters that are not in SET1.\n"
    "A short SET2 is extended with its last character (-t: SET1 is cut).\n";

struct set {
    uint32_t *c;
    size_t n;
};

static void push(struct set *s, uint32_t c)
{
    if (s->n >= 0x20000) cmd_diex(1, "character range too large");
    if (!(s->n & 255)) s->c = cmd_realloc(s->c, (s->n + 256) * sizeof(*s->c));
    s->c[s->n++] = c;
}

static uint32_t next(const char **s, const char *end)
{
    if (**s != '\\' || *s + 1 >= end) return cmd_utf8_next(s, end);
    const char *p = ++*s;
    if (*p >= '0' && *p <= '7') {
        uint32_t v = 0;
        for (int i = 0; i < 3 && **s >= '0' && **s <= '7'; i++) v = v * 8 + *(*s)++ - '0';
        return v & 0xff;
    }
    static const char from[] = "abfnrtv", to[] = "\a\b\f\n\r\t\v";
    const char *hit = strchr(from, *p);
    if (!hit) return cmd_utf8_next(s, end);
    ++*s;
    return (unsigned char)to[hit - from];
}

static struct set parse(const char *text)
{
    static const struct { const char *name; int (*test)(int); } classes[] = {
        {"alnum", isalnum}, {"alpha", isalpha}, {"blank", isblank}, {"cntrl", iscntrl}, {"digit", isdigit},
        {"graph", isgraph}, {"lower", islower}, {"print", isprint}, {"punct", ispunct}, {"space", isspace},
        {"upper", isupper}, {"xdigit", isxdigit},
    };
    struct set set = {0};
    const char *end = text + strlen(text);
    while (text < end) {
        const char *close;
        if (text[0] == '[' && text[1] == ':' && (close = strstr(text + 2, ":]"))) {
            size_t n = close - text - 2, i = 0;
            while (i < CMD_COUNT(classes) && (strlen(classes[i].name) != n || strncmp(classes[i].name, text + 2, n))) i++;
            if (i == CMD_COUNT(classes)) cmd_diex(1, "unknown class '%.*s'", (int)n, text + 2);
            for (int c = 0; c < 128; c++) if (classes[i].test(c)) push(&set, c);
            text = close + 2;
            continue;
        }
        uint32_t from = next(&text, end);
        if (*text == '-' && text + 1 < end) {
            text++;
            uint32_t to = next(&text, end);
            if (to < from) cmd_diex(1, "a range is in the wrong order");
            for (uint32_t c = from; c <= to; c++) push(&set, c);
        } else {
            push(&set, from);
        }
    }
    return set;
}

/* Position in the set, the last one wins as in other systems; -1 = missing. */
static long find(const struct set *set, uint32_t c)
{
    for (size_t i = set->n; i-- > 0;) if (set->c[i] == c) return (long)i;
    return -1;
}

int main(int argc, char **argv)
{
    int c;
    bool complement = false, delete = false, squeeze = false, truncate = false;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "+cCdst", "complement:c delete:d squeeze-repeats:s truncate-set1:t")) != -1) {
        if (c == 'c' || c == 'C') complement = true;
        if (c == 'd') delete = true;
        if (c == 's') squeeze = true;
        if (c == 't') truncate = true;
    }
    int n = argc - cmd_optind;
    if (n < 1) cmd_usage("missing set");
    if (n > 2 || (n == 2 && delete && !squeeze)) cmd_usage("too many sets");
    if (n == 1 && !delete && !squeeze) cmd_usage("missing second set");
    struct set a = parse(argv[cmd_optind]), b = {0};
    if (n == 2) b = parse(argv[cmd_optind + 1]);
    bool replace = n == 2 && !delete;
    if (replace && !b.n) cmd_diex(1, "the second set is empty");
    if (replace && truncate && a.n > b.n) a.n = b.n;
    /* Table for single bytes; other characters are looked up in the sets. */
    long table[128];
    for (int i = 0; i < 128; i++) table[i] = find(&a, i);
    const struct set *squeezed = n == 2 ? &b : &a;
    struct cbuf in = {0};
    uint32_t last = 0xffffffff;
    size_t got, kept = 0;
    char buf[8192];
    while ((got = fread(buf, 1, sizeof(buf), stdin)) > 0 || kept) {
        cbuf_add(&in, buf, got);
        const char *s = in.s, *end = s + in.n;
        while (s < end) {
            const char *start = s;
            /* A character may be split between two reads. */
            if ((unsigned char)*s >= 0xc0 && end - s < 4 && got) break;
            uint32_t ch = cmd_utf8_next(&s, end);
            bool raw = ch == 0xfffd && s - start == 1;          /* a byte that is not UTF-8 */
            if (raw) ch = 0x110000 + (unsigned char)*start;
            long at = ch < 128 ? table[ch] : find(&a, ch);
            bool hit = (at >= 0) != complement;
            if (hit && delete) continue;
            uint32_t out = ch;
            if (hit && replace) out = b.c[complement || at >= (long)b.n ? (long)b.n - 1 : at];
            if (squeeze && out == last && (find(squeezed, out) >= 0) != (complement && n == 1)) continue;
            last = out;
            if (out == ch) fwrite(start, 1, s - start, stdout);
            else {
                char utf8[4];
                fwrite(utf8, 1, cmd_utf8_put(utf8, out), stdout);
            }
        }
        kept = end - s;
        memmove(in.s, s, kept);
        in.n = kept;
        in.s[kept] = 0;
    }
    if (ferror(stdin)) cmd_err("input");
    return cmd_finish();
}
