/* Runtime of the kernel test programs (tests/user/kernel_*.c).
 *
 * They talk to the kernel directly, without the C library, so that they
 * test the system call interface itself and can run before a libc exists:
 * tests/test_process.py builds them with -DKT_STANDALONE, which adds the
 * program entry and the few functions the compiler expects.  Built by the
 * root Makefile they are ordinary programs whose main() the C library calls.
 * Output goes to the kernel log (and so to the serial line) with klog(2). */
#ifndef KERNEL_TEST_H
#define KERNEL_TEST_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <minios/errno.h>
#include <minios/fs.h>
#include <minios/process.h>
#include <minios/syscall.h>
#include <minios/sysinfo.h>
#include <minios/time.h>
#include <minios/utsname.h>

/* --- System calls ------------------------------------------------------------ */
long kt_syscall(long nr, long a, long b, long c, long d, long e, long f);
#ifdef __x86_64__
__asm__(".text\n.globl kt_syscall\n.type kt_syscall,@function\nkt_syscall:\n"
        "  mov %rdi, %rax\n  mov %rsi, %rdi\n  mov %rdx, %rsi\n  mov %rcx, %rdx\n"
        "  mov %r8, %r10\n  mov %r9, %r8\n  mov 8(%rsp), %r9\n  int $0x80\n  ret\n"
        /* A signal handler returns here; the stack pointer is at the frame. */
        ".globl kt_restorer\nkt_restorer:\n  mov $18, %eax\n  int $0x80\n  hlt\n");
#else
__asm__(".text\n.globl kt_syscall\n.type kt_syscall,@function\nkt_syscall:\n"
        "  push %ebx\n  push %esi\n  push %edi\n  push %ebp\n"
        "  mov 20(%esp), %eax\n  mov 24(%esp), %ebx\n  mov 28(%esp), %ecx\n"
        "  mov 32(%esp), %edx\n  mov 36(%esp), %esi\n  mov 40(%esp), %edi\n"
        "  mov 44(%esp), %ebp\n  int $0x80\n"
        "  pop %ebp\n  pop %edi\n  pop %esi\n  pop %ebx\n  ret\n"
        ".globl kt_restorer\nkt_restorer:\n  mov $18, %eax\n  int $0x80\n  hlt\n");
#endif
void kt_restorer(void);

#define SC(nr, ...) KT_SC(nr, ##__VA_ARGS__, 0, 0, 0, 0, 0, 0)
#define KT_SC(nr, a, b, c, d, e, f, ...)                                       \
    kt_syscall((long)(nr), (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))

/* --- Strings and output --------------------------------------------------------- */
static inline size_t kt_strlen(const char *s)
{
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
static inline int kt_strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return (unsigned char)*a - (unsigned char)*b;
}
static inline int kt_memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; i++)
        if (x[i] != y[i]) return x[i] - y[i];
    return 0;
}
/* volatile: the compiler must not turn these loops into calls to memset
 * and memcpy, which only exist when a C library is linked. */
static inline void kt_memset(void *dst, int c, size_t n)
{
    volatile unsigned char *d = dst;
    while (n--) *d++ = (unsigned char)c;
}
static inline void kt_memcpy(void *dst, const void *src, size_t n)
{
    volatile unsigned char *d = dst;
    const unsigned char *s = src;
    while (n--) *d++ = *s++;
}
static inline const char *kt_strstr(const char *hay, const char *needle)
{
    size_t n = kt_strlen(needle);
    for (; *hay; hay++)
        if (!kt_memcmp(hay, needle, n) && kt_strlen(hay) >= n) return hay;
    return 0;
}

