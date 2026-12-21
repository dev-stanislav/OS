/* The scanf family. */
#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "scan.h"

enum { HH = -2, H, NORMAL, L, LL, BIG };

static void store(void *p, int size, unsigned long long v)
{
    switch (size) {
    case HH: *(char *)p = (char)v; break;
    case H: *(short *)p = (short)v; break;
    case NORMAL: *(int *)p = (int)v; break;
    case L: *(long *)p = (long)v; break;
    default: *(long long *)p = (long long)v; break;
    }
}

/* Parses "[...]" (after the '['): fills set[256]; returns the end or NULL. */
static const char *char_set(const char *fmt, unsigned char set[256])
{
    int invert = *fmt == '^';
    if (invert) fmt++;
    memset(set, invert, 256);
    const char *first = fmt;
    for (;; fmt++) {
        unsigned char c = (unsigned char)*fmt;
        if (!c) return 0;
        if (c == ']' && fmt != first) return fmt + 1;
        if (fmt[1] == '-' && fmt[2] && fmt[2] != ']') {
            unsigned char last = (unsigned char)fmt[2];
            for (unsigned i = c; i <= last; i++) set[i] = !invert;
            fmt += 2;
        }
        set[c] = !invert;
    }
}

/* Text collected for %s, %c and %[: into the caller's array or, with 'm', a
 * growing allocation; wide output converts from UTF-8 on the way. */
struct sink {
    void *dst;                          /* NULL: discard */
    int wide, alloc, failed;
    size_t n, cap;
    char part[4];
    int parts;
};
static void sink_put(struct sink *k, uint32_t c)
{
    size_t unit = k->wide ? sizeof(wchar_t) : 1;
    if (!k->dst && !k->alloc) return;
    if (k->alloc && k->n == k->cap) {
        size_t cap = k->cap ? 2 * k->cap : 32;
        void *bigger = realloc(k->dst, cap * unit);
        if (!bigger) {
            k->failed = 1;
            return;
        }
        k->dst = bigger;
        k->cap = cap;
    }
    if (k->wide) ((wchar_t *)k->dst)[k->n++] = (wchar_t)c;
    else ((char *)k->dst)[k->n++] = (char)c;
}
static void sink_byte(struct sink *k, int c)
{
    if (!k->wide) {
        sink_put(k, (uint32_t)c);
        return;
    }
    uint32_t cp;
    k->part[k->parts++] = (char)c;
    int len = __utf8_decode(k->part, (size_t)k->parts, &cp);
    if (len < 0) return;
    if (!len) k->failed = 1, errno = EILSEQ;
    else sink_put(k, cp);
    k->parts = 0;
}

