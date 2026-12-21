/* Private declarations of the C library. */
#ifndef LIBC_H
#define LIBC_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <minios/syscall.h>
#include <minios/time.h>
#include <sys/types.h>

#define hidden __attribute__((__visibility__("hidden")))
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define countof(a) (sizeof(a) / sizeof((a)[0]))
#define ALIGN_UP(x, a) (((uintptr_t)(x) + (a) - 1) & ~((uintptr_t)(a) - 1))
#define PAGE 4096u
#define alias_of(name) __attribute__((__alias__(#name)))

/* --- System calls -------------------------------------------------------- */
/* The only place that enters the kernel (arch/<arch>/entry.asm).  A program
 * linked with another definition runs on top of another kernel; the Linux test
 * personality in tests/host/libc/linux relies on it. */
long __syscall(long number, long a, long b, long c, long d, long e, long f);

#define SC_(n, a, b, c, d, e, f, ...)                                          \
    __syscall(n, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))
#define SC(...) SC_(__VA_ARGS__, 0, 0, 0, 0, 0, 0, 0)       /* -errno on error */
#define SCE(...) __ret(SC(__VA_ARGS__))                     /* -1 and errno */
/* 64-bit values travel as two arguments. */
#define LOHI(v) (uint32_t)(v), (uint32_t)((uint64_t)(v) >> 32)

static inline int is_error(long r) { return (unsigned long)r > -4096UL; }
static inline long __ret(long r)
{
    if (unlikely(is_error(r))) {
        errno = (int)-r;
        return -1;
    }
    return r;
}

/* --- Threads ------------------------------------------------------------- */
#define TSD_KEYS 128
#define TCACHE_BINS 32

struct tcache_entry { struct tcache_entry *next; };

/* The thread control block sits directly above the static TLS image, so the
 * thread pointer (%gs / %fs) addresses both. */
struct __pthread {
    struct __pthread *self;             /* must be first: %gs:0 */
    int err;                            /* errno */
    int herr;                           /* h_errno */
    int tid;                            /* cleared by the kernel at exit */
    unsigned state;                     /* THREAD_* */
    void *(*start)(void *);
    void *arg;
    void *result;
    void *map;                          /* stack + TLS, NULL for main */
    size_t map_size;
    size_t guard;
    void *stack;
    size_t stack_size;
    struct __pthread *next;             /* list of finished detached threads */
    char name[32];
    unsigned char has_tsd, cache_off;
    void *tsd[TSD_KEYS];
    struct tcache_entry *cache[TCACHE_BINS];
    unsigned char cache_count[TCACHE_BINS];
};
enum { THREAD_JOINABLE, THREAD_DETACHED, THREAD_EXITED, THREAD_JOINING };

#ifdef LIBC_HOST_TEST           /* natively in a glibc process: see tests/host/libc */
extern __thread struct __pthread __host_self;
#define __self() (&__host_self)
#else
static inline __attribute__((__const__)) struct __pthread *__self(void)
{
    struct __pthread *p;
#ifdef __x86_64__
    __asm__("movq %%fs:0, %0" : "=r"(p));
#else
    __asm__("movl %%gs:0, %0" : "=r"(p));
#endif
    return p;
}
#endif

extern struct __libc {
    char **argv;
    size_t *auxv;
    int threaded;                       /* a second thread was ever created */
    unsigned nthreads;
    unsigned generation;                /* incremented in the child of fork() */
    size_t tls_size, tls_align, tls_image_size;
    const void *tls_image;
} __libc;

/* TLS + TCB: bytes needed, and placement at the top end of a block. */
size_t __tls_block_size(void);
struct __pthread *__tls_setup(void *block, size_t size);
void __tsd_run_destructors(struct __pthread *self);
void __malloc_thread_exit(struct __pthread *self);

/* Futex helpers.  `rel` may be NULL. */
static inline long futex_wait(void *addr, unsigned val, const struct timespec *rel)
{
    return SC(SYS_futex, addr, 0, val, rel);
}
static inline void futex_wake(void *addr, unsigned n) { SC(SYS_futex, addr, 1, n); }
/* Absolute time -> remaining time; -ETIMEDOUT when it has passed. */
int __abs_to_rel(clockid_t clock, const struct timespec *abstime, struct timespec *rel);

/* Small private lock: 0 free, 1 taken, 2 taken with waiters.  Uncontended and
 * single-threaded use never enters the kernel. */
typedef unsigned lock_t;
void __lock_slow(lock_t *l);
static inline void lock(lock_t *l)
{
    unsigned zero = 0;
    if (!__atomic_compare_exchange_n(l, &zero, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        __lock_slow(l);
}
static inline void unlock(lock_t *l)
{
    if (__atomic_exchange_n(l, 0, __ATOMIC_RELEASE) == 2) futex_wake(l, 1);
}

/* --- Hooks between modules ----------------------------------------------- */
void __stdio_exit(void);                /* flush everything */
void __malloc_fork(int stage);          /* 0 before, 1 parent, 2 child */
void __stdio_fork(int stage);
void __atfork_run(int stage);
__attribute__((__noreturn__)) void __fatal(const char *msg);
int __spawn_shell(const char *command, const int fds[3]);
int __open_cloexec(const char *path, int flags);
char *__read_small_file(const char *path, size_t max, size_t *len);

/* UTF-8: decodes one character of at most n bytes; returns its length, 0 for
 * an invalid or -1 for an incomplete sequence. */
int __utf8_decode(const char *s, size_t n, uint32_t *cp);
int __utf8_encode(char *s, uint32_t cp);

#endif
