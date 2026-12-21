/* Character source shared by strto*() and scanf(): a string or a stream, with
 * a limit on the number of characters.  Strings can be pushed back without
 * bound, streams by one character. */
#ifndef LIBC_SCAN_H
#define LIBC_SCAN_H

#include "stdio_impl.h"

struct scan {
    const unsigned char *p;             /* next character of a string */
    FILE *f;                            /* or the stream (locked) */
    long long count;                    /* consumed since scan_limit() */
    long long limit;                    /* 0 = none */
    int eof;                            /* limit or end reached: sticky */
};

static inline void scan_string(struct scan *s, const char *str)
{
    *s = (struct scan){ .p = (const unsigned char *)str };
}
static inline void scan_limit(struct scan *s, long long limit)
{
    s->count = 0;
    s->limit = limit;
    s->eof = 0;
}
static inline int scan_get(struct scan *s)
{
    int c;
    if (s->eof || (s->limit && s->count >= s->limit)) {
        s->eof = 1;
        return EOF;
    }
    if (s->p) c = *s->p++;
    else c = s->f->rpos < s->f->rend ? *s->f->rpos++ : __stdio_underflow(s->f);
    if (c == EOF) s->eof = 1;
    else s->count++;
    return c;
}
/* Undoes the last scan_get() unless it reported the end. */
static inline void scan_unget(struct scan *s)
{
    if (s->eof) return;
    s->count--;
    if (s->p) s->p--;
    else s->f->rpos--;
}

/* `prec`: 0 float, 1 double, 2 long double.  `pok`: push back everything after
 * a valid prefix ("1e+x"), possible for strings; otherwise that is an error,
 * reported as count == 0. */
hidden long double __floatscan(struct scan *s, int prec, int pok);
/* `max`: LLONG_MIN etc. for signed (even), ULLONG_MAX etc. for unsigned types. */
hidden unsigned long long __intscan(struct scan *s, unsigned base, int pok, unsigned long long max);

#endif
