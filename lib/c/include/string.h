#ifndef _STRING_H
#define _STRING_H

#include <stddef.h>
#include <strings.h>
#include <sys/cdefs.h>

__BEGIN_DECLS
void *memcpy(void *__restrict dst, const void *__restrict src, size_t n);
void *mempcpy(void *__restrict dst, const void *__restrict src, size_t n);
void *memccpy(void *__restrict dst, const void *__restrict src, int c, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
void *memchr(const void *s, int c, size_t n);
void *memrchr(const void *s, int c, size_t n);
void *rawmemchr(const void *s, int c);
void *memmem(const void *hay, size_t haylen, const void *needle, size_t needlelen);
void explicit_bzero(void *p, size_t n);
/* 0 if equal; the time depends only on n. */
int timingsafe_bcmp(const void *a, const void *b, size_t n);
int timingsafe_memcmp(const void *a, const void *b, size_t n);

char *strcpy(char *__restrict dst, const char *__restrict src);
char *stpcpy(char *__restrict dst, const char *__restrict src);
char *strncpy(char *__restrict dst, const char *__restrict src, size_t n);
char *stpncpy(char *__restrict dst, const char *__restrict src, size_t n);
size_t strlcpy(char *__restrict dst, const char *__restrict src, size_t size);
char *strcat(char *__restrict dst, const char *__restrict src);
char *strncat(char *__restrict dst, const char *__restrict src, size_t n);
size_t strlcat(char *__restrict dst, const char *__restrict src, size_t size);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
int strcoll(const char *a, const char *b);
size_t strxfrm(char *__restrict dst, const char *__restrict src, size_t n);
int strverscmp(const char *a, const char *b);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strchrnul(const char *s, int c);
size_t strspn(const char *s, const char *accept);
size_t strcspn(const char *s, const char *reject);
char *strpbrk(const char *s, const char *accept);
char *strstr(const char *hay, const char *needle);
char *strcasestr(const char *hay, const char *needle);
char *strnstr(const char *hay, const char *needle, size_t n);
char *strtok(char *__restrict s, const char *__restrict delim);
char *strtok_r(char *__restrict s, const char *__restrict delim, char **__restrict save);
char *strsep(char **__restrict s, const char *__restrict delim);
size_t strlen(const char *s);
size_t strnlen(const char *s, size_t n);
char *strdup(const char *s) __malloclike;
char *strndup(const char *s, size_t n) __malloclike;
char *strerror(int code);
int strerror_r(int code, char *buf, size_t size);       /* POSIX variant */
char *strsignal(int sig);
__END_DECLS

#endif
