/* fmemopen() and open_memstream(). */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include "stdio_impl.h"

struct fixed {
    char *buf;
    size_t size, len, pos;              /* len: end of file */
    int append, owned;
};
static ssize_t fixed_read(FILE *f, void *buf, size_t n)
{
    struct fixed *m = f->cookie;
    size_t have = m->pos < m->len ? m->len - m->pos : 0;
    if (n > have) n = have;
    memcpy(buf, m->buf + m->pos, n);
    m->pos += n;
    return (ssize_t)n;
}
static ssize_t fixed_write(FILE *f, const void *buf, size_t n)
{
    struct fixed *m = f->cookie;
    if (m->append) m->pos = m->len;
    size_t room = m->size - m->pos;
    if (n > room) n = room;
    if (!n) return -ENOSPC;
    memcpy(m->buf + m->pos, buf, n);
    m->pos += n;
    if (m->pos > m->len) {
        m->len = m->pos;
        if (m->len < m->size) m->buf[m->len] = 0;
    }
    return (ssize_t)n;
}
static int64_t fixed_seek(FILE *f, int64_t off, int whence)
{
    struct fixed *m = f->cookie;
    int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (int64_t)m->pos : (int64_t)m->len;
    if (off < -base || off > (int64_t)m->size - base) return -EINVAL;
    return (int64_t)(m->pos = (size_t)(base + off));
}
static int fixed_close(FILE *f)
{
    struct fixed *m = f->cookie;
    if (m->owned) free(m->buf);
    return 0;
}

FILE *fmemopen(void *restrict buf, size_t size, const char *restrict mode)
{
    int oflags, can = __stdio_mode(mode, &oflags);
    if (!can) return 0;
    if (!size) {
        errno = EINVAL;
        return 0;
    }
    FILE *f = __stdio_new((unsigned)can | F_OWNBUF, sizeof(struct fixed));
    if (!f) return 0;
    struct fixed *m = f->cookie;
    *m = (struct fixed){ .buf = buf, .size = size, .append = !!(oflags & O_APPEND) };
    if (!buf) {
        if (!(m->buf = calloc(1, size))) {
            free(f);
            return 0;
        }
        m->owned = 1;
    } else if (*mode == 'w') {
        m->buf[0] = 0;
    } else {
        m->len = *mode == 'r' ? size : strnlen(m->buf, size);
        if (m->append) m->pos = m->len;
    }
    f->read = fixed_read, f->write = fixed_write, f->seek = fixed_seek, f->close = fixed_close;
    __stdio_link(f);
    return f;
}

struct growing {
    char **out;
    size_t *out_size;
    size_t cap, len, pos;
};
static ssize_t growing_write(FILE *f, const void *buf, size_t n)
{
    struct growing *m = f->cookie;
    if (n > SIZE_MAX / 4 - m->pos) return -ENOMEM;
    if (m->pos + n + 1 > m->cap) {
        size_t cap = 2 * (m->pos + n + 1);
        char *bigger = realloc(*m->out, cap);
        if (!bigger) return -ENOMEM;
        memset(bigger + m->cap, 0, cap - m->cap);
        *m->out = bigger;
        m->cap = cap;
    }
    memcpy(*m->out + m->pos, buf, n);
    m->pos += n;
    if (m->pos > m->len) m->len = m->pos;
    (*m->out)[m->len] = 0;
    *m->out_size = m->pos;
    return (ssize_t)n;
}
static int64_t growing_seek(FILE *f, int64_t off, int whence)
{
    struct growing *m = f->cookie;
    int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (int64_t)m->pos : (int64_t)m->len;
    if (off < -base || off > (int64_t)(SIZE_MAX / 4) - base) return -EINVAL;
    m->pos = (size_t)(base + off);
    *m->out_size = m->pos < m->len ? m->pos : m->len;
    return (int64_t)m->pos;
}

FILE *open_memstream(char **buf, size_t *size)
{
    char *first = calloc(1, 64);
    FILE *f = first ? __stdio_new(F_CANWRITE | F_OWNBUF, sizeof(struct growing)) : 0;
    if (!f) {
        free(first);
        return 0;
    }
    *buf = first;
    *size = 0;
    *(struct growing *)f->cookie = (struct growing){ buf, size, 64, 0, 0 };
    f->write = growing_write;
    f->seek = growing_seek;
    __stdio_link(f);
    return f;
}
