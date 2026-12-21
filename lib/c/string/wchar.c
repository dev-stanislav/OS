/* Wide characters (UTF-32) and UTF-8 conversion. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "libc.h"

int __utf8_decode(const char *str, size_t n, uint32_t *cp)
{
    const unsigned char *s = (const unsigned char *)str;
    if (!n) return -1;
    if (s[0] < 0x80) return *cp = s[0], 1;
    if (s[0] < 0xc2 || s[0] > 0xf4) return 0;
    int len = s[0] < 0xe0 ? 2 : s[0] < 0xf0 ? 3 : 4;
    uint32_t c = s[0] & (0x7fu >> len);
    for (int i = 1; i < len; i++) {
        if ((size_t)i >= n) return -1;
        if ((s[i] & 0xc0) != 0x80) return 0;
        c = c << 6 | (s[i] & 0x3f);
        /* Reject overlong forms, surrogates and values past U+10FFFF as soon
         * as the second byte is known. */
        if (i == 1 && ((s[0] == 0xe0 && c < 0x20) || (s[0] == 0xed && c >= 0x360) ||
                       (s[0] == 0xf0 && c < 0x10) || (s[0] == 0xf4 && c >= 0x110)))
            return 0;
    }
    *cp = c;
    return len;
}
int __utf8_encode(char *s, uint32_t c)
{
    if (c < 0x80) return s[0] = (char)c, 1;
    if (c < 0x800) return s[0] = (char)(0xc0 | c >> 6), s[1] = (char)(0x80 | (c & 63)), 2;
    if (c >= 0xd800 && c < 0xe000) return 0;
    if (c < 0x10000) {
        s[0] = (char)(0xe0 | c >> 12);
        s[1] = (char)(0x80 | (c >> 6 & 63));
        s[2] = (char)(0x80 | (c & 63));
        return 3;
    }
    if (c > 0x10ffff) return 0;
    s[0] = (char)(0xf0 | c >> 18);
    s[1] = (char)(0x80 | (c >> 12 & 63));
    s[2] = (char)(0x80 | (c >> 6 & 63));
    s[3] = (char)(0x80 | (c & 63));
    return 4;
}

wint_t btowc(int c) { return c >= 0 && c < 0x80 ? (wint_t)c : WEOF; }
int wctob(wint_t c) { return c < 0x80 ? (int)c : EOF; }
/* The state holds the bytes of an incomplete character: __partial, little
 * endian, and __need = how many there are. */
int mbsinit(const mbstate_t *st) { return !st || !st->__need; }

size_t mbrtowc(wchar_t *restrict wc, const char *restrict s, size_t n, mbstate_t *restrict st)
{
    static mbstate_t internal;
    if (!st) st = &internal;
    if (!s) return mbrtowc(0, "", 1, st);
    char buf[4];
    size_t have = st->__need, take = 0;
    uint32_t cp;
    memcpy(buf, &st->__partial, 4);
    if (!n) return (size_t)-2;
    for (;;) {
        if (take == n) {
            memcpy(&st->__partial, buf, 4);
            st->__need = (unsigned)have;
            return (size_t)-2;
        }
        buf[have++] = s[take++];
        int len = __utf8_decode(buf, have, &cp);
        if (len < 0) continue;
        st->__need = st->__partial = 0;
        if (!len) {
            errno = EILSEQ;
            return (size_t)-1;
        }
        if (wc) *wc = (wchar_t)cp;
        return cp ? take : 0;
    }
}
size_t mbrlen(const char *restrict s, size_t n, mbstate_t *restrict st)
{
    static mbstate_t internal;
    return mbrtowc(0, s, n, st ? st : &internal);
}
size_t wcrtomb(char *restrict s, wchar_t wc, mbstate_t *restrict st)
{
    (void)st;
    if (!s) return 1;
    int n = __utf8_encode(s, (uint32_t)wc);
    if (n) return (size_t)n;
    errno = EILSEQ;
    return (size_t)-1;
}

size_t mbsnrtowcs(wchar_t *restrict dst, const char **restrict src, size_t len, size_t n,
                  mbstate_t *restrict st)
{
    static mbstate_t internal;
    if (!st) st = &internal;
    const char *s = *src;
    size_t count = 0;
    mbstate_t tmp = *st;
    if (!dst) st = &tmp, n = SIZE_MAX;
    while (count < n) {
        wchar_t wc;
        size_t r = mbrtowc(&wc, s, len, st);
        if (r == (size_t)-1) {
            if (dst) *src = s;
            return r;
        }
        if (r == (size_t)-2) {
            s += len;
            break;
        }
        if (dst) dst[count] = wc;
        if (!r) {
            if (dst) *src = 0;
            return count;
        }
        s += r;
        len -= r;
        count++;
    }
    if (dst) *src = s;
    return count;
}
size_t mbsrtowcs(wchar_t *restrict dst, const char **restrict src, size_t n, mbstate_t *restrict st)
{
    return mbsnrtowcs(dst, src, strlen(*src) + 1, n, st);
}
size_t wcsrtombs(char *restrict dst, const wchar_t **restrict src, size_t n, mbstate_t *restrict st)
{
    (void)st;
    const wchar_t *s = *src;
    size_t used = 0;
    for (;; s++) {
        char buf[4];
        int len = __utf8_encode(buf, (uint32_t)*s);
        if (!len) {
            if (dst) *src = s;
            errno = EILSEQ;
            return (size_t)-1;
        }
        if (dst) {
            if (used + (size_t)len > n) {
                *src = s;
                return used;
            }
            memcpy(dst + used, buf, (size_t)len);
        }
        if (!*s) {
            if (dst) *src = 0;
            return used;
        }
        used += (size_t)len;
    }
}

