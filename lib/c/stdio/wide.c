/* Wide character input and output on UTF-8 streams. */
#include <string.h>
#include <wchar.h>
#include "stdio_impl.h"

static wint_t get_wide(FILE *f)
{
    char buf[4];
    uint32_t cp;
    for (int n = 0; n < 4;) {
        int c = get_byte(f);
        if (c == EOF) {
            if (n) errno = EILSEQ, f->flags |= F_ERR;
            return WEOF;
        }
        buf[n++] = (char)c;
        int len = __utf8_decode(buf, (size_t)n, &cp);
        if (len > 0) return cp;
        if (!len) {
            if (n > 1) f->rpos--;       /* may start the next character */
            break;
        }
    }
    errno = EILSEQ;
    f->flags |= F_ERR;
    return WEOF;
}
static wint_t put_wide(wchar_t c, FILE *f)
{
    char buf[4];
    size_t n = (size_t)__utf8_encode(buf, (uint32_t)c);
    if (!n) {
        errno = EILSEQ;
        f->flags |= F_ERR;
        return WEOF;
    }
    return __stdio_write(f, buf, n) == n ? (wint_t)c : WEOF;
}

wint_t fgetwc(FILE *f)
{
    FLOCK(f);
    wint_t c = get_wide(f);
    FUNLOCK(f);
    return c;
}
wint_t getwc(FILE *f) { return fgetwc(f); }
wint_t getwchar(void) { return fgetwc(stdin); }
wint_t ungetwc(wint_t c, FILE *f)
{
    char buf[4];
    int n = c == WEOF ? 0 : __utf8_encode(buf, c);
    if (!n) return WEOF;
    while (n)
        if (ungetc((unsigned char)buf[--n], f) == EOF) return WEOF;
    return c;
}
wchar_t *fgetws(wchar_t *restrict s, int n, FILE *restrict f)
{
    int i = 0;
    if (n < 1) return 0;
    FLOCK(f);
    while (i < n - 1) {
        wint_t c = get_wide(f);
        if (c == WEOF) {
            if (!i || (f->flags & F_ERR)) i = -1;
            break;
        }
        s[i++] = (wchar_t)c;
        if (c == '\n') break;
    }
    FUNLOCK(f);
    if (i < 0) return 0;
    s[i] = 0;
    return s;
}
wint_t fputwc(wchar_t c, FILE *f)
{
    FLOCK(f);
    wint_t r = put_wide(c, f);
    FUNLOCK(f);
    return r;
}
wint_t putwc(wchar_t c, FILE *f) { return fputwc(c, f); }
wint_t putwchar(wchar_t c) { return fputwc(c, stdout); }
int fputws(const wchar_t *restrict s, FILE *restrict f)
{
    int r = 0;
    FLOCK(f);
    for (; *s && !r; s++)
        if (put_wide(*s, f) == WEOF) r = -1;
    FUNLOCK(f);
    return r;
}
