/* futex(2): sleep until a word in user memory is said to have changed.
 *
 * A word is identified by the shared object and offset behind its mapping
 * when there is one, so that processes sharing memory (shm, MAP_SHARED) meet
 * on the same key; otherwise by address space and address. */
#include "proc.h"

#include <kernel/init.h>
#include <kernel/string.h>

#define FUTEX_BUCKETS 64

struct futex_key {
    const void *space;          /* vm_object or vmspace */
    u64 offset;
};
struct futex_waiter {
    struct list_node node;
    struct futex_key key;
    bool woken;
};
static struct futex_bucket {
    list_t waiters;
    struct waitq wait;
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

static int futex_wake_key(const struct futex_key *key, unsigned count)
{
    struct futex_bucket *b = bucket_of(key);
    struct futex_waiter *w, *next;
    unsigned n = 0;
    list_for_each_safe(w, next, &b->waiters, node) {
        if (n == count) break;
        if (w->key.space != key->space || w->key.offset != key->offset) continue;
        w->woken = true;
        list_remove(&w->node);
        n++;
    }
    if (n) waitq_wake_all(&b->wait);
    return (int)MIN(n, (unsigned)INT32_MAX);
}

int futex_wake_user(vaddr_t address, unsigned count)
{
    struct futex_key key;
    int r = futex_key(address, &key);
    return r ? r : futex_wake_key(&key, count);
}

static long futex_wait(u32 __user *uaddr, u32 value, const struct timespec __user *utimeout)
{
    struct futex_waiter w = {.woken = false};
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
    else r = wait_event_timeout(&b->wait, w.woken, timeout);
    list_remove(&w.node);
    if (w.woken) return 0;              /* also when the timeout or a signal raced */
    /* A relative timeout cannot be restarted without running too long. */
    return r == -EINTR && !utimeout ? -ERESTARTSYS : r;
}

SYSCALL4(futex, u32 __user *, uaddr, int, op, u32, value, const struct timespec __user *, utimeout)
{
    switch (op) {
    case FUTEX_WAIT: return futex_wait(uaddr, value, utimeout);
    case FUTEX_WAKE: return futex_wake_user((vaddr_t)uaddr, value);
    default: return -EINVAL;
    }
}

static int futex_init(void)
{
    for (unsigned i = 0; i < FUTEX_BUCKETS; i++) {
        list_init(&buckets[i].waiters);
        waitq_init(&buckets[i].wait);
    }
    return 0;
}
INITCALL_CORE(futex_init);
