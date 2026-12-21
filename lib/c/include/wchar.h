/* Wide characters are Unicode code points (32 bits); multibyte text is UTF-8. */
#ifndef _WCHAR_H
#define _WCHAR_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

#ifndef WEOF
typedef unsigned wint_t;
#define WEOF 0xffffffffu
#endif

typedef struct { unsigned __partial, __need; } mbstate_t;

__BEGIN_DECLS
wint_t btowc(int c);
int wctob(wint_t c);
int mbsinit(const mbstate_t *st);
size_t mbrlen(const char *__restrict s, size_t n, mbstate_t *__restrict st);
size_t mbrtowc(wchar_t *__restrict wc, const char *__restrict s, size_t n,
               mbstate_t *__restrict st);
size_t wcrtomb(char *__restrict s, wchar_t wc, mbstate_t *__restrict st);
size_t mbsrtowcs(wchar_t *__restrict dst, const char **__restrict src, size_t n,
                 mbstate_t *__restrict st);
size_t mbsnrtowcs(wchar_t *__restrict dst, const char **__restrict src, size_t srclen,
                  size_t n, mbstate_t *__restrict st);
size_t wcsrtombs(char *__restrict dst, const wchar_t **__restrict src, size_t n,
                 mbstate_t *__restrict st);
int wcwidth(wchar_t wc);                /* columns on a terminal: -1, 0, 1, 2 */
int wcswidth(const wchar_t *s, size_t n);

size_t wcslen(const wchar_t *s);
size_t wcsnlen(const wchar_t *s, size_t n);
wchar_t *wcscpy(wchar_t *__restrict dst, const wchar_t *__restrict src);
wchar_t *wcsncpy(wchar_t *__restrict dst, const wchar_t *__restrict src, size_t n);
wchar_t *wcscat(wchar_t *__restrict dst, const wchar_t *__restrict src);
wchar_t *wcsncat(wchar_t *__restrict dst, const wchar_t *__restrict src, size_t n);
int wcscmp(const wchar_t *a, const wchar_t *b);
int wcsncmp(const wchar_t *a, const wchar_t *b, size_t n);
int wcscasecmp(const wchar_t *a, const wchar_t *b);
int wcscoll(const wchar_t *a, const wchar_t *b);
wchar_t *wcschr(const wchar_t *s, wchar_t c);
wchar_t *wcsrchr(const wchar_t *s, wchar_t c);
size_t wcsspn(const wchar_t *s, const wchar_t *accept);
size_t wcscspn(const wchar_t *s, const wchar_t *reject);
wchar_t *wcspbrk(const wchar_t *s, const wchar_t *accept);
wchar_t *wcsstr(const wchar_t *hay, const wchar_t *needle);
wchar_t *wcstok(wchar_t *__restrict s, const wchar_t *__restrict delim,
                wchar_t **__restrict save);
wchar_t *wcsdup(const wchar_t *s);
wchar_t *wmemcpy(wchar_t *__restrict dst, const wchar_t *__restrict src, size_t n);
wchar_t *wmemmove(wchar_t *dst, const wchar_t *src, size_t n);
wchar_t *wmemset(wchar_t *dst, wchar_t c, size_t n);
int wmemcmp(const wchar_t *a, const wchar_t *b, size_t n);
wchar_t *wmemchr(const wchar_t *s, wchar_t c, size_t n);
long wcstol(const wchar_t *__restrict s, wchar_t **__restrict end, int base);
unsigned long wcstoul(const wchar_t *__restrict s, wchar_t **__restrict end, int base);
long long wcstoll(const wchar_t *__restrict s, wchar_t **__restrict end, int base);
unsigned long long wcstoull(const wchar_t *__restrict s, wchar_t **__restrict end, int base);
double wcstod(const wchar_t *__restrict s, wchar_t **__restrict end);

wint_t fgetwc(FILE *f);
wint_t getwc(FILE *f);
wint_t getwchar(void);
wint_t ungetwc(wint_t c, FILE *f);
wchar_t *fgetws(wchar_t *__restrict s, int n, FILE *__restrict f);
wint_t fputwc(wchar_t c, FILE *f);
wint_t putwc(wchar_t c, FILE *f);
wint_t putwchar(wchar_t c);
int fputws(const wchar_t *__restrict s, FILE *__restrict f);
__END_DECLS

#endif
