/* sort - sort lines. */
#include <cmd.h>
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static const char help[] =
    "Usage: sort [options] [file...]\n"
    "Sort lines (byte order unless told otherwise).\n\n"
    "  -n  by number                    -h  by size: 2K, 1.5M, 3G\n"
    "  -r  descending                   -u  drop equal lines\n"
    "  -f  ignore case                  -b  ignore leading blanks\n"
    "  -k F[.C][opts][,F[.C][opts]]  sort by fields F (and characters C)\n"
    "  -t CHAR  field separator (default: blanks)\n"
    "  -s  keep the order of equal lines  -V  version numbers\n"
    "  -c  only check the order         -o FILE  write to FILE\n";

struct order {
    bool numeric, human, reverse, fold, blanks, version, any;
};
struct key {
    int field, character, end_field, end_character;     /* end_field 0: end of line */
    struct order how;
};
struct line {
    char *text;
    size_t len;
};
static struct key keys[16];
static int key_count, separator = -1;
static struct order global;
static bool unique, stable;

static const char *parse_order(const char *s, struct order *o)
{
    for (;; s++) {
        if (*s == 'n') o->numeric = true;
        else if (*s == 'h') o->human = true;
        else if (*s == 'r') o->reverse = true;
        else if (*s == 'f') o->fold = true;
        else if (*s == 'b') o->blanks = true;
        else if (*s == 'V') o->version = true;
        else return s;
        o->any = true;
    }
}

static void parse_key(const char *text)
{
    if (key_count == (int)CMD_COUNT(keys)) cmd_diex(2, "too many keys");
    struct key *k = &keys[key_count++];
    char *end;
    k->field = (int)strtol(text, &end, 10);
    k->character = 1;
    if (*end == '.') k->character = (int)strtol(end + 1, &end, 10);
    const char *s = parse_order(end, &k->how);
    if (k->field < 1 || k->character < 1) cmd_diex(2, "-k %s: fields count from 1", text);
    if (*s == ',') {
        k->end_field = (int)strtol(s + 1, &end, 10);
        if (k->end_field < 1) cmd_diex(2, "-k %s: fields count from 1", text);
        if (*end == '.') k->end_character = (int)strtol(end + 1, &end, 10);
        s = parse_order(end, &k->how);
    }
    if (*s) cmd_diex(2, "-k %s: not understood", text);
}

/* Start of a field; blanks before it belong to it unless -t is used. */
static const char *field_start(const char *s, const char *end, int field)
{
    while (--field > 0 && s < end) {
        if (separator >= 0) {
            const char *hit = memchr(s, separator, end - s);
            s = hit ? hit + 1 : end;
        } else {
            while (s < end && isblank((unsigned char)*s)) s++;
            while (s < end && !isblank((unsigned char)*s)) s++;
        }
    }
    return s;
}

static void key_range(const struct key *k, const struct line *l, const char **from, const char **to)
{
    const char *end = l->text + l->len, *s = field_start(l->text, end, k->field);
    if (k->how.blanks || global.blanks) while (s < end && isblank((unsigned char)*s)) s++;
    *from = end - s < k->character - 1 ? end : s + k->character - 1;
    *to = end;
    if (!k->end_field) return;
    s = field_start(l->text, end, k->end_field);
    if (k->end_character) {
        if (k->how.blanks || global.blanks) while (s < end && isblank((unsigned char)*s)) s++;
        *to = end - s < k->end_character ? end : s + k->end_character;
    } else {
        const char *next = field_start(l->text, end, k->end_field + 1);
        *to = separator >= 0 && next > s && (next < end || next[-1] == separator) ? next - 1 : next;
    }
    if (*to < *from) *to = *from;
}

/* Compares decimal numbers of any length without rounding. */
static int compare_numbers(const char *a, const char *ae, const char *b, const char *be, bool human)
{
    struct { bool negative; const char *digits, *fraction; int n, f, unit; } x[2];
    for (int i = 0; i < 2; i++) {
        const char *s = i ? b : a, *e = i ? be : ae;
        memset(&x[i], 0, sizeof(x[i]));
        while (s < e && isblank((unsigned char)*s)) s++;
        if (s < e && *s == '-') x[i].negative = true, s++;
        while (s < e && *s == '0') s++;
        x[i].digits = s;
        while (s < e && isdigit((unsigned char)*s)) s++, x[i].n++;
        if (s < e && *s == '.') {
            x[i].fraction = ++s;
            while (s < e && isdigit((unsigned char)*s)) s++, x[i].f++;
            while (x[i].f && x[i].fraction[x[i].f - 1] == '0') x[i].f--;
        }
        const char *hit = human && s < e && *s ? strchr("KMGTPE", toupper((unsigned char)*s)) : NULL;
        if (hit && (x[i].n || x[i].f)) x[i].unit = 1 + (int)(hit - "KMGTPE");
        if (!x[i].n && !x[i].f) x[i].negative = false;
    }
    int sign = x[0].negative ? -1 : 1, d;
    if (x[0].negative != x[1].negative) return x[0].negative ? -1 : 1;
    if ((d = x[0].unit - x[1].unit) || (d = x[0].n - x[1].n)) return sign * d;
    if (x[0].n && (d = memcmp(x[0].digits, x[1].digits, x[0].n))) return sign * d;
    int n = x[0].f < x[1].f ? x[0].f : x[1].f;
    if (n && (d = memcmp(x[0].fraction, x[1].fraction, n))) return sign * d;
    return sign * (x[0].f - x[1].f);
}