static inline char *kt_number(char *end, unsigned long long v, unsigned base)
{
    *--end = 0;
    do *--end = "0123456789abcdef"[v % base];
    while (v /= base);
    return end;
}
/* %s %d %u %x %p %c with l/ll/z; enough for test messages. */
static inline int kt_vformat(char *buf, size_t size, const char *fmt, va_list ap)
{
    size_t n = 0;
#define KT_PUT(c) do { if (n + 1 < size) buf[n++] = (c); } while (0)
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            KT_PUT(*fmt);
            continue;
        }
        int longs = 0;
        fmt++;
        while (*fmt == 'l' || *fmt == 'z') longs += *fmt == 'z' ? (int)(sizeof(size_t) / 8) + 1 : 1, fmt++;
        char tmp[32], *s = tmp;
        unsigned long long v = 0;
        switch (*fmt) {
        case 's':
            s = va_arg(ap, char *);
            if (!s) s = "(null)";
            break;
        case 'c':
            tmp[0] = (char)va_arg(ap, int), tmp[1] = 0;
            break;
        case 'd': {
            long long d = longs > 1 ? va_arg(ap, long long) : longs ? va_arg(ap, long) : va_arg(ap, int);
            s = kt_number(tmp + sizeof(tmp), d < 0 ? 0ull - (unsigned long long)d : (unsigned long long)d, 10);
            if (d < 0) *--s = '-';
            break;
        }
        case 'p':
            v = (uintptr_t)va_arg(ap, void *);
            s = kt_number(tmp + sizeof(tmp), v, 16);
            *--s = 'x', *--s = '0';
            break;
        case 'u': case 'x':
            v = longs > 1 ? va_arg(ap, unsigned long long) : longs ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            s = kt_number(tmp + sizeof(tmp), v, *fmt == 'x' ? 16 : 10);
            break;
        default:
            tmp[0] = *fmt, tmp[1] = 0;
        }
        while (*s) KT_PUT(*s++);
    }
#undef KT_PUT
    if (size) buf[n] = 0;
    return (int)n;
}
static inline int kt_format(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = kt_vformat(buf, size, fmt, ap);
    va_end(ap);
    return n;
}
/* One line into the kernel log (root only). */
static inline void kt_log(const char *fmt, ...)
{
    char line[400];
    va_list ap;
    va_start(ap, fmt);
    int n = kt_vformat(line, sizeof(line), fmt, ap);
    va_end(ap);
    SC(SYS_klog, KLOG_WRITE, line, n);
}

/* --- Checks -------------------------------------------------------------------- */
static int kt_failures;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            kt_failures++;                                                     \
            kt_log("[UTEST] CHECK %s:%d: %s", __FILE__, __LINE__, #cond);      \
        }                                                                      \
    } while (0)
