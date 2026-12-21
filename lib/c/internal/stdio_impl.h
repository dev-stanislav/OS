#ifndef LIBC_STDIO_IMPL_H
#define LIBC_STDIO_IMPL_H

#include <stdio.h>
#include "libc.h"

#define UNGET 8                         /* push-back room in front of a buffer */

/* A stream is idle (all pointers equal to buf), reading (rpos <= rend) or
 * writing (wpos <= wend, F_WRITING set). */
struct __file {
    unsigned char *rpos, *rend;
    unsigned char *wpos, *wend;
    unsigned char *buf;
    size_t size;
    unsigned flags;
    int fd;                             /* -1 for memory streams */
    ssize_t (*read)(FILE *, void *, size_t);            /* -errno, 0 = end */
    ssize_t (*write)(FILE *, const void *, size_t);     /* -errno */
    int64_t (*seek)(FILE *, int64_t, int);              /* -errno */
    int (*close)(FILE *);                               /* -errno */
    void *cookie;
    FILE *next, *prev;
    pid_t pid;                          /* popen() */
    lock_t lock;
    int owner, depth;
};
enum {
    F_APPEND = 1 << 20, F_CANREAD = 1, F_CANWRITE = 2, F_WRITING = 4, F_EOF = 8, F_ERR = 16,
    F_LINE = 32, F_UNBUF = 64,
    F_DETECT = 128,                     /* line buffered if it is a terminal */
    F_OWNBUF = 256,                     /* allocate / free the buffer */
    F_STATIC = 512,                     /* stdin, stdout, stderr */
};

/* All of these want the stream locked. */
hidden int __stdio_underflow(FILE *f);          /* next byte or EOF */
hidden size_t __stdio_write(FILE *f, const void *data, size_t n);
hidden int __stdio_flush(FILE *f);              /* 0 or EOF */
hidden int __stdio_prepare_write(FILE *f);      /* 0 or EOF */
hidden int64_t __stdio_tell(FILE *f);
hidden int __stdio_seek(FILE *f, int64_t off, int whence);
hidden FILE *__stdio_new(unsigned flags, size_t extra);  /* cookie = extra bytes */
hidden void __stdio_link(FILE *f);
hidden int __stdio_mode(const char *mode, int *open_flags);  /* F_CAN* | F_APPEND or 0 */
hidden int __stdio_overflow(FILE *f, int c);

/* Streams need no locking until a second thread exists. */
#define FLOCK(f) int locked__ = __libc.threaded; if (locked__) flockfile(f)
#define FUNLOCK(f) do { if (locked__) funlockfile(f); } while (0)

static inline int get_byte(FILE *f)
{
    return likely(f->rpos < f->rend) ? *f->rpos++ : __stdio_underflow(f);
}
static inline int put_byte(FILE *f, int c)
{
    if (likely(f->wpos < f->wend && !((f->flags & F_LINE) && (unsigned char)c == '\n')))
        return *f->wpos++ = (unsigned char)c;
    return __stdio_overflow(f, c);
}

#endif
