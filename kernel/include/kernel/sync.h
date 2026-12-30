/* Synchronisation.
 *
 * Concurrency model (see docs/ARCHITECTURE.md): one CPU, and the kernel is
 * NOT preemptible - a thread running kernel code keeps the CPU until it
 * blocks, calls schedule()/cond_resched(), or returns to user mode.  So:
 *   - data shared only between threads needs a mutex only if it must stay
 *     consistent ACROSS a blocking call;
 *   - data shared with interrupt handlers needs a spinlock (irq-safe).
 * Write code as if SMP will come: take the right lock anyway. */
#pragma once

#include <arch/cpu.h>
#include <kernel/list.h>
#include <kernel/types.h>

struct thread;

/* --- Spinlocks: disable interrupts while held; never block inside. ------ */
struct spinlock {
    volatile u32 locked;
};
#define SPINLOCK_INIT {0}

void spinlock_deadlock(struct spinlock *lock) __noreturn;
static inline irqflags_t spin_lock(struct spinlock *lock)
{
    irqflags_t flags = irq_save();
    if (unlikely(lock->locked)) spinlock_deadlock(lock);
    lock->locked = 1;
    return flags;
}
static inline void spin_unlock(struct spinlock *lock, irqflags_t flags)
{
    lock->locked = 0;
    irq_restore(flags);
}

/* --- Wait queues -------------------------------------------------------- */
struct waitq {
    list_t waiters;
};
struct wait_entry {
    struct list_node node;
    struct thread *thread;
    /* A persistent poll subscription. IRQ-safe, cannot sleep or unlink. */
    void (*notify)(struct wait_entry *);
};
#define WAITQ_INIT(name) { LIST_INIT((name).waiters) }
static inline void waitq_init(struct waitq *q) { list_init(&q->waiters); }

/* Wake sleepers; callable from interrupt context.  Woken threads re-check
 * their condition, so spurious wake-ups are always allowed. */
void waitq_wake_one(struct waitq *q);
void waitq_wake_all(struct waitq *q);

#define WAIT_FOREVER UINT64_MAX

/* Building blocks used by the macros below. */
void wait_entry_init(struct wait_entry *entry);
void wait_prepare(struct waitq *q, struct wait_entry *entry, bool interruptible);
void wait_finish(struct wait_entry *entry);
u64 wait_deadline(u64 timeout_ns);
bool wait_signalled(void);              /* current thread has a signal */
bool wait_expired(u64 deadline);
void schedule_until(u64 deadline);      /* returns early when woken */

/* Evaluate to 0, -EINTR or -ETIMEDOUT.  `cond` may be evaluated often. */
#define __wait_event(q, cond, timeout_ns, intr)                                \
    ({                                                                         \
        int __ret = 0;                                                         \
        struct wait_entry __w;                                                 \
        u64 __deadline = wait_deadline(timeout_ns);                            \
        wait_entry_init(&__w);                                                 \
        for (;;) {                                                             \
            wait_prepare((q), &__w, (intr));                                   \
            if (cond) break;                                                   \
            if ((intr) && wait_signalled()) { __ret = -EINTR; break; }         \
            if (wait_expired(__deadline)) { __ret = -ETIMEDOUT; break; }       \
            schedule_until(__deadline);                                        \
        }                                                                      \
        wait_finish(&__w);                                                     \
        __ret;                                                                 \
    })
#define wait_event(q, cond) ((void)__wait_event(q, cond, WAIT_FOREVER, false))
#define wait_event_interruptible(q, cond) __wait_event(q, cond, WAIT_FOREVER, true)
#define wait_event_timeout(q, cond, ns) __wait_event(q, cond, ns, true)
/* For device waits that must not be cut short by signals. */
#define wait_event_timeout_nointr(q, cond, ns) __wait_event(q, cond, ns, false)

/* --- Mutex: sleeping lock, thread context only, not recursive. ---------- */
struct mutex {
    struct thread *owner;
    struct waitq wait;
};
#define MUTEX_INIT(name) { NULL, WAITQ_INIT((name).wait) }
static inline void mutex_init(struct mutex *m) { m->owner = NULL; waitq_init(&m->wait); }
void mutex_lock(struct mutex *m);
bool mutex_trylock(struct mutex *m);
void mutex_unlock(struct mutex *m);
bool mutex_held(const struct mutex *m); /* by the current thread */

/* --- Deferred work: fn(work) runs soon in the "kworker" kernel thread.
 * Safe to queue from interrupt context; queueing twice runs it once. ----- */
struct work {
    struct list_node node;
    void (*fn)(struct work *work);
};
static inline void work_init(struct work *w, void (*fn)(struct work *))
{
    list_init(&w->node);
    w->fn = fn;
}
void work_queue(struct work *work);
void work_flush(void);                  /* wait until all queued work ran */
