/* Mutexes, condition variables, reader-writer locks, barriers, semaphores and
 * once: all built on futex(), entering the kernel only to sleep or to wake. */
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include "libc.h"

#define load(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)

static int cas(unsigned *p, unsigned expect, unsigned value)
{
    return __atomic_compare_exchange_n(p, &expect, value, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

/* Sleeps while *addr == val, at most until `abstime`.  0 = look again. */
static int wait_until(unsigned *addr, unsigned val, clockid_t clock, const struct timespec *abstime)
{
    struct timespec rel;
    if (abstime) {
        int r = __abs_to_rel(clock, abstime, &rel);
        if (r) return -r;
    }
    long r = futex_wait(addr, val, abstime ? &rel : 0);
    return r == -ETIMEDOUT && abstime ? ETIMEDOUT : 0;
}

/* --- Mutexes ------------------------------------------------------------- */
int pthread_mutexattr_init(pthread_mutexattr_t *a) { return a->__type = 0, 0; }
int pthread_mutexattr_destroy(pthread_mutexattr_t *a) { return (void)a, 0; }
int pthread_mutexattr_settype(pthread_mutexattr_t *a, int type)
{
    if (type < PTHREAD_MUTEX_NORMAL || type > PTHREAD_MUTEX_ERRORCHECK) return EINVAL;
    return a->__type = (unsigned)type, 0;
}
int pthread_mutexattr_gettype(const pthread_mutexattr_t *restrict a, int *restrict type)
{
    return *type = (int)a->__type, 0;
}
int pthread_mutexattr_setpshared(pthread_mutexattr_t *a, int shared)
{
    (void)a;
    return shared == PTHREAD_PROCESS_PRIVATE || shared == PTHREAD_PROCESS_SHARED ? 0 : EINVAL;
}
int pthread_mutex_init(pthread_mutex_t *restrict m, const pthread_mutexattr_t *restrict a)
{
    *m = (pthread_mutex_t){ .__type = a ? a->__type : 0 };
    return 0;
}
int pthread_mutex_destroy(pthread_mutex_t *m) { return load(&m->__lock) ? EBUSY : 0; }

int pthread_mutex_trylock(pthread_mutex_t *m)
{
    if (likely(cas(&m->__lock, 0, 1))) {
        if (m->__type) m->__owner = (unsigned)__self()->tid;
        return 0;
    }
    if (m->__type == PTHREAD_MUTEX_RECURSIVE && m->__owner == (unsigned)__self()->tid) {
        if (m->__count == UINT_MAX) return EAGAIN;
        m->__count++;
        return 0;
    }
    return EBUSY;
}
int pthread_mutex_timedlock(pthread_mutex_t *restrict m, const struct timespec *restrict abstime)
{
    int r = pthread_mutex_trylock(m);
    if (likely(r != EBUSY)) return r;
    if (m->__type == PTHREAD_MUTEX_ERRORCHECK && m->__owner == (unsigned)__self()->tid)
        return EDEADLK;
    while (__atomic_exchange_n(&m->__lock, 2, __ATOMIC_ACQUIRE))
        if ((r = wait_until(&m->__lock, 2, CLOCK_REALTIME, abstime))) return r;
    if (m->__type) m->__owner = (unsigned)__self()->tid;
    return 0;
}
int pthread_mutex_lock(pthread_mutex_t *m) { return pthread_mutex_timedlock(m, 0); }
int pthread_mutex_unlock(pthread_mutex_t *m)
{
    if (m->__type) {
        if (m->__owner != (unsigned)__self()->tid || !load(&m->__lock)) return EPERM;
        if (m->__count) {
            m->__count--;
            return 0;
        }
        m->__owner = 0;
    }
    if (__atomic_exchange_n(&m->__lock, 0, __ATOMIC_RELEASE) == 2) futex_wake(&m->__lock, 1);
    return 0;
}

/* --- Condition variables ------------------------------------------------- */
int pthread_condattr_init(pthread_condattr_t *a) { return a->__clock = CLOCK_REALTIME, 0; }
int pthread_condattr_destroy(pthread_condattr_t *a) { return (void)a, 0; }
int pthread_condattr_setclock(pthread_condattr_t *a, clockid_t clock)
{
    if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC) return EINVAL;
    return a->__clock = (unsigned)clock, 0;
}
int pthread_condattr_getclock(const pthread_condattr_t *restrict a, clockid_t *restrict clock)
{
    return *clock = (clockid_t)a->__clock, 0;
}
int pthread_cond_init(pthread_cond_t *restrict c, const pthread_condattr_t *restrict a)
{
    *c = (pthread_cond_t){ .__clock = a ? a->__clock : 0 };
    return 0;
}
int pthread_cond_destroy(pthread_cond_t *c) { return (void)c, 0; }

int pthread_cond_timedwait(pthread_cond_t *restrict c, pthread_mutex_t *restrict m,
                           const struct timespec *restrict abstime)
{
    if (abstime && (abstime->tv_nsec < 0 || abstime->tv_nsec >= 1000000000)) return EINVAL;
    __atomic_add_fetch(&c->__waiters, 1, __ATOMIC_SEQ_CST);
    /* Read before unlocking: a signal sent after the unlock changes it, and
     * the futex then refuses to sleep. */
    unsigned seq = load(&c->__seq);
    unsigned depth = m->__type == PTHREAD_MUTEX_RECURSIVE ? m->__count : 0;
    if (depth) m->__count = 0;
    int r = pthread_mutex_unlock(m);
    if (r) {
        m->__count = depth;
        __atomic_sub_fetch(&c->__waiters, 1, __ATOMIC_RELAXED);
        return r;
    }
    r = wait_until(&c->__seq, seq, (clockid_t)c->__clock, abstime);
    __atomic_sub_fetch(&c->__waiters, 1, __ATOMIC_RELAXED);
    /* After a broadcast several threads queue up here, so always leave the
     * mutex marked as contended. */
    while (__atomic_exchange_n(&m->__lock, 2, __ATOMIC_ACQUIRE)) futex_wait(&m->__lock, 2, 0);
    if (m->__type) m->__owner = (unsigned)__self()->tid;
    if (depth) m->__count = depth;
    return r;
}
int pthread_cond_wait(pthread_cond_t *restrict c, pthread_mutex_t *restrict m)
{
    return pthread_cond_timedwait(c, m, 0);
}
static int wake_cond(pthread_cond_t *c, unsigned n)
{
    if (__atomic_load_n(&c->__waiters, __ATOMIC_SEQ_CST)) {
        __atomic_add_fetch(&c->__seq, 1, __ATOMIC_ACQ_REL);
        futex_wake(&c->__seq, n);
    }
    return 0;
}
int pthread_cond_signal(pthread_cond_t *c) { return wake_cond(c, 1); }
int pthread_cond_broadcast(pthread_cond_t *c) { return wake_cond(c, INT_MAX); }

/* --- Reader-writer locks: number of readers or WRITER, plus WAITERS ------- */
#define WAITERS 0x80000000u
#define WRITER 0x7fffffffu
int pthread_rwlockattr_init(pthread_rwlockattr_t *a) { return a->__unused = 0, 0; }
int pthread_rwlockattr_destroy(pthread_rwlockattr_t *a) { return (void)a, 0; }
int pthread_rwlock_init(pthread_rwlock_t *restrict l, const pthread_rwlockattr_t *restrict a)
{
    (void)a;
    *l = (pthread_rwlock_t){ 0, 0 };
    return 0;
}
int pthread_rwlock_destroy(pthread_rwlock_t *l) { return load(&l->__state) ? EBUSY : 0; }
int pthread_rwlock_tryrdlock(pthread_rwlock_t *l)
{
    for (;;) {
        unsigned s = load(&l->__state);
        if ((s & WRITER) == WRITER) return EBUSY;
        if ((s & WRITER) == WRITER - 1) return EAGAIN;
        if (cas(&l->__state, s, s + 1)) return 0;
    }
}
int pthread_rwlock_trywrlock(pthread_rwlock_t *l) { return cas(&l->__state, 0, WRITER) ? 0 : EBUSY; }

static int rw_lock(pthread_rwlock_t *l, int (*try)(pthread_rwlock_t *), const struct timespec *abstime)
{
    int r;
    while ((r = try(l)) == EBUSY) {
        unsigned s = load(&l->__state);
        /* A reader only has to wait for a writer, a writer for everybody. */
        if (!s || (try == pthread_rwlock_tryrdlock && (s & WRITER) != WRITER)) continue;
        if (!(s & WAITERS) && !cas(&l->__state, s, s | WAITERS)) continue;
        if ((r = wait_until(&l->__state, s | WAITERS, CLOCK_REALTIME, abstime))) return r;
    }
    return r;
}
int pthread_rwlock_timedrdlock(pthread_rwlock_t *restrict l, const struct timespec *restrict t)
{
    return rw_lock(l, pthread_rwlock_tryrdlock, t);
}
int pthread_rwlock_timedwrlock(pthread_rwlock_t *restrict l, const struct timespec *restrict t)
{
    return rw_lock(l, pthread_rwlock_trywrlock, t);
}
int pthread_rwlock_rdlock(pthread_rwlock_t *l) { return rw_lock(l, pthread_rwlock_tryrdlock, 0); }
int pthread_rwlock_wrlock(pthread_rwlock_t *l) { return rw_lock(l, pthread_rwlock_trywrlock, 0); }
int pthread_rwlock_unlock(pthread_rwlock_t *l)
{
    unsigned s, next;
    do {
        s = load(&l->__state);
        if (!(s & WRITER)) return EPERM;
        next = (s & WRITER) == WRITER || (s & WRITER) == 1 ? 0 : s - 1;
    } while (!cas(&l->__state, s, next));
    if (!next && (s & WAITERS)) futex_wake(&l->__state, INT_MAX);
    return 0;
}

/* --- Barriers ------------------------------------------------------------ */
int pthread_barrierattr_init(pthread_barrierattr_t *a) { return a->__unused = 0, 0; }
int pthread_barrierattr_destroy(pthread_barrierattr_t *a) { return (void)a, 0; }
int pthread_barrier_init(pthread_barrier_t *restrict b, const pthread_barrierattr_t *restrict a,
                         unsigned count)
{
    (void)a;
    if (!count || count > INT_MAX) return EINVAL;
    *b = (pthread_barrier_t){ .__limit = count };
    return 0;
}
int pthread_barrier_destroy(pthread_barrier_t *b)
{
    unsigned n;                         /* released threads may not have left yet */
    if (load(&b->__in)) return EBUSY;
    while ((n = load(&b->__inside))) futex_wait(&b->__inside, n, 0);
    return 0;
}
int pthread_barrier_wait(pthread_barrier_t *b)
{
    lock(&b->__lock);
    __atomic_add_fetch(&b->__inside, 1, __ATOMIC_RELAXED);
    unsigned gen = b->__gen;
    int last = ++b->__in == b->__limit;
    if (last) {
        b->__in = 0;
        __atomic_store_n(&b->__gen, gen + 1, __ATOMIC_RELEASE);
    }
    unlock(&b->__lock);
    if (last) futex_wake(&b->__gen, INT_MAX);
    else while (load(&b->__gen) == gen) futex_wait(&b->__gen, gen, 0);
    if (!__atomic_sub_fetch(&b->__inside, 1, __ATOMIC_ACQ_REL)) futex_wake(&b->__inside, INT_MAX);
    return last ? PTHREAD_BARRIER_SERIAL_THREAD : 0;
}

/* --- Spin locks: with one CPU, waiting means letting the holder run ------- */
int pthread_spin_init(pthread_spinlock_t *l, int shared) { return (void)shared, l->__lock = 0, 0; }
int pthread_spin_destroy(pthread_spinlock_t *l) { return (void)l, 0; }
int pthread_spin_trylock(pthread_spinlock_t *l) { return cas(&l->__lock, 0, 1) ? 0 : EBUSY; }
int pthread_spin_lock(pthread_spinlock_t *l)
{
    while (pthread_spin_trylock(l)) sched_yield();
    return 0;
}
int pthread_spin_unlock(pthread_spinlock_t *l)
{
    __atomic_store_n(&l->__lock, 0, __ATOMIC_RELEASE);
    return 0;
}

/* --- Once ---------------------------------------------------------------- */
int pthread_once(pthread_once_t *once, void (*init)(void))
{
    enum { NEW, RUNNING, CONTENDED, DONE };
    unsigned *state = (unsigned *)&once->__state, s;
    while ((s = load(state)) != DONE) {
        if (s == NEW) {
            if (!cas(state, NEW, RUNNING)) continue;
            init();
            if (__atomic_exchange_n(state, DONE, __ATOMIC_ACQ_REL) == CONTENDED)
                futex_wake(state, INT_MAX);
            return 0;
        }
        if (s == RUNNING && !cas(state, RUNNING, CONTENDED)) continue;
        futex_wait(state, CONTENDED, 0);
    }
    return 0;
}

/* --- Semaphores ---------------------------------------------------------- */
int sem_init(sem_t *sem, int shared, unsigned value)
{
    (void)shared;
    if (value > SEM_VALUE_MAX) {
        errno = EINVAL;
        return -1;
    }
    *sem = (sem_t){ value, 0 };
    return 0;
}
int sem_destroy(sem_t *sem) { return (void)sem, 0; }
int sem_getvalue(sem_t *restrict sem, int *restrict value) { return *value = (int)load(&sem->__value), 0; }
int sem_trywait(sem_t *sem)
{
    unsigned v;
    while ((v = load(&sem->__value)))
        if (cas(&sem->__value, v, v - 1)) return 0;
    errno = EAGAIN;
    return -1;
}
int sem_timedwait(sem_t *restrict sem, const struct timespec *restrict abstime)
{
    int saved = errno;
    while (sem_trywait(sem) < 0) {
        struct timespec rel;
        int r = abstime ? -__abs_to_rel(CLOCK_REALTIME, abstime, &rel) : 0;
        if (!r) {
            __atomic_add_fetch(&sem->__waiters, 1, __ATOMIC_SEQ_CST);
            long w = futex_wait(&sem->__value, 0, abstime ? &rel : 0);
            __atomic_sub_fetch(&sem->__waiters, 1, __ATOMIC_RELAXED);
            if (w == -EINTR) r = EINTR; /* as POSIX demands of sem_wait() */
            else if (w == -ETIMEDOUT && abstime) r = ETIMEDOUT;
        }
        if (r) {
            errno = r;
            return -1;
        }
    }
    errno = saved;
    return 0;
}
int sem_wait(sem_t *sem) { return sem_timedwait(sem, 0); }
int sem_post(sem_t *sem)
{
    unsigned v;
    do {
        v = load(&sem->__value);
        if (v == SEM_VALUE_MAX) {
            errno = EOVERFLOW;
            return -1;
        }
    } while (!cas(&sem->__value, v, v + 1));
    if (__atomic_load_n(&sem->__waiters, __ATOMIC_SEQ_CST)) futex_wake(&sem->__value, 1);
    return 0;
}
