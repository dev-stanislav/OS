/* NUL-terminated strings. */
#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "libc.h"

char *strcpy(char *restrict d, const char *restrict s) { return memcpy(d, s, strlen(s) + 1); }
char *stpcpy(char *restrict d, const char *restrict s)
{
    size_t n = strlen(s);
    memcpy(d, s, n + 1);
    return d + n;
}
char *stpncpy(char *restrict d, const char *restrict s, size_t n)
{
    size_t len = strnlen(s, n);
    memcpy(d, s, len);
    memset(d + len, 0, n - len);
    return d + len;
}
char *strncpy(char *restrict d, const char *restrict s, size_t n) { return stpncpy(d, s, n), d; }
size_t strlcpy(char *restrict d, const char *restrict s, size_t size)
{
    size_t len = strlen(s);
    if (size) {
        size_t n = len < size ? len : size - 1;
        memcpy(d, s, n);
        d[n] = 0;
    }
    return len;
}
char *strcat(char *restrict d, const char *restrict s) { return strcpy(d + strlen(d), s), d; }
char *strncat(char *restrict d, const char *restrict s, size_t n)
{
    char *end = d + strlen(d);
    size_t len = strnlen(s, n);
    memcpy(end, s, len);
    end[len] = 0;
    return d;
}
size_t strlcat(char *restrict d, const char *restrict s, size_t size)
{
    size_t used = strnlen(d, size);
    return used == size ? size + strlen(s) : used + strlcpy(d + used, s, size - used);
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return (unsigned char)*a - (unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n)
{
    for (; n && *a && *a == *b; n--) a++, b++;
    return n ? (unsigned char)*a - (unsigned char)*b : 0;
}
int strcoll(const char *a, const char *b) { return strcmp(a, b); }
size_t strxfrm(char *restrict d, const char *restrict s, size_t n) { return strlcpy(d, s, n); }
int strcasecmp(const char *a, const char *b) { return strncasecmp(a, b, SIZE_MAX); }
int strncasecmp(const char *a, const char *b, size_t n)
{
    for (; n && *a && (*a == *b || tolower(*a) == tolower(*b)); n--) a++, b++;
    return n ? tolower((unsigned char)*a) - tolower((unsigned char)*b) : 0;
}

/* Digit sequences compare as numbers; a leading zero makes them fractions. */
int strverscmp(const char *a, const char *b)
{
    const unsigned char *l = (const void *)a, *r = (const void *)b;
    size_t i, start = 0;
    int zeros = 1;
    for (i = 0; l[i] == r[i]; i++) {
        if (!l[i]) return 0;
        if (!isdigit(l[i])) start = i + 1, zeros = 1;
        else if (l[i] != '0') zeros = 0;
    }
    if (start < i + 1 && l[start] >= '1' && r[start] >= '1' && l[start] <= '9' && r[start] <= '9') {
        size_t j = i;                   /* no leading zeros: longer is greater */
        while (isdigit(l[j])) {
            if (!isdigit(r[j])) return 1;
            j++;
        }
        if (isdigit(r[j])) return -1;
    } else if (zeros && start < i && (isdigit(l[i]) || isdigit(r[i]))) {
        return (unsigned char)(l[i] - '0') - (unsigned char)(r[i] - '0');
    }
    return l[i] - r[i];
}

char *strchr(const char *s, int c)
{
    char *p = strchrnul(s, c);
    return *p == (char)c ? p : 0;
}
char *index(const char *s, int c) { return strchr(s, c); }
char *strrchr(const char *s, int c) { return memrchr(s, c, strlen(s) + 1); }
char *rindex(const char *s, int c) { return strrchr(s, c); }

typedef struct { uint32_t bits[8]; } byteset;
static byteset make_set(const char *chars)
{
    byteset set = { { 0 } };
    for (; *chars; chars++) set.bits[(unsigned char)*chars >> 5] |= 1u << (*chars & 31);
    return set;
}
#define IN(set, c) ((set).bits[(unsigned char)(c) >> 5] >> ((c) & 31) & 1)

size_t strspn(const char *s, const char *accept)
{
    byteset set = make_set(accept);
    const char *p = s;
    while (IN(set, *p)) p++;            /* the set never contains NUL */
    return (size_t)(p - s);
}
size_t strcspn(const char *s, const char *reject)
{
    if (!reject[0] || !reject[1]) return (size_t)(strchrnul(s, reject[0]) - s);
    byteset set = make_set(reject);
    set.bits[0] |= 1;
    const char *p = s;
    while (!IN(set, *p)) p++;
    return (size_t)(p - s);
}
char *strpbrk(const char *s, const char *accept)
{
    s += strcspn(s, accept);
    return *s ? (char *)s : 0;
}
char *strstr(const char *hay, const char *needle)
{
    if (!needle[0]) return (char *)hay;
    if (!(hay = strchr(hay, needle[0])) || !needle[1]) return (char *)hay;
    return memmem(hay, strlen(hay), needle, strlen(needle));
}
char *strnstr(const char *hay, const char *needle, size_t n)
{
    return memmem(hay, strnlen(hay, n), needle, strlen(needle));
}
char *strcasestr(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (;; hay++) {
        if (!strncasecmp(hay, needle, n)) return (char *)hay;
        if (!*hay) return 0;
    }
}

char *strtok_r(char *restrict s, const char *restrict delim, char **restrict save)
{
    if (!s && !(s = *save)) return 0;
    s += strspn(s, delim);
    if (!*s) return *save = 0;
    char *end = s + strcspn(s, delim);
    if (*end) *end = 0, *save = end + 1;
    else *save = 0;
    return s;
}
char *strtok(char *restrict s, const char *restrict delim)
{
    static char *save;
    return strtok_r(s, delim, &save);
}
char *strsep(char **restrict s, const char *restrict delim)
{
    char *token = *s;
    if (!token) return 0;
    char *end = token + strcspn(token, delim);
    if (*end) *end = 0, *s = end + 1;
    else *s = 0;
    return token;
}

char *strndup(const char *s, size_t n)
{
    size_t len = strnlen(s, n);
    char *copy = malloc(len + 1);
    if (!copy) return 0;
    memcpy(copy, s, len);
    copy[len] = 0;
    return copy;
}
char *strdup(const char *s) { return strndup(s, SIZE_MAX); }

void bcopy(const void *src, void *dst, size_t n) { memmove(dst, src, n); }
int ffs(int v) { return __builtin_ffs(v); }
int ffsl(long v) { return __builtin_ffsl(v); }
int ffsll(long long v) { return __builtin_ffsll(v); }
void swab(const void *restrict from, void *restrict to, ssize_t n)
{
    const char *s = from;
    char *d = to;
    for (; n > 1; n -= 2, s += 2, d += 2) {
        char a = s[0], b = s[1];
        d[0] = b, d[1] = a;
    }
}
