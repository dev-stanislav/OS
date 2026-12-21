#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include "libc.h"

static char names[LC_ALL][24] = { "C", "C", "C", "C", "C", "C" };

static int acceptable(const char *n)
{
    if (!strcmp(n, "C") || !strcmp(n, "POSIX")) return 1;
    size_t len = strcspn(n, ".@");
    const char *charset = n + len;
    if (strlen(n) >= sizeof(names[0])) return 0;
    if (*charset && strncasecmp(charset, ".UTF-8", 6) && strncasecmp(charset, ".UTF8", 5)) return 0;
    if (len == 1) return n[0] == 'C';
    if (len != 2 && !(len == 5 && n[2] == '_')) return 0;       /* ll or ll_CC */
    for (size_t i = 0; i < len; i++)
        if (i != 2 && (unsigned)(n[i] | 32) - 'a' >= 26) return 0;
    return 1;
}
static const char *from_environment(int category)
{
    static const char *const vars[] = { "LC_CTYPE", "LC_NUMERIC", "LC_TIME", "LC_COLLATE",
                                        "LC_MONETARY", "LC_MESSAGES" };
    const char *v = getenv("LC_ALL");
    if (!v || !*v) v = getenv(vars[category]);
    if (!v || !*v) v = getenv("LANG");
    return v && *v && acceptable(v) ? v : "C";
}

char *setlocale(int category, const char *name)
{
    if (category < 0 || category > LC_ALL) return 0;
    int first = category == LC_ALL ? 0 : category, last = category == LC_ALL ? LC_ALL - 1 : category;
    if (name) {
        if (*name && !acceptable(name)) return 0;
        for (int i = first; i <= last; i++) strlcpy(names[i], *name ? name : from_environment(i), sizeof(names[i]));
    }
    return names[category == LC_ALL ? LC_MESSAGES : category];
}

struct lconv *localeconv(void)
{
    static char point[] = ".", empty[] = "";
    static struct lconv c = {
        point, empty, empty, empty, empty, empty, empty, empty, empty, empty,
        127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127,
    };
    return &c;
}
