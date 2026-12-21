/* Character, line and block input and output. */
#include <stdlib.h>
#include <string.h>
#include "stdio_impl.h"

int getc_unlocked(FILE *f) { return get_byte(f); }
int putc_unlocked(int c, FILE *f) { return put_byte(f, c); }
int getchar_unlocked(void) { return get_byte(stdin); }
int putchar_unlocked(int c) { return put_byte(stdout, c); }
int fgetc(FILE *f)
{
    FLOCK(f);
    int c = get_byte(f);
    FUNLOCK(f);
    return c;
}
int fputc(int c, FILE *f)
{
    FLOCK(f);
    c = put_byte(f, c);
    FUNLOCK(f);
    return c;
}
int getc(FILE *f) { return fgetc(f); }
int putc(int c, FILE *f) { return fputc(c, f); }
int getchar(void) { return fgetc(stdin); }
int putchar(int c) { return fputc(c, stdout); }

int ungetc(int c, FILE *f)
{
    if (c == EOF) return EOF;
    FLOCK(f);
    int r = EOF;
    if ((f->flags & F_CANREAD) && !((f->flags & F_WRITING) && __stdio_flush(f))) {
        if (f->flags & F_WRITING) {
            f->flags &= ~(unsigned)F_WRITING;
            f->rpos = f->rend = f->wpos = f->wend = f->buf;
        }
        if (f->rpos > f->buf - UNGET) {
            *--f->rpos = (unsigned char)c;
            f->flags &= ~(unsigned)F_EOF;
            r = (unsigned char)c;
        }
    }
    FUNLOCK(f);
    return r;
}

char *fgets(char *restrict s, int n, FILE *restrict f)
{
    char *p = s;
    if (n < 1) return 0;
    FLOCK(f);
    size_t room = (size_t)n - 1;
    while (room) {
        if (f->rpos >= f->rend) {
            int c = __stdio_underflow(f);
            if (c == EOF) {
                if (p == s || (f->flags & F_ERR)) s = 0;
                break;
            }
            f->rpos--;
        }
        size_t have = (size_t)(f->rend - f->rpos), take = have < room ? have : room;
        unsigned char *nl = memchr(f->rpos, '\n', take);
        if (nl) take = (size_t)(nl - f->rpos) + 1;
        memcpy(p, f->rpos, take);
        f->rpos += take;
        p += take;
        room -= take;
        if (nl) break;
    }
    if (s) *p = 0;
    FUNLOCK(f);
    return s;
}

ssize_t getdelim(char **restrict line, size_t *restrict size, int delim, FILE *restrict f)
{
    size_t len = 0;
    int stop = 0;
    if (!line || !size) {
        errno = EINVAL;
        return -1;
    }
    if (!*line) *size = 0;
    FLOCK(f);
    while (!stop) {
        if (f->rpos >= f->rend) {
            if (__stdio_underflow(f) == EOF) break;
            f->rpos--;
        }
        size_t take = (size_t)(f->rend - f->rpos);
        unsigned char *hit = memchr(f->rpos, delim, take);
        if (hit) take = (size_t)(hit - f->rpos) + 1, stop = 1;
        if (len + take + 1 > *size) {
            size_t want = len + take + 1;
            if (want < 2 * *size) want = 2 * *size;
            if (want < 120) want = 120;
            char *bigger = realloc(*line, want);
            if (!bigger) {
                f->flags |= F_ERR;
                len = 0;
                break;
            }
            *line = bigger;
            *size = want;
        }
        memcpy(*line + len, f->rpos, take);
        f->rpos += take;
        len += take;
    }
    if (f->flags & F_ERR) len = 0;
    if (len) (*line)[len] = 0;
    FUNLOCK(f);
    return len ? (ssize_t)len : -1;
}
ssize_t getline(char **restrict line, size_t *restrict size, FILE *restrict f)
{
    return getdelim(line, size, '\n', f);
}

size_t fread_unlocked(void *restrict buf, size_t size, size_t n, FILE *restrict f)
{
    unsigned char *p = buf;
    size_t total, left;
    if (!size || !n) return 0;
    if (__builtin_mul_overflow(size, n, &total)) total = SIZE_MAX / size * size;
    for (left = total; left;) {
        size_t have = (size_t)(f->rend - f->rpos);
        if (!have) {
            /* Large rests go straight to the caller's memory. */
            if (left >= f->size && !(f->flags & (F_WRITING | F_EOF | F_UNBUF)) &&
                (f->flags & F_CANREAD) && f != stdin) {
                ssize_t r = f->read(f, p, left);
                if (r <= 0) {
                    f->flags |= r ? F_ERR : F_EOF;
                    if (r) errno = (int)-r;
                    break;
                }
                p += r;
                left -= (size_t)r;
                continue;
            }
            if (__stdio_underflow(f) == EOF) break;
            f->rpos--;
            continue;
        }
        size_t take = have < left ? have : left;
        memcpy(p, f->rpos, take);
        f->rpos += take;
        p += take;
        left -= take;
    }
    return left ? (total - left) / size : n;
}
size_t fread(void *restrict buf, size_t size, size_t n, FILE *restrict f)
{
    FLOCK(f);
    n = fread_unlocked(buf, size, n, f);
    FUNLOCK(f);
    return n;
}

size_t fwrite_unlocked(const void *restrict buf, size_t size, size_t n, FILE *restrict f)
{
    size_t total;
    if (!size || !n) return 0;
    if (__builtin_mul_overflow(size, n, &total)) {
        errno = EINVAL;
        return 0;
    }
    size_t done = __stdio_write(f, buf, total);
    return done == total ? n : done / size;
}
size_t fwrite(const void *restrict buf, size_t size, size_t n, FILE *restrict f)
{
    FLOCK(f);
    n = fwrite_unlocked(buf, size, n, f);
    FUNLOCK(f);
    return n;
}
int fputs_unlocked(const char *restrict s, FILE *restrict f)
{
    size_t n = strlen(s);
    return __stdio_write(f, s, n) == n ? 0 : EOF;
}
int fputs(const char *restrict s, FILE *restrict f)
{
    FLOCK(f);
    int r = fputs_unlocked(s, f);
    FUNLOCK(f);
    return r;
}
int puts(const char *s)
{
    FLOCK(stdout);
    int r = fputs_unlocked(s, stdout) || put_byte(stdout, '\n') == EOF ? EOF : 0;
    FUNLOCK(stdout);
    return r;
}
void perror(const char *prefix)
{
    const char *msg = strerror(errno);
    int has = prefix && *prefix;
    fprintf(stderr, "%s%s%s\n", has ? prefix : "", has ? ": " : "", msg);
}