static int scan(struct scan *s, const char *fmt, va_list *ap)
{
    int stored = 0, matched_any = 0;
    long long total = 0;                /* characters before the current item */
    unsigned char set[256];
#define ADVANCE() (total += s->count, scan_limit(s, 0))
    scan_limit(s, 0);
    for (; *fmt; fmt++) {
        int c;
        if (isspace(*fmt)) {
            while (isspace(fmt[1])) fmt++;
            while (isspace(c = scan_get(s)));
            scan_unget(s);
            ADVANCE();
            continue;
        }
        if (*fmt != '%' || fmt[1] == '%') {
            if (*fmt == '%') {
                fmt++;
                while (isspace(c = scan_get(s)));
            } else {
                c = scan_get(s);
            }
            int end = c == EOF || (s->p && !c);
            if (c != (unsigned char)*fmt || end) {
                scan_unget(s);
                if (end) goto input_failure;
                return stored;
            }
            ADVANCE();
            continue;
        }

        /* %[*][width][m][length]conversion */
        void *dst = 0;
        int suppress = 0, width = 0, alloc = 0, size = NORMAL;
        fmt++;
        if (*fmt == '*') suppress = 1, fmt++;
        for (; isdigit(*fmt); fmt++)
            width = width > (INT_MAX - 9) / 10 ? INT_MAX : 10 * width + (*fmt - '0');
        if (*fmt == 'm') alloc = !suppress, fmt++;
        switch (*fmt++) {
        case 'h': size = *fmt == 'h' ? fmt++, HH : H; break;
        case 'l': size = *fmt == 'l' ? fmt++, LL : L; break;
        case 'q': case 'j': size = LL; break;
        case 'z': case 't': size = sizeof(size_t) == sizeof(int) ? NORMAL : L; break;
        case 'L': size = BIG; break;
        default: fmt--;
        }
        char conv = *fmt;
        if (!conv) goto bad_format;
        if (conv == 'C') conv = 'c', size = L;
        if (conv == 'S') conv = 's', size = L;
        if (!suppress) dst = va_arg(*ap, void *);

        if (conv == 'n') {
            if (!suppress) store(dst, size, (unsigned long long)total);
            continue;
        }
        if (conv != 'c' && conv != '[') {
            while (isspace(c = scan_get(s)));
            scan_unget(s);
            ADVANCE();
        } else {
            c = scan_get(s);
            scan_unget(s);
        }
        if (c == EOF || (s->p && !c)) goto input_failure;
        scan_limit(s, width);

        unsigned base = 10;
        switch (conv) {
        case 'p': size = sizeof(void *) == sizeof(int) ? NORMAL : L; __attribute__((__fallthrough__));
        case 'x': case 'X': base = 16; goto integer;
        case 'o': base = 8; goto integer;
        case 'i': base = 0; goto integer;
        case 'd': case 'u':
        integer: {
            int saved = errno;
            unsigned long long v = __intscan(s, base, 0, ULLONG_MAX);
            errno = saved;
            if (!s->count) return stored;
            if (conv == 'p' && dst) *(void **)dst = (void *)(uintptr_t)v;
            else if (dst) store(dst, size, v);
            break;
        }
        case 'a': case 'A': case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': {
            int saved = errno;
            long double v = __floatscan(s, size == NORMAL ? 0 : size == L ? 1 : 2, 0);
            errno = saved;
            if (!s->count) return stored;
            if (!dst) break;
            if (size == NORMAL) *(float *)dst = (float)v;
            else if (size == L) *(double *)dst = (double)v;
            else *(long double *)dst = v;
            break;
        }
        case 'c': case 's': case '[': {
            if (conv == 'c') {
                memset(set, 1, sizeof(set));
                if (!width) scan_limit(s, 1), width = 1;
            } else if (conv == 's') {
                for (int i = 0; i < 256; i++) set[i] = !isspace(i);
            } else {
                const char *end = char_set(fmt + 1, set);
                if (!end) goto bad_format;
                fmt = end - 1;
            }
            struct sink k = { .dst = alloc ? 0 : dst, .wide = size == L, .alloc = alloc };
            long long n = 0;
            for (;;) {
                /* Wide %c counts characters, not bytes. */
                if (conv == 'c' && k.wide) {
                    if (!n) scan_limit(s, 0);
                    if (k.n >= (size_t)width && !k.parts) break;
                    if (!dst && n >= width) break;
                }
                c = scan_get(s);
                if (c < 0) break;
                if (!set[c] || (s->p && !c)) {      /* a string ends at its NUL */
                    scan_unget(s);
                    break;
                }
                sink_byte(&k, c);
                n++;
                if (k.failed) break;
            }
            if (conv != 'c' && !k.failed) sink_put(&k, 0);
            if (k.failed || !n || (conv == 'c' && !k.wide && n != width)) {
                if (alloc) free(k.dst);
                if (k.failed) return stored ? stored : EOF;
                if (conv == 'c' && !stored && !matched_any) return EOF;
                return stored;
            }
            if (alloc) *(void **)dst = k.dst;
            break;
        }
        default:
            goto bad_format;
        }
        ADVANCE();
        matched_any = 1;
        if (dst) stored++;
    }
    return stored;
bad_format:
    errno = EINVAL;
    return stored ? stored : EOF;
input_failure:
    return stored || matched_any ? stored : EOF;
}

int vfscanf(FILE *restrict f, const char *restrict fmt, va_list ap)
{
    va_list copy;
    struct scan s = { .f = f };
    FLOCK(f);
    va_copy(copy, ap);
    int r = scan(&s, fmt, &copy);
    va_end(copy);
    FUNLOCK(f);
    return r;
}
int vsscanf(const char *restrict str, const char *restrict fmt, va_list ap)
{
    va_list copy;
    struct scan s;
    scan_string(&s, str);
    va_copy(copy, ap);
    int r = scan(&s, fmt, &copy);
    va_end(copy);
    return r;
}
int vscanf(const char *restrict fmt, va_list ap) { return vfscanf(stdin, fmt, ap); }

#define FORWARD(call)                                                          \
    {                                                                          \
        va_list ap;                                                            \
        va_start(ap, fmt);                                                     \
        int r = call;                                                          \
        va_end(ap);                                                            \
        return r;                                                              \
    }
int scanf(const char *restrict fmt, ...) FORWARD(vfscanf(stdin, fmt, ap))
int fscanf(FILE *restrict f, const char *restrict fmt, ...) FORWARD(vfscanf(f, fmt, ap))
int sscanf(const char *restrict s, const char *restrict fmt, ...) FORWARD(vsscanf(s, fmt, ap))