int mbtowc(wchar_t *restrict wc, const char *restrict s, size_t n)
{
    uint32_t cp;
    if (!s) return 0;
    int len = __utf8_decode(s, n, &cp);
    if (len <= 0) {
        errno = EILSEQ;
        return -1;
    }
    if (wc) *wc = (wchar_t)cp;
    return cp ? len : 0;
}
int mblen(const char *s, size_t n) { return mbtowc(0, s, n); }
int wctomb(char *s, wchar_t wc) { return s ? (int)wcrtomb(s, wc, 0) : 0; }
size_t mbstowcs(wchar_t *restrict dst, const char *src, size_t n)
{
    mbstate_t st = { 0, 0 };
    return mbsrtowcs(dst, &src, n, &st);
}
size_t wcstombs(char *restrict dst, const wchar_t *src, size_t n)
{
    return wcsrtombs(dst, &src, n, 0);
}

/* --- Strings of wide characters ------------------------------------------ */
size_t wcslen(const wchar_t *s)
{
    const wchar_t *p = s;
    while (*p) p++;
    return (size_t)(p - s);
}
size_t wcsnlen(const wchar_t *s, size_t n)
{
    size_t i = 0;
    while (i < n && s[i]) i++;
    return i;
}
wchar_t *wmemcpy(wchar_t *restrict d, const wchar_t *restrict s, size_t n)
{
    return memcpy(d, s, n * sizeof(*d));
}
wchar_t *wmemmove(wchar_t *d, const wchar_t *s, size_t n) { return memmove(d, s, n * sizeof(*d)); }
wchar_t *wmemset(wchar_t *d, wchar_t c, size_t n)
{
    for (size_t i = 0; i < n; i++) d[i] = c;
    return d;
}
int wmemcmp(const wchar_t *a, const wchar_t *b, size_t n)
{
    for (; n; n--, a++, b++)
        if (*a != *b) return *a < *b ? -1 : 1;
    return 0;
}
wchar_t *wmemchr(const wchar_t *s, wchar_t c, size_t n)
{
    for (; n; n--, s++)
        if (*s == c) return (wchar_t *)s;
    return 0;
}
wchar_t *wcscpy(wchar_t *restrict d, const wchar_t *restrict s) { return wmemcpy(d, s, wcslen(s) + 1); }
wchar_t *wcsncpy(wchar_t *restrict d, const wchar_t *restrict s, size_t n)
{
    size_t len = wcsnlen(s, n);
    wmemcpy(d, s, len);
    wmemset(d + len, 0, n - len);
    return d;
}
wchar_t *wcscat(wchar_t *restrict d, const wchar_t *restrict s) { return wcscpy(d + wcslen(d), s), d; }
wchar_t *wcsncat(wchar_t *restrict d, const wchar_t *restrict s, size_t n)
{
    wchar_t *end = d + wcslen(d);
    size_t len = wcsnlen(s, n);
    wmemcpy(end, s, len);
    end[len] = 0;
    return d;
}
int wcsncmp(const wchar_t *a, const wchar_t *b, size_t n)
{
    for (; n && *a && *a == *b; n--) a++, b++;
    return !n || *a == *b ? 0 : *a < *b ? -1 : 1;
}
int wcscmp(const wchar_t *a, const wchar_t *b) { return wcsncmp(a, b, SIZE_MAX); }
int wcscoll(const wchar_t *a, const wchar_t *b) { return wcscmp(a, b); }
wchar_t *wcschr(const wchar_t *s, wchar_t c) { return wmemchr(s, c, wcslen(s) + 1); }
wchar_t *wcsrchr(const wchar_t *s, wchar_t c)
{
    for (size_t n = wcslen(s) + 1; n--;)
        if (s[n] == c) return (wchar_t *)s + n;
    return 0;
}
size_t wcsspn(const wchar_t *s, const wchar_t *accept)
{
    size_t n = 0;
    while (s[n] && wcschr(accept, s[n])) n++;
    return n;
}
size_t wcscspn(const wchar_t *s, const wchar_t *reject)
{
    size_t n = 0;
    while (s[n] && !wcschr(reject, s[n])) n++;
    return n;
}
wchar_t *wcspbrk(const wchar_t *s, const wchar_t *accept)
{
    s += wcscspn(s, accept);
    return *s ? (wchar_t *)s : 0;
}
wchar_t *wcsstr(const wchar_t *hay, const wchar_t *needle)
{
    size_t n = wcslen(needle);
    for (;; hay++) {
        if (!wcsncmp(hay, needle, n)) return (wchar_t *)hay;
        if (!*hay) return 0;
    }
}
wchar_t *wcstok(wchar_t *restrict s, const wchar_t *restrict delim, wchar_t **restrict save)
{
    if (!s && !(s = *save)) return 0;
    s += wcsspn(s, delim);
    if (!*s) return *save = 0;
    wchar_t *end = s + wcscspn(s, delim);
    if (*end) *end = 0, *save = end + 1;
    else *save = 0;
    return s;
}
wchar_t *wcsdup(const wchar_t *s)
{
    size_t n = wcslen(s) + 1;
    wchar_t *copy = malloc(n * sizeof(*copy));
    return copy ? wmemcpy(copy, s, n) : 0;
}
