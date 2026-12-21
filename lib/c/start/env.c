/* The environment: a NULL-terminated array of "NAME=value" strings.  Strings
 * made by setenv() are never freed because getenv() results may still point
 * into them. */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "libc.h"

static lock_t env_lock;
static char **owned;                    /* the array, if we allocated it */
static size_t owned_cap;

static size_t name_length(const char *name)
{
    const char *end = strchrnul(name, '=');
    return (size_t)(end - name);
}

static char **find(const char *name, size_t len)
{
    for (char **e = environ; e && *e; e++)
        if (!strncmp(*e, name, len) && (*e)[len] == '=') return e;
    return 0;
}

char *getenv(const char *name)
{
    size_t len = name_length(name);
    if (!len || name[len]) return 0;
    lock(&env_lock);
    char **e = find(name, len), *value = e ? *e + len + 1 : 0;
    unlock(&env_lock);
    return value;
}

char *secure_getenv(const char *name)
{
    return getuid() == geteuid() && getgid() == getegid() ? getenv(name) : 0;
}

static int put(char *entry, size_t len)
{
    char **e = find(entry, len);
    if (e) {
        *e = entry;
        return 0;
    }
    size_t n = 0;
    while (environ && environ[n]) n++;
    if (environ != owned || n + 2 > owned_cap) {
        size_t cap = n + 16 + n / 2;
        char **bigger = malloc(cap * sizeof(*bigger));
        if (!bigger) return -1;
        if (n) memcpy(bigger, environ, n * sizeof(*bigger));
        free(owned);
        environ = owned = bigger;
        owned_cap = cap;
    }
    environ[n] = entry;
    environ[n + 1] = 0;
    return 0;
}

int setenv(const char *name, const char *value, int overwrite)
{
    size_t len = name ? name_length(name) : 0, vlen;
    if (!len || name[len]) {
        errno = EINVAL;
        return -1;
    }
    int r = 0;
    lock(&env_lock);
    if (overwrite || !find(name, len)) {
        vlen = strlen(value);
        char *entry = malloc(len + vlen + 2);
        if (entry) {
            memcpy(entry, name, len);
            entry[len] = '=';
            memcpy(entry + len + 1, value, vlen + 1);
        }
        r = entry ? put(entry, len) : -1;
    }
    unlock(&env_lock);
    return r;
}

int unsetenv(const char *name)
{
    size_t len = name ? name_length(name) : 0;
    if (!len || name[len]) {
        errno = EINVAL;
        return -1;
    }
    lock(&env_lock);
    for (char **e; (e = find(name, len));)
        do e[0] = e[1];
        while (*e++);
    unlock(&env_lock);
    return 0;
}

int putenv(char *assignment)
{
    size_t len = name_length(assignment);
    if (!assignment[len]) return unsetenv(assignment);
    lock(&env_lock);
    int r = put(assignment, len);
    unlock(&env_lock);
    return r;
}

int clearenv(void)
{
    lock(&env_lock);
    environ = 0;
    unlock(&env_lock);
    return 0;
}
