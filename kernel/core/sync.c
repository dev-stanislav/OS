/* Wait queues, sleeping, mutexes and deferred work. */
#define LOG_CHANNEL "sched"
#include <arch/cpu.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/process.h>
#include <kernel/sync.h>

/* Until the process subsystem is linked in: plain pending-and-unblocked. */
__weak bool signal_pending(struct thread *t) { return (t->sig_pending & ~t->sig_mask) != 0; }

/* --- Wait queues --------------------------------------------------------------- */
static bool asleep(const struct thread *t)
{
    return t->state == THREAD_SLEEPING || t->state == THREAD_BLOCKED;
}

void waitq_wake_one(struct waitq *q)
{
    irqflags_t flags = irq_save();
    struct wait_entry *w;
    /* Entries stay queued until their thread runs again, so skip threads
     * that an earlier wake-up already claimed. */
    bool claimed = false;
    list_for_each(w, &q->waiters, node) {
        if (w->notify) w->notify(w);
        else if (!claimed && asleep(w->thread)) {
            thread_wake(w->thread);
            claimed = true;
        }
    }
    irq_restore(flags);
}

void waitq_wake_all(struct waitq *q)
{
    irqflags_t flags = irq_save();
    struct wait_entry *w;
    list_for_each(w, &q->waiters, node) {
        if (w->notify) w->notify(w);
        else thread_wake(w->thread);
    }
    irq_restore(flags);
}

void wait_entry_init(struct wait_entry *entry)
{
    list_init(&entry->node);
    entry->thread = current;
    entry->notify = NULL;
}

void wait_prepare(struct waitq *q, struct wait_entry *entry, bool interruptible)
{
    if (in_interrupt()) panic("waiting in interrupt context");
    irqflags_t flags = irq_save();
    if (!list_linked(&entry->node)) list_push_back(&q->waiters, &entry->node);
    current->state = interruptible ? THREAD_SLEEPING : THREAD_BLOCKED;
    irq_restore(flags);
}

void wait_finish(struct wait_entry *entry)
{
    irqflags_t flags = irq_save();
    list_remove(&entry->node);
    current->state = THREAD_RUNNING;
    irq_restore(flags);
}

u64 wait_deadline(u64 timeout_ns)
{
    u64 now = ktime_ns();
    return timeout_ns >= UINT64_MAX - now ? WAIT_FOREVER : now + timeout_ns;
}
bool wait_signalled(void) { return signal_pending(current); }
bool wait_expired(u64 deadline) { return deadline != WAIT_FOREVER && ktime_ns() >= deadline; }

/* The caller has set its state; a wake-up or the timer since then turned it
 * back to RUNNING, and schedule() then merely yields. */
void schedule_until(u64 deadline)
{
    if (deadline != WAIT_FOREVER) ktimer_start(&current->sleep_timer, deadline);
    schedule();
    if (deadline != WAIT_FOREVER) ktimer_cancel(&current->sleep_timer);
}

static int sleep_until(u64 deadline, bool interruptible)
{
    int result = 0;
    for (;;) {
        irqflags_t flags = irq_save();
        current->state = interruptible ? THREAD_SLEEPING : THREAD_BLOCKED;
        irq_restore(flags);
        if (wait_expired(deadline)) break;
        if (interruptible && wait_signalled()) {
            result = -EINTR;
            break;
        }
        schedule_until(deadline);
    }
    current->state = THREAD_RUNNING;
    return result;
}
void thread_sleep_ns(u64 ns) { sleep_until(wait_deadline(ns), false); }
int thread_sleep_interruptible(u64 ns) { return sleep_until(wait_deadline(ns), true); }

/* --- Mutex ----------------------------------------------------------------------- */
void mutex_lock(struct mutex *m)
{
    if (m->owner == current) panic("mutex %p locked twice by thread \"%s\"", (void *)m,
                                   current->name);
    wait_event(&m->wait, m->owner == NULL);
    m->owner = current;
}

bool mutex_trylock(struct mutex *m)
{
    if (m->owner) return false;
    m->owner = current;
    return true;
}

void mutex_unlock(struct mutex *m)
{
    if (m->owner != current)
        panic("mutex %p unlocked by thread \"%s\", which does not hold it", (void *)m,
              current->name);
    m->owner = NULL;
    waitq_wake_one(&m->wait);
}

bool mutex_held(const struct mutex *m) { return m->owner == current; }

/* --- Deferred work ------------------------------------------------------------------ */
static list_t work_list = LIST_INIT(work_list);
static struct waitq work_wait = WAITQ_INIT(work_wait), work_done = WAITQ_INIT(work_done);
static struct thread *worker_thread;
static bool worker_busy;

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        wait_event(&work_wait, !list_empty(&work_list));
        irqflags_t flags = irq_save();
        struct list_node *node = list_pop_front(&work_list);
        worker_busy = node != NULL;
        irq_restore(flags);
        if (!node) continue;
        struct work *w = list_entry(node, struct work, node);
        w->fn(w);
        worker_busy = false;
        waitq_wake_all(&work_done);
        cond_resched();
    }
}

void work_queue(struct work *work)
{
    irqflags_t flags = irq_save();
    if (!list_linked(&work->node)) list_push_back(&work_list, &work->node);
    irq_restore(flags);
    waitq_wake_one(&work_wait);
}

void work_flush(void)
{
    if (current == worker_thread) panic("work_flush() from the worker itself");
    wait_event(&work_done, list_empty(&work_list) && !worker_busy);
}

void work_init_late(void)
{
    worker_thread = kthread_create("kworker", worker, NULL);
    if (IS_ERR(worker_thread)) panic("cannot start the kworker thread");
}
