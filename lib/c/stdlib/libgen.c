#include <libgen.h>
#include <string.h>

char *basename(char *s)
{
    if (!s || !*s) return (char *)".";
    size_t n = strlen(s);
    while (n > 1 && s[n - 1] == '/') s[--n] = 0;
    while (n && s[n - 1] != '/') n--;
    return s[n] ? s + n : s;
}
char *dirname(char *s)
{
    if (!s || !*s) return (char *)".";
    size_t n = strlen(s);
    while (n > 1 && s[n - 1] == '/') n--;       /* trailing slashes */
    while (n && s[n - 1] != '/') n--;           /* the last component */
    if (!n) return (char *)".";
    while (n > 1 && s[n - 1] == '/') n--;
    s[n] = 0;
    return s;
}
