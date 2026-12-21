/* Memory and string primitives.  The compiler emits calls to memcpy, memset,
 * memmove and memcmp on its own, so these must exist in every kernel. */
#include <kernel/string.h>

/* The compiler must not turn these loops back into calls to themselves. */
#define NO_LOOP_IDIOM __attribute__((no_builtin))

NO_LOOP_IDIOM void *memset(void *dst, int value, size_t n)
{
    u8 *d = dst;
    u32 pattern = (u8)value * 0x01010101u;
    while (n && ((uintptr_t)d & 3)) *d++ = (u8)value, n--;
    size_t words = n / 4;
    __asm__ volatile("cld; rep stosl" : "+D"(d), "+c"(words) : "a"(pattern) : "memory");
    for (n &= 3; n; n--) *d++ = (u8)value;
    return dst;
}

NO_LOOP_IDIOM void *memcpy(void *restrict dst, const void *restrict src, size_t n)
{
    u8 *d = dst;
    const u8 *s = src;
    if (n >= 16) {
        while ((uintptr_t)d & 3) *d++ = *s++, n--;
        size_t words = n / 4;
        __asm__ volatile("cld; rep movsl" : "+D"(d), "+S"(s), "+c"(words) : : "memory");
        n &= 3;
    }
    while (n--) *d++ = *s++;
    return dst;
}

NO_LOOP_IDIOM void *memmove(void *dst, const void *src, size_t n)
{
    u8 *d = dst;
    const u8 *s = src;
    if (d == s || n == 0) return dst;
    if (d < s || d >= s + n) return memcpy(dst, src, n);
    d += n;
    s += n;
    while (n && ((uintptr_t)d & 3)) *--d = *--s, n--;
    if (n >= 4) {
        size_t words = n / 4;
        d -= 4;
        s -= 4;
        __asm__ volatile("std; rep movsl; cld" : "+D"(d), "+S"(s), "+c"(words) : : "memory");
        d += 4;
        s += 4;
        n &= 3;
    }
    while (n--) *--d = *--s;
    return dst;
}

NO_LOOP_IDIOM int memcmp(const void *a, const void *b, size_t n)
{
    const u8 *x = a, *y = b;
    for (; n; n--, x++, y++)
        if (*x != *y) return *x - *y;
    return 0;
}

void *memchr(const void *s, int c, size_t n)
{
    const u8 *p = s;
    for (; n; n--, p++)
        if (*p == (u8)c) return (void *)p;
    return NULL;
}

NO_LOOP_IDIOM size_t strlen(const char *s)
{
    const char *p = s;
    while (*p) p++;
    return (size_t)(p - s);
}

size_t strnlen(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return (u8)*a - (u8)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        if (*a != *b) return (u8)*a - (u8)*b;
        if (!*a) break;
    }
    return 0;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

int strcasecmp(const char *a, const char *b)
{
    while (*a && lower((u8)*a) == lower((u8)*b)) a++, b++;
    return lower((u8)*a) - lower((u8)*b);
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}

char *strrchr(const char *s, int c)
{
    const char *found = NULL;
    do {
        if (*s == (char)c) found = s;
    } while (*s++);
    return (char *)found;
}

char *strstr(const char *haystack, const char *needle)
{
    size_t n = strlen(needle);
    for (; *haystack; haystack++)
        if (!strncmp(haystack, needle, n)) return (char *)haystack;
    return n ? NULL : (char *)haystack;
}

size_t strlcpy(char *dst, const char *src, size_t size)
{
    size_t n = strlen(src);
    if (size) {
        size_t copy = n < size ? n : size - 1;
        memcpy(dst, src, copy);
        dst[copy] = 0;
    }
    return n;
}

size_t strlcat(char *dst, const char *src, size_t size)
{
    size_t used = strnlen(dst, size);
    return used + strlcpy(dst + used, src, size - used);
}
