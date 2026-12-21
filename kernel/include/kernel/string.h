/* Freestanding string and formatting helpers (kernel/lib). */
#pragma once

#include <kernel/types.h>

void *memset(void *dst, int value, size_t n);
void *memcpy(void *restrict dst, const void *restrict src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
int memcmp(const void *a, const void *b, size_t n);
void *memchr(const void *s, int c, size_t n);
size_t strlen(const char *s);
size_t strnlen(const char *s, size_t max);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
int strcasecmp(const char *a, const char *b);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strstr(const char *haystack, const char *needle);
/* Always NUL-terminate; return strlen(src) so truncation is detectable. */
size_t strlcpy(char *dst, const char *src, size_t size);
size_t strlcat(char *dst, const char *src, size_t size);

/* %d %i %u %x %X %o %c %s %p %% with flags, width, precision, h/hh/l/ll/z/j/t;
 * %pI4 prints an IPv4 address, %pM a MAC address (pointer to bytes). */
int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) __printf(3, 0);
int snprintf(char *buf, size_t size, const char *fmt, ...) __printf(3, 4);
/* Returns the number of characters actually stored. */
int scnprintf(char *buf, size_t size, const char *fmt, ...) __printf(3, 4);

/* Strict parsers: base 0 auto-detects 0x/0; return 0 or -EINVAL/-ERANGE. */
int kstrtou64(const char *s, unsigned base, u64 *out);
int kstrtou32(const char *s, unsigned base, u32 *out);

u32 crc32(u32 seed, const void *data, size_t n);        /* IEEE, seed 0 */
u32 crc32c(u32 seed, const void *data, size_t n);       /* Castagnoli */
