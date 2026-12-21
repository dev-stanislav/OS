/* Threads: creation, termination, joining, thread-specific data. */
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "libc.h"

#define DEFAULT_STACK (256u << 10)      /* grows on demand: only touched pages cost */
#define CACHED_MAPS 4

hidden void __thread_entry(void *);
hidden __attribute__((__noreturn__)) void __thread_main(struct __pthread *self);

static lock_t threads_lock;
/* A detached thread cannot unmap the stack it runs on.  It leaves its block
 * here; whoever creates or detaches the next thread releases it once the
 * kernel has cleared `tid`. */
static struct __pthread *finished;
static struct { void *map; size_t size, guard; } cache[CACHED_MAPS];

static void release_map(void *map, size_t size, size_t guard)
{
    lock(&threads_lock);
    for (int i = 0; i < CACHED_MAPS; i++)
        if (!cache[i].map) {
            cache[i].map = map, cache[i].size = size, cache[i].guard = guard;
            map = 0;
            break;
        }
    unlock(&threads_lock);
    if (map) SC(SYS_munmap, map, size);
}

static void reap(void)
{
    struct __pthread *dead = 0, **link, *p;
    lock(&threads_lock);
    for (link = &finished; (p = *link);) {
        if (__atomic_load_n(&p->tid, __ATOMIC_ACQUIRE)) {
            link = &p->next;
        } else {
            *link = p->next;
            p->next = dead;
            dead = p;
        }
    }
    unlock(&threads_lock);
    while ((p = dead)) {
        dead = p->next;
        release_map(p->map, p->map_size, p->guard);
    }
}

