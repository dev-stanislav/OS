#define _GNU_SOURCE
#include "test.h"
#include <fnmatch.h>
#include <glob.h>
#include <regex.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The structures of the MiniOS header (lib/c/include/regex.h). */
struct ml_regex { size_t nsub; void *opaque; };
struct ml_match { ptrdiff_t so, eo; };
int ml_regcomp(struct ml_regex *, const char *, int);
int ml_regexec(const struct ml_regex *, const char *, size_t, struct ml_match *, int);
void ml_regfree(struct ml_regex *);
size_t ml_regerror(int, const struct ml_regex *, char *, size_t);
int ml_fnmatch(const char *, const char *, int);
struct ml_glob { size_t pathc; char **pathv; size_t offs; };
int ml_glob(const char *, int, int (*)(const char *, int), struct ml_glob *);
void ml_globfree(struct ml_glob *);

static void append(char *s, const char *t) { strcat(s, t); }
/* A random valid extended expression over a tiny alphabet. */
static void expression(char *s, int depth, int *groups)
{
    int branches = 1 + (below(4) == 0);
    for (int b = 0; b < branches; b++) {
        if (b) append(s, "|");
        for (int n = 1 + (int)below(3); n > 0; n--) {
            switch (below(depth > 0 ? 12 : 9)) {
            case 0: append(s, "."); break;
            case 1: append(s, "[ab]"); break;
            case 2: append(s, "[^a]"); break;
            case 3: append(s, "[a-c]"); break;
            case 9: case 10: case 11:
                append(s, "(");
                ++*groups;
                expression(s, depth - 1, groups);
                append(s, ")");
                break;
            default: append(s, (const char *[]){ "a", "b", "c" }[below(3)]);
            }
            if (below(3) == 0) append(s, (const char *[]){ "*", "+", "?", "{2}", "{1,2}", "{0,1}", "{2,}" }[below(7)]);
        }
    }
}
TEST(regex_random)
{
    int groups_differ = 0, compared = 0;
    for (int i = 0; i < 30000 * scale; i++) {
        char pattern[600] = "", text[20];
        int groups = 0;
        if (below(6) == 0) append(pattern, "^");
        expression(pattern, 2, &groups);
        if (strchr(pattern, '|') == NULL && below(6) == 0) append(pattern, "$");
        int flags = REG_EXTENDED | (below(5) ? 0 : REG_ICASE) | (below(5) ? 0 : REG_NEWLINE);
        regex_t a;
        struct ml_regex b;
        int x = regcomp(&a, pattern, flags), y = ml_regcomp(&b, pattern, flags);
        CHECK(!x == !y, "%s: %d %d", pattern, x, y);
        if (x || y) {
            if (!x) regfree(&a);
            if (!y) ml_regfree(&b);
            continue;
        }
        CHECK(a.re_nsub == b.nsub);
        for (int k = 0; k < 20; k++) {
            int n = (int)below(12);
            for (int j = 0; j < n; j++) text[j] = "abcabcA\nd"[below(9)];
            text[n] = 0;
            regmatch_t m[10];
            struct ml_match w[10];
            x = regexec(&a, text, 10, m, 0), y = ml_regexec(&b, text, 10, w, 0);
            int ok = !x == !y && (x || (m[0].rm_so == w[0].so && m[0].rm_eo == w[0].eo));
            CHECK(ok, "/%s/ on \"%s\": %d (%d,%d) but %d (%td,%td)", pattern, text, x, m[0].rm_so, m[0].rm_eo, y,
                  w[0].so, w[0].eo);
            if (ok && !x)
                for (int g = 1; g <= groups && g < 10; g++, compared++)
                    groups_differ += m[g].rm_so != w[g].so || m[g].rm_eo != w[g].eo;
        }
        regfree(&a);
        ml_regfree(&b);
    }
    /* Implementations disagree about groups inside repetitions, rarely. */
    if (getenv("VERBOSE")) printf("(%d of %d groups differ) ", groups_differ, compared);
    CHECK(groups_differ < compared / 8, "%d of %d groups differ", groups_differ, compared);
}
static int match(const char *pattern, int flags, const char *text, struct ml_match *m)
{
    struct ml_regex r;
    int x = ml_regcomp(&r, pattern, flags);
    if (x) return x;
    x = ml_regexec(&r, text, 10, m, 0);
    ml_regfree(&r);
    return x;
}
TEST(regex_cases)
{
    static const struct { const char *pattern; int flags; const char *text; int result, so, eo, so1, eo1; } t[] = {
        { "\\(a*\\)b\\1", 0, "aabaa", 0, 0, 5, 0, 2 },
        { "\\(.\\)\\1", 0, "abccd", 0, 2, 4, 2, 3 },
        { "^\\(є\\+\\)-\\1$", 0, "єє-єє", 0, 0, 9, 0, 4 },
        { "(a|ab)(c|bcd)(d*)", REG_EXTENDED, "abcd", 0, 0, 4, 0, 2 },
        { "[[:alpha:]_][[:alnum:]_]*", 0, "12 привіт_9 x", 0, 3, 17, -1, -1 },
        { "\\bfoo\\b", REG_EXTENDED, "a foo b", 0, 2, 5, -1, -1 },
        { "ПРИВ", REG_ICASE, "привіт", 0, 0, 8, -1, -1 },
        { "a.c", 0, "a\xff" "c", 0, 0, 3, -1, -1 },         /* a byte that is not UTF-8 */
        { "x*", 0, "aaa", 0, 0, 0, -1, -1 },
        { "^b", REG_NEWLINE, "a\nb", 0, 2, 3, -1, -1 },
        { "a$", REG_NEWLINE, "a\nb", 0, 0, 1, -1, -1 },
        { "\\(x\\)*a\\1", 0, "a", REG_NOMATCH, 0, 0, 0, 0 },
        { "[]a]\\{2\\}", 0, "]a", 0, 0, 2, -1, -1 },
        { "(", REG_EXTENDED, "", REG_EPAREN, 0, 0, 0, 0 },
        { "[a", 0, "", REG_EBRACK, 0, 0, 0, 0 },
        { "a\\", 0, "", REG_EESCAPE, 0, 0, 0, 0 },
        { "[[:nope:]]", 0, "", REG_ECTYPE, 0, 0, 0, 0 },
        { "[b-a]", 0, "", REG_ERANGE, 0, 0, 0, 0 },
        { "a{2,1}", REG_EXTENDED, "", REG_BADBR, 0, 0, 0, 0 },
        { "\\2\\(a\\)", 0, "", REG_ESUBREG, 0, 0, 0, 0 },
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(*t); i++) {
        struct ml_match m[10];
        int r = match(t[i].pattern, t[i].flags, t[i].text, m);
        CHECK(r == t[i].result, "%s: %d", t[i].pattern, r);
        if (!r) CHECK(m[0].so == t[i].so && m[0].eo == t[i].eo && m[1].so == t[i].so1 && m[1].eo == t[i].eo1,
                      "%s: %td,%td %td,%td", t[i].pattern, m[0].so, m[0].eo, m[1].so, m[1].eo);
    }
    char msg[100];
    CHECK(ml_regerror(REG_EBRACK, NULL, msg, sizeof(msg)) == strlen(msg) + 1 && strlen(msg) > 5);
}
TEST(regex_hostile)
{
    static char text[100001], big[70000];
    struct ml_match m[10];
    clock_t start = clock();
    memset(text, 'a', 100000);
    CHECK(match("(a*)*b", REG_EXTENDED, text, m) == REG_NOMATCH);
    CHECK(match("(a|aa)+$", REG_EXTENDED, text, m) == 0);
    CHECK(match("((a{200}){200}){200}", REG_EXTENDED, "a", m) == REG_ESPACE);
    CHECK(match("(((.{0,99}){0,99}){0,99}){0,99}", REG_EXTENDED, "a", m) == REG_ESPACE);
    int r = match("\\(a*\\)*\\(a*\\)*\\1\\2b", 0, text, m);
    CHECK(r == REG_ESPACE || r == REG_NOMATCH, "%d", r);
    memset(big, '(', 20000), memset(big + 20000, 'a', 1), memset(big + 20001, ')', 20000);
    r = match(big, REG_EXTENDED, "a", m);
    CHECK(r == 0 || r == REG_ESPACE, "%d", r);
    memset(big, 'a', 15000), big[15000] = 0;
    CHECK(match(big, 0, text, m) == 0);
    double secs = (double)(clock() - start) / CLOCKS_PER_SEC;
    CHECK(secs < 30, "%.1f s", secs);
}

