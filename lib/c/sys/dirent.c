#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "libc.h"

struct __dirstream {
    int fd;
    lock_t lock;
    size_t pos, len;
    int64_t tell;                       /* cookie of the next entry */
    struct dirent entry;
    char buf[4096] __attribute__((__aligned__(8)));
};

DIR *fdopendir(int fd)
{
    struct stat st;
    if (fstat(fd, &st) < 0) return 0;
    if (!S_ISDIR(st.st_mode)) {
        errno = ENOTDIR;
        return 0;
    }
    DIR *d = malloc(sizeof(*d));
    if (!d) return 0;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    d->fd = fd;
    d->lock = 0;
    d->pos = d->len = 0;
    d->tell = 0;
    return d;
}

DIR *opendir(const char *path)
{
    int fd = __open_cloexec(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) return 0;
    DIR *d = fdopendir(fd);
    if (!d) close(fd);
    return d;
}

struct dirent *readdir(DIR *d)
{
    struct dirent *result = 0;
    lock(&d->lock);
    if (d->pos >= d->len) {
        long n = SC(SYS_getdents, d->fd, d->buf, sizeof(d->buf));
        d->pos = d->len = 0;
        if (is_error(n)) errno = (int)-n;
        else d->len = (size_t)n;
    }
    if (d->pos < d->len) {
        struct kdirent *k = (struct kdirent *)(d->buf + d->pos);
        d->pos += k->d_reclen;
        d->tell = k->d_off;
        d->entry.d_ino = k->d_ino;
        d->entry.d_off = k->d_off;
        d->entry.d_type = k->d_type;
        d->entry.d_reclen = sizeof(d->entry);
        strlcpy(d->entry.d_name, k->d_name, sizeof(d->entry.d_name));
        result = &d->entry;
    }
    unlock(&d->lock);
    return result;
}

int readdir_r(DIR *restrict d, struct dirent *restrict entry, struct dirent **restrict result)
{
    int saved = errno;
    errno = 0;
    struct dirent *e = readdir(d);
    int r = errno;
    errno = saved;
    *result = 0;
    if (e) *entry = *e, *result = entry;
    return e ? 0 : r;
}

int closedir(DIR *d)
{
    int fd = d->fd;
    free(d);
    return close(fd);
}
long telldir(DIR *d) { return (long)d->tell; }
void seekdir(DIR *d, long pos)
{
    lock(&d->lock);
    d->pos = d->len = 0;
    d->tell = lseek(d->fd, pos, SEEK_SET);
    unlock(&d->lock);
}
void rewinddir(DIR *d) { seekdir(d, 0); }
int dirfd(DIR *d) { return d->fd; }

int alphasort(const struct dirent **a, const struct dirent **b)
{
    return strcmp((*a)->d_name, (*b)->d_name);
}
int versionsort(const struct dirent **a, const struct dirent **b)
{
    return strverscmp((*a)->d_name, (*b)->d_name);
}

int scandir(const char *path, struct dirent ***list, int (*filter)(const struct dirent *),
            int (*compare)(const struct dirent **, const struct dirent **))
{
    DIR *d = opendir(path);
    if (!d) return -1;
    struct dirent **names = 0, *e;
    size_t n = 0, cap = 0;
    int saved = errno;
    for (;;) {
        errno = 0;
        if (!(e = readdir(d))) break;
        if (filter && !filter(e)) continue;
        if (n == cap) {
            cap = cap ? 2 * cap : 32;
            struct dirent **bigger = realloc(names, cap * sizeof(*names));
            if (!bigger) break;
            names = bigger;
        }
        size_t size = offsetof(struct dirent, d_name) + strlen(e->d_name) + 1;
        if (!(names[n] = malloc(size))) break;
        memcpy(names[n++], e, size);
    }
    int failed = errno;
    closedir(d);
    if (failed) {
        while (n) free(names[--n]);
        free(names);
        errno = failed;
        return -1;
    }
    errno = saved;
    if (compare && n > 1)
        qsort(names, n, sizeof(*names), (int (*)(const void *, const void *))(void *)compare);
    *list = names;
    return (int)n;
}