static void *get_map(size_t size, size_t guard, int *used)
{
    void *map = 0;
    lock(&threads_lock);
    for (int i = 0; i < CACHED_MAPS && !map; i++)
        if (cache[i].map && cache[i].size == size && cache[i].guard == guard) {
            map = cache[i].map;
            cache[i].map = 0;
        }
    unlock(&threads_lock);
    if ((*used = !!map)) return map;
    long r = SC(SYS_mmap, 0, size, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
    if (is_error(r)) return 0;
    if (guard && is_error(SC(SYS_mprotect, r, guard, PROT_NONE))) {
        SC(SYS_munmap, r, size);
        return 0;
    }
    return (void *)r;
}

int pthread_create(pthread_t *restrict thread, const pthread_attr_t *restrict attr,
                   void *(*start)(void *), void *restrict arg)
{
    size_t stack = attr && attr->__stacksize ? attr->__stacksize : DEFAULT_STACK;
    size_t guard = attr && attr->__stacksize ? ALIGN_UP(attr->__guardsize, PAGE) : PAGE;
    size_t tls = __tls_block_size(), size;
    void *map;
    int used = 0;
    reap();
    if (attr && attr->__stackaddr) {
        /* The caller's stack; only the TLS block is ours. */
        guard = 0;
        size = ALIGN_UP(tls, PAGE);
        map = get_map(size, 0, &used);
    } else {
        if (stack > SIZE_MAX / 2 - guard - tls) return EINVAL;
        size = ALIGN_UP(guard + stack + tls, PAGE);
        map = get_map(size, guard, &used);
    }
    if (!map) return EAGAIN;
    char *top = (char *)map + size;
    if (used) memset(top - tls, 0, tls);
    struct __pthread *p = __tls_setup(top - tls, tls);
    p->map = map;
    p->map_size = size;
    p->guard = guard;
    p->start = start;
    p->arg = arg;
    p->state = attr && attr->__detached ? THREAD_DETACHED : THREAD_JOINABLE;
    if (attr && attr->__stackaddr) {
        p->stack = attr->__stackaddr;
        p->stack_size = stack;
    } else {
        p->stack = (char *)map + guard;
        p->stack_size = size - guard - tls;
    }
    p->tid = -1;                        /* "running" until the kernel sets it */

    struct thread_args args = {
        .entry = __thread_entry, .arg = p, .stack = p->stack, .stack_size = p->stack_size,
        .tls = (uintptr_t)p, .tid_ptr = &p->tid,
    };
    __libc.threaded = 1;
    __atomic_add_fetch(&__libc.nthreads, 1, __ATOMIC_RELAXED);
    *thread = p;                        /* visible before the thread runs */
    long r = SC(SYS_thread_create, &args);
    if (is_error(r)) {
        __atomic_sub_fetch(&__libc.nthreads, 1, __ATOMIC_RELAXED);
        release_map(map, size, guard);
        return r == -ENOMEM ? EAGAIN : (int)-r;
    }
    int unset = -1;                     /* unless the thread was faster */
    __atomic_compare_exchange_n(&p->tid, &unset, (int)r, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
    return 0;
}

void __thread_main(struct __pthread *self)
{
    self->tid = (int)SC(SYS_gettid);    /* in case we run before tid_ptr is set */
    pthread_exit(self->start(self->arg));
}

void pthread_exit(void *result)
{
    struct __pthread *self = __self();
    self->result = result;
    __tsd_run_destructors(self);
    __malloc_thread_exit(self);
    /* The last thread ends the process, with everything exit() implies. */
    if (__atomic_sub_fetch(&__libc.nthreads, 1, __ATOMIC_ACQ_REL) == 0) {
        __libc.nthreads = 1;
        exit(0);
    }
    /* From here on a handler must not run: the stack may disappear. */
    sigset_t all = ~(sigset_t)0;
    SC(SYS_sigprocmask, SIG_BLOCK, &all, 0);
    if (__atomic_exchange_n(&self->state, THREAD_EXITED, __ATOMIC_ACQ_REL) == THREAD_DETACHED &&
        self->map) {
        lock(&threads_lock);
        self->next = finished;
        finished = self;
        unlock(&threads_lock);
    }
    for (;;) SC(SYS_thread_exit, 0);
}

int pthread_join(pthread_t t, void **result)
{
    if (t == __self()) return EDEADLK;
    unsigned joinable = THREAD_JOINABLE;
    if (!__atomic_compare_exchange_n(&t->state, &joinable, THREAD_JOINING, 0, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE) &&
        joinable != THREAD_EXITED)
        return EINVAL;                  /* detached, or somebody else joins */
    int tid;
    while ((tid = __atomic_load_n(&t->tid, __ATOMIC_ACQUIRE))) futex_wait(&t->tid, (unsigned)tid, 0);
    if (result) *result = t->result;
    if (t->map) release_map(t->map, t->map_size, t->guard);
    return 0;
}

int pthread_detach(pthread_t t)
{
    unsigned joinable = THREAD_JOINABLE;
    if (__atomic_compare_exchange_n(&t->state, &joinable, THREAD_DETACHED, 0, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE))
        return 0;
    if (joinable != THREAD_EXITED) return EINVAL;
    lock(&threads_lock);                /* already over: hand it to reap() */
    t->next = finished;
    finished = t;
    unlock(&threads_lock);
    reap();
    return 0;
}

pthread_t pthread_self(void) { return __self(); }
int pthread_equal(pthread_t a, pthread_t b) { return a == b; }
int pthread_kill(pthread_t t, int sig)
{
    int tid = __atomic_load_n(&t->tid, __ATOMIC_ACQUIRE);
    if (tid <= 0) return tid ? EAGAIN : ESRCH;
    return (int)-SC(SYS_tkill, tid, sig);
}
int pthread_setname_np(pthread_t t, const char *name)
{
    strlcpy(t->name, name, sizeof(t->name));
    return t == __self() ? (int)-SC(SYS_set_name, name) : 0;
}
int pthread_getname_np(pthread_t t, char *buf, size_t size)
{
    return strlcpy(buf, t->name, size) < size ? 0 : ERANGE;
}

/* --- Thread-specific data ------------------------------------------------ */
static struct { int used; void (*destructor)(void *); } keys[TSD_KEYS];
static lock_t keys_lock;

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *))
{
    int r = EAGAIN;
    lock(&keys_lock);
    for (unsigned i = 0; i < TSD_KEYS; i++)
        if (!keys[i].used) {
            keys[i].used = 1;
            keys[i].destructor = destructor;
            *key = i;
            r = 0;
            break;
        }
    unlock(&keys_lock);
    return r;
}
int pthread_key_delete(pthread_key_t key)
{
    if (key >= TSD_KEYS || !keys[key].used) return EINVAL;
    lock(&keys_lock);
    keys[key].used = 0;
    keys[key].destructor = 0;
    unlock(&keys_lock);
    __self()->tsd[key] = 0;
    return 0;
}
void *pthread_getspecific(pthread_key_t key) { return key < TSD_KEYS ? __self()->tsd[key] : 0; }
int pthread_setspecific(pthread_key_t key, const void *value)
{
    if (key >= TSD_KEYS || !keys[key].used) return EINVAL;
    struct __pthread *self = __self();
    self->tsd[key] = (void *)value;
    self->has_tsd = 1;
    return 0;
}
void __tsd_run_destructors(struct __pthread *self)
{
    for (int round = 0; self->has_tsd && round < PTHREAD_DESTRUCTOR_ITERATIONS; round++) {
        self->has_tsd = 0;
        for (unsigned i = 0; i < TSD_KEYS; i++) {
            void *value = self->tsd[i];
            void (*fn)(void *) = keys[i].destructor;
            self->tsd[i] = 0;
            if (value && fn) fn(value);
        }
    }
}