#define CHECK_EQ(a, b)                                                         \
    do {                                                                       \
        long long kt_a = (long long)(a), kt_b = (long long)(b);                \
        if (kt_a != kt_b) {                                                    \
            kt_failures++;                                                     \
            kt_log("[UTEST] CHECK %s:%d: %s == %s (%lld vs %lld)", __FILE__,   \
                   __LINE__, #a, #b, kt_a, kt_b);                              \
        }                                                                      \
    } while (0)

static inline void kt_exit(int code) __attribute__((noreturn));
static inline void kt_exit(int code)
{
    for (;;) SC(SYS_exit_group, code);
}

/* The auxiliary vector follows the environment on the initial stack. */
static inline uintptr_t kt_auxv(char **argv, int argc, uintptr_t type, int *found)
{
    char **p = argv + argc + 1;
    while (*p) p++;
    for (uintptr_t *a = (uintptr_t *)(p + 1); a[0]; a += 2)
        if (a[0] == type) {
            if (found) *found = 1;
            return a[1];
        }
    if (found) *found = 0;
    return 0;
}

int main(int argc, char **argv);

#ifdef KT_STANDALONE
uintptr_t kt_entry_sp;          /* stack pointer the kernel started us with */
#ifdef KT_PIE
/* A static position-independent program relocates itself: the kernel only
 * maps it somewhere.  Runs before anything that needs a relocation. */
extern const char __ehdr_start[] __attribute__((visibility("hidden")));
extern const uintptr_t _DYNAMIC[] __attribute__((visibility("hidden")));
static void kt_relocate(void)
{
    uintptr_t base = (uintptr_t)__ehdr_start, table = 0, size = 0, entry = 0;
#ifdef __x86_64__
    enum { DT_TABLE = 7, DT_SIZE = 8, DT_ENTRY = 9, R_RELATIVE = 8 };   /* RELA */
#else
    enum { DT_TABLE = 17, DT_SIZE = 18, DT_ENTRY = 19, R_RELATIVE = 8 };        /* REL */
#endif
    for (const uintptr_t *d = _DYNAMIC; d[0]; d += 2) {
        if (d[0] == DT_TABLE) table = d[1];
        if (d[0] == DT_SIZE) size = d[1];
        if (d[0] == DT_ENTRY) entry = d[1];
    }
    for (uintptr_t at = 0; entry && at < size; at += entry) {
        uintptr_t *r = (uintptr_t *)(base + table + at);
        if ((r[1] & 0xff) != R_RELATIVE) continue;
#ifdef __x86_64__
        *(uintptr_t *)(base + r[0]) = base + r[2];
#else
        *(uintptr_t *)(base + r[0]) += base;
#endif
    }
}
#endif
void kt_start(uintptr_t *sp) __attribute__((noreturn, used));
void kt_start(uintptr_t *sp)
{
#ifdef KT_PIE
    kt_relocate();
#endif
    kt_entry_sp = (uintptr_t)sp;
    kt_exit(main((int)sp[0], (char **)(sp + 1)));
}
#ifdef __x86_64__
__asm__(".text\n.globl _start\n_start:\n  xor %ebp, %ebp\n  mov %rsp, %rdi\n"
        "  and $-16, %rsp\n  call kt_start\n  hlt\n");
#else
__asm__(".text\n.globl _start\n_start:\n  xor %ebp, %ebp\n  mov %esp, %eax\n"
        "  and $-16, %esp\n  sub $12, %esp\n  push %eax\n  call kt_start\n  hlt\n");
#endif
/* The compiler may still emit calls to these for structure copies. */
void *memset(void *dst, int c, size_t n) { kt_memset(dst, c, n); return dst; }
void *memcpy(void *dst, const void *src, size_t n) { kt_memcpy(dst, src, n); return dst; }
#ifndef __x86_64__
/* 64-bit division, which the compiler leaves to a library on i686. */
static unsigned long long kt_divide(unsigned long long n, unsigned long long d,
                                    unsigned long long *rest)
{
    unsigned long long q = 0, r = 0;
    for (int bit = 63; bit >= 0; bit--) {
        r = r << 1 | (n >> bit & 1);
        if (r >= d) r -= d, q |= 1ull << bit;
    }
    if (rest) *rest = r;
    return q;
}
unsigned long long __udivdi3(unsigned long long n, unsigned long long d) { return kt_divide(n, d, 0); }
unsigned long long __umoddi3(unsigned long long n, unsigned long long d)
{
    unsigned long long r;
    kt_divide(n, d, &r);
    return r;
}
long long __divdi3(long long n, long long d)
{
    unsigned long long q = kt_divide(n < 0 ? 0ull - (unsigned long long)n : (unsigned long long)n,
                                     d < 0 ? 0ull - (unsigned long long)d : (unsigned long long)d, 0);
    return (n < 0) != (d < 0) ? -(long long)q : (long long)q;
}
long long __moddi3(long long n, long long d)
{
    unsigned long long r;
    kt_divide(n < 0 ? 0ull - (unsigned long long)n : (unsigned long long)n,
              d < 0 ? 0ull - (unsigned long long)d : (unsigned long long)d, &r);
    return n < 0 ? -(long long)r : (long long)r;
}
#endif
#endif /* KT_STANDALONE */

#endif
