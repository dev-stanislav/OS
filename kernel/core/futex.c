/* futex(2): sleep until a word in user memory is said to have changed.
 *
 * A word is identified by the shared object and offset behind its mapping
 * when there is one, so that processes sharing memory (shm, MAP_SHARED) meet
 * on the same key; otherwise by address space and address. */
#include "proc.h"

#include <kernel/init.h>
#ifdef __x86_64__
#include <kernel/linux64.h>
#endif
#include <kernel/string.h>

#define FUTEX_BUCKETS 64

struct futex_key {
    const void *space;          /* vm_object or vmspace */
    u64 offset;
};
struct futex_waiter {
    struct list_node node;
    struct futex_key key;
    struct waitq wait;
    u32 mask;
    bool woken;
};
static struct futex_bucket {
    list_t waiters;
} buckets[FUTEX_BUCKETS];

static struct futex_bucket *bucket_of(const struct futex_key *key)
{
    uintptr_t h = (uintptr_t)key->space / 64 + (uintptr_t)(key->offset / 4);
    return &buckets[(h ^ (h >> 7)) % FUTEX_BUCKETS];
}

static int futex_key(vaddr_t address, struct futex_key *key)
{
    struct vmspace *vm = current_proc->vm;
    if (!vm || (address & 3)) return -EINVAL;
    if (!access_ok((void *)address, sizeof(u32))) return -EFAULT;
    /* An unmapped address gets a private key too: reading the word fails
     * later, and waking it wakes nobody. */
    *key = (struct futex_key){vm, address};
    mutex_lock(&vm->lock);
    struct vm_area *a;
    list_for_each(a, &vm->areas, node) {
        if (address < a->start) break;
        if (address >= a->end) continue;
        if (a->object && (a->flags & MAP_SHARED))
            *key = (struct futex_key){a->object, a->offset + (address - a->start)};
        break;
    }
    mutex_unlock(&vm->lock);
    return 0;
}

static int futex_wake_key(const struct futex_key *key, unsigned count, u32 mask)
{
    struct futex_bucket *b = bucket_of(key);
    struct futex_waiter *w, *next;
    unsigned n = 0;
    list_for_each_safe(w, next, &b->waiters, node) {
        if (n == count) break;
        if (w->key.space != key->space || w->key.offset != key->offset) continue;
        if (!(w->mask & mask)) continue;
        w->woken = true;
        waitq_wake_all(&w->wait);
        list_remove(&w->node);
        n++;
    }
    return (int)MIN(n, (unsigned)INT32_MAX);
}

int futex_wake_user(vaddr_t address, unsigned count)
{
    struct futex_key key;
    int r = futex_key(address, &key);
    return r ? r : futex_wake_key(&key, count, UINT32_MAX);
}

static long futex_wait(u32 __user *uaddr, u32 value, const struct timespec __user *utimeout,
                       int clock, u32 mask)
{
    struct futex_waiter w = {.mask = mask};
    waitq_init(&w.wait);
    u64 timeout = WAIT_FOREVER;
    u32 now;
    if (utimeout) {
        struct timespec ts;
        if (copy_from_user(&ts, utimeout, sizeof(ts))) return -EFAULT;
        if (!timespec_valid(&ts)) return -EINVAL;
        timeout = ts.tv_sec >= INT64_MAX / (s64)NSEC_PER_SEC - 1 ? WAIT_FOREVER - 1
                                                                 : (u64)timespec_to_ns(&ts);
    }
    int r = futex_key((vaddr_t)uaddr, &w.key);
    if (r) return r;
    struct futex_bucket *b = bucket_of(&w.key);
    /* Queue first, then look: a wake-up between the two is not lost. */
    list_init(&w.node);
    list_push_back(&b->waiters, &w.node);
    if (get_user(now, uaddr)) r = -EFAULT;
    else if (now != value) r = -EAGAIN;
    else {
        if (utimeout && clock >= 0) {
            u64 ns = clock == CLOCK_REALTIME ? (u64)MAX(realtime_ns(), 0) : ktime_ns();
            timeout = timeout > ns ? timeout - ns : 0;
        }
        r = wait_event_timeout(&w.wait, w.woken, timeout);
    }
    list_remove(&w.node);
    if (w.woken) return 0;              /* also when the timeout or a signal raced */
    /* A relative timeout cannot be restarted without running too long. */
    return r == -EINTR && !utimeout ? -ERESTARTSYS : r;
}

SYSCALL4(futex, u32 __user *, uaddr, int, op, u32, value, const struct timespec __user *, utimeout)
{
    switch (op) {
    case FUTEX_WAIT: return futex_wait(uaddr, value, utimeout, -1, UINT32_MAX);
    case FUTEX_WAKE: return futex_wake_user((vaddr_t)uaddr, value);
    default: return -EINVAL;
    }
}

#ifdef __x86_64__
/* A waiter sleeps on its own queue. Moving the lookup key to a new bucket
 * therefore doesn't require waking it or borrowing the original bucket. */
static long requeue(u32 __user *addr, u32 __user *dest, unsigned wake, unsigned move,
                    bool compare, u32 value)
{
    struct futex_key src, dst;
    int r = futex_key((vaddr_t)addr, &src);
    if (!r) r = futex_key((vaddr_t)dest, &dst);
    if (r) return r;
    if (src.space == dst.space && src.offset == dst.offset) return -EINVAL;
    if (compare) {
        u32 word;
        if (get_user(word, addr)) return -EFAULT;
        if (word != value) return -EAGAIN;
    }
    unsigned n = futex_wake_key(&src, wake, UINT32_MAX);
    struct futex_bucket *from = bucket_of(&src), *to = bucket_of(&dst);
    struct futex_waiter *w, *next;
    list_for_each_safe(w, next, &from->waiters, node) {
        if (!move) break;
        if (w->key.space != src.space || w->key.offset != src.offset) continue;
        w->key = dst;
        if (from != to) {
            list_remove(&w->node);
            list_push_back(&to->waiters, &w->node);
        }
        move--;
        n++;
    }
    return n;
}

long linux64_futex(u32 __user *addr, unsigned op, u32 value, uintptr_t time,
                   u32 __user *dest, u32 bits)
{
    struct futex_key key;
    const struct timespec __user *timeout = (const struct timespec *)time;
    switch (op & ~128u) { /* FUTEX_PRIVATE_FLAG */
    case FUTEX_WAIT: return futex_wait(addr, value, timeout, -1, UINT32_MAX);
    case FUTEX_WAKE: return futex_wake_user((vaddr_t)addr, value);
    case 3: case 4: return requeue(addr, dest, value, time, (op & 127) == 4, bits);
    case 9: case 9 | 256: /* WAIT_BITSET with an absolute deadline */
        if (!bits) return -EINVAL;
        return futex_wait(addr, value, timeout, op & 256 ? CLOCK_REALTIME : CLOCK_MONOTONIC, bits);
    case 10: {
        if (!bits) return -EINVAL;
        int r = futex_key((vaddr_t)addr, &key);
        return r ? r : futex_wake_key(&key, value, bits);
    }
    default: return -ENOSYS;
    }
}
#endif

static int futex_init(void)
{
    for (unsigned i = 0; i < FUTEX_BUCKETS; i++) {
        list_init(&buckets[i].waiters);
    }
    return 0;
}
INITCALL_CORE(futex_init);