static int compare_versions(const char *a, const char *ae, const char *b, const char *be)
{
    while (a < ae && b < be) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            const char *as, *bs;
            while (a < ae && *a == '0') a++;
            while (b < be && *b == '0') b++;
            for (as = a; a < ae && isdigit((unsigned char)*a);) a++;
            for (bs = b; b < be && isdigit((unsigned char)*b);) b++;
            if (a - as != b - bs) return a - as < b - bs ? -1 : 1;
            int d = memcmp(as, bs, a - as);
            if (d) return d;
        } else {
            if (*a != *b) return (unsigned char)*a - (unsigned char)*b;
            a++, b++;
        }
    }
    return (a < ae) - (b < be);
}

static int compare_text(const char *a, const char *ae, const char *b, const char *be, const struct order *o)
{
    if (o->blanks) {
        while (a < ae && isblank((unsigned char)*a)) a++;
        while (b < be && isblank((unsigned char)*b)) b++;
    }
    if (o->numeric || o->human) return compare_numbers(a, ae, b, be, o->human);
    if (o->version) return compare_versions(a, ae, b, be);
    size_t n = ae - a < be - b ? ae - a : be - b;
    int d = 0;
    if (!o->fold) d = n ? memcmp(a, b, n) : 0;
    else for (size_t i = 0; i < n && !d; i++) d = toupper((unsigned char)a[i]) - toupper((unsigned char)b[i]);
    return d ? d : (ae - a > be - b) - (ae - a < be - b);
}

static int compare_keys(const struct line *a, const struct line *b)
{
    for (int i = 0; i < key_count; i++) {
        const struct order *o = keys[i].how.any ? &keys[i].how : &global;
        const char *as, *ae, *bs, *be;
        key_range(&keys[i], a, &as, &ae);
        key_range(&keys[i], b, &bs, &be);
        int d = compare_text(as, ae, bs, be, o);
        if (d) return o->reverse ? -d : d;
    }
    if (key_count) return 0;
    int d = compare_text(a->text, a->text + a->len, b->text, b->text + b->len, &global);
    return global.reverse ? -d : d;
}

static int compare_lines(const struct line *a, const struct line *b)
{
    static const struct order plain;
    int d = compare_keys(a, b);
    if (d || stable || unique) return d;
    d = compare_text(a->text, a->text + a->len, b->text, b->text + b->len, &plain);
    return global.reverse ? -d : d;
}

/* Merge sort: stable, and its time does not depend on the input. */
static void merge_sort(struct line *v, struct line *spare, size_t n)
{
    if (n < 2) return;
    size_t half = n / 2, i = 0, j = half, k = 0;
    merge_sort(v, spare, half);
    merge_sort(v + half, spare, n - half);
    if (compare_lines(&v[half - 1], &v[half]) <= 0) return;
    while (i < half && j < n) spare[k++] = compare_lines(&v[i], &v[j]) <= 0 ? v[i++] : v[j++];
    while (i < half) spare[k++] = v[i++];
    memcpy(v, spare, k * sizeof(*v));
}

int main(int argc, char **argv)
{
    int c;
    bool check = false;
    const char *output = NULL;
    struct line *lines = NULL;
    size_t n = 0, cap = 0;
    cmd_usage_status = 2;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "nhrufbk:t:sVco:", "numeric-sort:n human-numeric-sort:h reverse:r unique:u "
                           "ignore-case:f ignore-leading-blanks:b key:k field-separator:t stable:s version-sort:V "
                           "check:c output:o")) != -1) {
        char letter[2] = {(char)c, 0};
        switch (c) {
        case 'u': unique = true; break;
        case 's': stable = true; break;
        case 'c': check = true; break;
        case 'o': output = cmd_optarg; break;
        case 'k': parse_key(cmd_optarg); break;
        case 't':
            separator = !strcmp(cmd_optarg, "\\t") ? '\t' : (unsigned char)cmd_optarg[0];
            if (!cmd_optarg[0] || (cmd_optarg[1] && separator != '\t')) cmd_usage("-t needs a single character");
            break;
        default: parse_order(letter, &global);
        }
    }
    char *stdin_only[] = {"-", NULL}, **files = cmd_optind < argc ? argv + cmd_optind : stdin_only;
    for (; *files; files++) {
        FILE *f = cmd_open(*files);
        struct cbuf b = {0};
        if (!f) return 2;
        while (cmd_getline(f, &b, NULL)) {
            if (n == cap) lines = cmd_realloc(lines, (cap = cap ? cap * 2 : 256) * sizeof(*lines));
            lines[n].text = cmd_alloc(b.n + 1);
            memcpy(lines[n].text, b.s, b.n + 1);
            lines[n].len = b.n;
            if (check && n && compare_lines(&lines[n - 1], &lines[n]) >= (unique ? 0 : 1)) {
                cmd_errx("%s:%zu: disorder: %s", *files, n + 1, b.s);
                return 1;
            }
            n++;
        }
        cbuf_free(&b);
        cmd_close(f, *files);
    }
    if (check) return cmd_status ? 2 : 0;
    struct line *spare = cmd_alloc((n + 1) * sizeof(*spare));
    merge_sort(lines, spare, n);
    /* Opened only now: -o may name one of the input files. */
    if (output && !freopen(output, "w", stdout)) cmd_die(2, "%s", output);
    for (size_t i = 0, last = 0; i < n; i++) {
        if (unique && i && !compare_keys(&lines[last], &lines[i])) continue;
        fwrite(lines[i].text, 1, lines[i].len, stdout);
        putchar('\n');
        last = i;
    }
    return cmd_finish() ? 2 : 0;
}