TEST(fnmatch_random)
{
    static const char *const piece[] = { "*", "?", "a", "b", "/", ".", "[ab]", "[!a]", "[a-c]", "\\*", "\\a", "A", "[[:alpha:]]" };
    for (int i = 0; i < 400000 * scale; i++) {
        char p[80] = "", s[12];
        for (int n = (int)below(6); n > 0; n--) strcat(p, piece[below(13)]);
        int n = (int)below(8);
        for (int k = 0; k < n; k++) s[k] = "abcab/.*A"[below(9)];
        s[n] = 0;
        int flags = (int)below(32);
        int slash_in_bracket = flags & FNM_PATHNAME && strchr(p, '[') && strchr(p, '/');
        int x = fnmatch(p, s, flags), y = ml_fnmatch(p, s, flags);
        if (flags & FNM_LEADING_DIR && flags & FNM_PERIOD) continue;    /* no rule for this mix */
        if (flags & FNM_PERIOD && strstr(p, "[!") && strchr(s + (*s != 0), '.')) continue;   /* glibc is wrong */
        CHECK(!x == !y, "'%s' '%s' flags %d: %d %d%s", p, s, flags, x, y, slash_in_bracket ? " (slash)" : "");
    }
    CHECK(!ml_fnmatch("*.укр", "файл.укр", 0) && !ml_fnmatch("?", "є", 0) && !ml_fnmatch("[а-я]", "ж", 0));
    CHECK(!ml_fnmatch("ФАЙЛ", "файл", FNM_CASEFOLD) && ml_fnmatch("[a", "[a", 0) == 0);
    char deep[200] = "", text[2000];
    for (int i = 0; i < 60; i++) strcat(deep, "*a");
    strcat(deep, "b");
    memset(text, 'a', 1999), text[1999] = 0;
    CHECK(ml_fnmatch(deep, text, 0) == FNM_NOMATCH);    /* and at once */
}
TEST(glob_files)
{
    char dir[] = "/tmp/libc-glob-XXXXXX", old[1000];
    if (!mkdtemp(dir) || !getcwd(old, sizeof(old)) || chdir(dir)) return;
    static const char *const files[] = { "a.c", "b.c", "c.h", ".hidden", "d/x.c", "d/y.h", "e/x.c", "[z]", "sp ace" };
    mkdir("d", 0755), mkdir("e", 0755);
    for (size_t i = 0; i < 9; i++) fclose(fopen(files[i], "w"));
    static const char *const patterns[] = { "*.c", "*", ".*", "*/x.c", "d/*", "?.?", "nothing*", "{a,b,d/x}.c", "[[]z]",
        "\\[z]", "a.c", "nofile", "*/", "{a,b", "{*.c,*.h}", "/etc/host*s", "{}", "s*", "./*.h", "d//x.c", "*/*" };
    static const int flags[] = { 0, GLOB_MARK, GLOB_NOCHECK, GLOB_BRACE, GLOB_BRACE | GLOB_NOMAGIC, GLOB_PERIOD, GLOB_ONLYDIR };
    for (size_t i = 0; i < sizeof(patterns) / sizeof(*patterns); i++)
        for (size_t f = 0; f < 7; f++) {
            glob_t a = { 0 };
            struct ml_glob b = { 0 };
            /* glibc returns "." and "..", and takes GLOB_ONLYDIR as a hint. */
            if (flags[f] == GLOB_PERIOD && strchr(patterns[i], '*')) continue;
            if (flags[f] == GLOB_ONLYDIR || (flags[f] == GLOB_MARK && !strcmp(patterns[i], "*/"))) continue;
            int x = glob(patterns[i], flags[f], NULL, &a), y = ml_glob(patterns[i], flags[f], NULL, &b);
            int same = x == y && (x || a.gl_pathc == b.pathc);
            for (size_t k = 0; same && !x && k < b.pathc; k++) {
                int found = 0;          /* the order in a different locale */
                for (size_t j = 0; j < a.gl_pathc; j++) found |= !strcmp(a.gl_pathv[j], b.pathv[k]);
                same = found;
            }
            CHECK(same, "%s flags %x: %d %zu, %d %zu %s", patterns[i], flags[f], x, x ? 0 : a.gl_pathc, y, b.pathc,
                  b.pathc ? b.pathv[0] : "");
            if (!x) globfree(&a);
            ml_globfree(&b);
        }
    for (size_t i = 0; i < 9; i++) unlink(files[i]);
    rmdir("d"), rmdir("e");
    if (!chdir(old)) rmdir(dir);
}