/* --- Attributes ---------------------------------------------------------- */
int pthread_attr_init(pthread_attr_t *a)
{
    *a = (pthread_attr_t){ .__stacksize = DEFAULT_STACK, .__guardsize = PAGE };
    return 0;
}
int pthread_attr_destroy(pthread_attr_t *a) { return (void)a, 0; }
int pthread_attr_setdetachstate(pthread_attr_t *a, int s)
{
    if (s != PTHREAD_CREATE_JOINABLE && s != PTHREAD_CREATE_DETACHED) return EINVAL;
    return a->__detached = s, 0;
}
int pthread_attr_getdetachstate(const pthread_attr_t *a, int *s) { return *s = a->__detached, 0; }
int pthread_attr_setstacksize(pthread_attr_t *a, size_t size)
{
    if (size < PTHREAD_STACK_MIN || size > SIZE_MAX / 4) return EINVAL;
    return a->__stacksize = size, 0;
}
int pthread_attr_getstacksize(const pthread_attr_t *restrict a, size_t *restrict size)
{
    return *size = a->__stacksize, 0;
}
int pthread_attr_setguardsize(pthread_attr_t *a, size_t size)
{
    if (size > SIZE_MAX / 8) return EINVAL;
    return a->__guardsize = size, 0;
}
int pthread_attr_getguardsize(const pthread_attr_t *restrict a, size_t *restrict size)
{
    return *size = a->__guardsize, 0;
}
int pthread_attr_setstack(pthread_attr_t *a, void *addr, size_t size)
{
    if (size < PTHREAD_STACK_MIN) return EINVAL;
    a->__stackaddr = addr;
    a->__stacksize = size;
    return 0;
}
int pthread_attr_getstack(const pthread_attr_t *restrict a, void **restrict addr,
                          size_t *restrict size)
{
    *addr = a->__stackaddr;
    *size = a->__stacksize;
    return 0;
}
int pthread_getattr_np(pthread_t t, pthread_attr_t *a)
{
    pthread_attr_init(a);
    if (!t->stack) return ENOSYS;       /* the kernel owns the main stack */
    a->__stackaddr = t->stack;
    a->__stacksize = t->stack_size;
    a->__guardsize = t->guard;
    a->__detached = t->state == THREAD_DETACHED;
    return 0;
}
