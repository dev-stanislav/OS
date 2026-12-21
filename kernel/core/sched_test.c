/* Threads, sleeping, wait queues, mutexes, work, scheduling classes. */
#include <arch/cpu.h>
#include <kernel/arch.h>
#include <kernel/irq.h>
#include <kernel/ktest.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/string.h>

static volatile int flag;
static void set_flag(void *arg) { flag = (int)(uintptr_t)arg; }

KTEST(sched_kthread_runs_and_is_reaped)
{
    struct sched_stats before, after;
    sched_get_stats(&before);
    flag = 0;
    struct thread *t = kthread_create("ktest-flag", set_flag, (void *)42);
    KEXPECT(!IS_ERR(t));
    int tid = t->tid;
    KEXPECT(tid != current->tid && thread_find(tid) == t);
    KEXPECT(t->proc == &kernel_process);
    for (int i = 0; i < 100 && thread_find(tid); i++) msleep(4);
    KEXPECT_EQ(flag, 42);
    KEXPECT(thread_find(tid) == NULL);
    work_flush();                               /* the reaper freed its stack */
    sched_get_stats(&after);
    KEXPECT_EQ(after.threads, before.threads);
    KEXPECT(after.switches > before.switches);
}

KTEST(sched_sleep_accuracy)
{
    static const u32 ms[] = {1, 10, 37, 100};
    for (unsigned i = 0; i < ARRAY_SIZE(ms); i++) {
        u64 start = ktime_ns();
        msleep(ms[i]);
        u64 elapsed = ktime_ns() - start;
        KEXPECT(elapsed >= ms[i] * NSEC_PER_MSEC);
        /* At most one tick late, plus slack for a busy host. */
        KEXPECT(elapsed < (ms[i] + 4 + 40) * NSEC_PER_MSEC);
    }
    u64 start = ktime_ns();
    thread_sleep_ns(0);
    KEXPECT(ktime_ns() - start < 20 * NSEC_PER_MSEC);
    KEXPECT_EQ(current->state, THREAD_RUNNING);
}

KTEST(sched_sleep_interruptible)
{
    KEXPECT_EQ(thread_sleep_interruptible(5 * NSEC_PER_MSEC), 0);
    current->sig_pending = 1ull << (SIGUSR1 - 1);
    u64 start = ktime_ns();
    KEXPECT_EQ(thread_sleep_interruptible(NSEC_PER_SEC), -EINTR);
    KEXPECT(ktime_ns() - start < 100 * NSEC_PER_MSEC);
    current->sig_pending = 0;
}

/* --- Wait queues ------------------------------------------------------------- */
static struct waitq test_queue = WAITQ_INIT(test_queue);
static volatile int tokens, woken, finished;

static void token_waiter(void *arg)
{
    (void)arg;
    wait_event(&test_queue, tokens > 0);
    tokens--;
    woken++;
    finished++;
}

KTEST(waitq_wake_one_and_all)
{
    tokens = woken = finished = 0;
    for (int i = 0; i < 3; i++) KEXPECT(!IS_ERR(kthread_create("ktest-wait", token_waiter, NULL)));
    msleep(10);
    KEXPECT_EQ(woken, 0);
    /* One token: exactly one waiter gets through. */
    tokens = 1;
    waitq_wake_one(&test_queue);
    msleep(10);
    KEXPECT_EQ(woken, 1);
    /* A wake-up without a token: everybody goes back to sleep. */
    waitq_wake_all(&test_queue);
    msleep(10);
    KEXPECT_EQ(woken, 1);
    /* Two wake_one calls in a row must reach two different sleepers. */
    tokens = 2;
    waitq_wake_one(&test_queue);
    waitq_wake_one(&test_queue);
    for (int i = 0; i < 50 && finished < 3; i++) msleep(4);
    KEXPECT_EQ(woken, 3);
    KEXPECT_EQ(tokens, 0);
    KEXPECT(list_empty(&test_queue.waiters));
}

KTEST(waitq_timeout_and_signal)
{
    struct waitq q = WAITQ_INIT(q);
    u64 start = ktime_ns();
    KEXPECT_EQ(wait_event_timeout(&q, false, 20 * NSEC_PER_MSEC), -ETIMEDOUT);
    u64 elapsed = ktime_ns() - start;
    KEXPECT(elapsed >= 20 * NSEC_PER_MSEC && elapsed < 100 * NSEC_PER_MSEC);
    KEXPECT_EQ(wait_event_timeout(&q, true, 20 * NSEC_PER_MSEC), 0);
    KEXPECT_EQ(wait_event_timeout(&q, true, 0), 0);
    KEXPECT_EQ(wait_event_timeout(&q, false, 0), -ETIMEDOUT);

    current->sig_pending = 1ull << (SIGUSR1 - 1);
    KEXPECT_EQ(wait_event_interruptible(&q, false), -EINTR);
    /* Uninterruptible waits ignore the signal and run into the timeout. */
    KEXPECT_EQ(wait_event_timeout_nointr(&q, false, 8 * NSEC_PER_MSEC), -ETIMEDOUT);
    current->sig_pending = 0;
    KEXPECT(list_empty(&q.waiters));
    KEXPECT_EQ(current->state, THREAD_RUNNING);
}

static struct waitq irq_queue = WAITQ_INIT(irq_queue);
static volatile bool irq_fired, irq_context;
static void wake_from_timer(struct ktimer *timer)
{
    (void)timer;
    irq_context = in_interrupt() && !irqs_enabled();
    irq_fired = true;
    waitq_wake_all(&irq_queue);
}

KTEST(waitq_wake_from_interrupt)
{
    struct ktimer timer;
    ktimer_init(&timer, wake_from_timer);
    irq_fired = irq_context = false;
    u64 start = ktime_ns();
    ktimer_start(&timer, start + 12 * NSEC_PER_MSEC);
    KEXPECT_EQ(wait_event_timeout(&irq_queue, irq_fired, NSEC_PER_SEC), 0);
    u64 elapsed = ktime_ns() - start;
    KEXPECT(irq_context);
    KEXPECT(elapsed >= 12 * NSEC_PER_MSEC && elapsed < 100 * NSEC_PER_MSEC);
    KEXPECT(!ktimer_cancel(&timer));
}

/* --- Mutex ------------------------------------------------------------------------ */
static struct mutex test_mutex = MUTEX_INIT(test_mutex);
static volatile int order[4], order_n;

static void mutex_contender(void *arg)
{
    mutex_lock(&test_mutex);
    order[order_n++] = (int)(uintptr_t)arg;
    msleep(5);                                  /* hold it across a sleep */
    mutex_unlock(&test_mutex);
    finished++;
}

KTEST(mutex_exclusion)
{
    order_n = finished = 0;
    KEXPECT(!mutex_held(&test_mutex));
    mutex_lock(&test_mutex);
    KEXPECT(mutex_held(&test_mutex));
    KEXPECT(!mutex_trylock(&test_mutex));
    for (uintptr_t i = 1; i <= 3; i++)
        KEXPECT(!IS_ERR(kthread_create("ktest-mutex", mutex_contender, (void *)i)));
    msleep(20);
    KEXPECT_EQ(order_n, 0);                     /* all three are blocked */
    mutex_unlock(&test_mutex);
    for (int i = 0; i < 100 && finished < 3; i++) msleep(4);
    KEXPECT_EQ(finished, 3);
    KEXPECT_EQ(order_n, 3);
    KEXPECT_EQ(order[0] + order[1] + order[2], 6);
    KEXPECT(test_mutex.owner == NULL);
    KEXPECT(mutex_trylock(&test_mutex));
    mutex_unlock(&test_mutex);
}

/* --- Deferred work ------------------------------------------------------------------ */
static volatile int work_runs;
static volatile bool work_in_worker;
static void count_work(struct work *w)
{
    (void)w;
    work_runs++;
    work_in_worker = !in_interrupt() && !strcmp(current->name, "kworker");
}
static void queue_from_timer(struct ktimer *timer)
{
    static struct work irq_work;
    (void)timer;
    work_init(&irq_work, count_work);
    work_queue(&irq_work);
}

KTEST(work_queue_runs_once)
{
    static struct work w;
    struct ktimer timer;
    work_runs = 0;
    work_init(&w, count_work);
    work_queue(&w);
    work_queue(&w);                             /* still pending: one run */
    work_flush();
    KEXPECT_EQ(work_runs, 1);
    KEXPECT(work_in_worker);
    work_queue(&w);
    work_flush();
    KEXPECT_EQ(work_runs, 2);
    /* Queueing from interrupt context. */
    ktimer_init(&timer, queue_from_timer);
    ktimer_start(&timer, ktime_ns() + 5 * NSEC_PER_MSEC);
    msleep(20);
    work_flush();
    KEXPECT_EQ(work_runs, 3);
}

/* --- Scheduling policy --------------------------------------------------------------- */
struct spinner {
    volatile u64 loops;
    volatile bool stop, done;
    u64 run_ns;
};
static void spin(void *arg)
{
    struct spinner *s = arg;
    u64 end = s->run_ns ? ktime_ns() + s->run_ns : UINT64_MAX;
    while (!s->stop && ktime_ns() < end) {
        s->loops++;
        cond_resched();
    }
    s->done = true;
}
static bool wait_done(struct spinner *s)
{
    for (int i = 0; i < 500 && !s->done; i++) msleep(4);
    return s->done;
}

KTEST(sched_fairness_follows_nice)
{
    static struct spinner a, b, c;
    a = b = c = (struct spinner){.run_ns = 5 * NSEC_PER_SEC};      /* stopped earlier */
    struct thread *ta = kthread_create("ktest-nice0", spin, &a);
    struct thread *tb = kthread_create("ktest-nice0b", spin, &b);
    struct thread *tc = kthread_create("ktest-nice5", spin, &c);
    KEXPECT(!IS_ERR(ta) && !IS_ERR(tb) && !IS_ERR(tc));
    thread_set_priority(tc, SCHED_CLASS_NORMAL, 5);
    KEXPECT_EQ(tc->nice, 5);
    msleep(300);                                /* sample while all three compete */
    /* CPU time as the scheduler saw it; the number of loops would depend on what
     * else a virtual machine's host is doing. */
    u64 ra = ta->system_ns, rb = tb->system_ns, rc = tc->system_ns;
    a.stop = b.stop = c.stop = true;
    KEXPECT(wait_done(&a) && wait_done(&b) && wait_done(&c));
    KEXPECT(a.loops > 0 && b.loops > 0 && c.loops > 0);
    /* Equal weights: equal shares.  Nice 5 has weight 335 against 1024. */
    KEXPECT(ra * 10 > rb * 7 && rb * 10 > ra * 7);
    KEXPECT(ra > rc * 2 && ra < rc * 5);
}

/* Runs in the RT class: watches whether a NORMAL thread gets any CPU while
 * this one is busy (cond_resched() gives everybody the chance to cheat). */
static struct spinner *rt_watched;
static volatile u64 rt_seen_before, rt_seen_after;
static volatile bool rt_done;
static void rt_probe(void *arg)
{
    (void)arg;
    rt_seen_before = rt_watched->loops;
    u64 end = ktime_ns() + 30 * NSEC_PER_MSEC;
    while (ktime_ns() < end) cond_resched();
    rt_seen_after = rt_watched->loops;
    rt_done = true;
}

KTEST(sched_classes_are_strict)
{
    static struct spinner normal, idle;
    normal = (struct spinner){.run_ns = 120 * NSEC_PER_MSEC};
    idle = (struct spinner){0};
    struct thread *ti = kthread_create("ktest-idle", spin, &idle);
    KEXPECT(!IS_ERR(ti));
    thread_set_priority(ti, SCHED_CLASS_IDLE, 0);
    struct thread *tn = kthread_create("ktest-normal", spin, &normal);
    KEXPECT(!IS_ERR(tn));
    msleep(20);
    /* A NORMAL thread wants the CPU: the IDLE class gets nothing. */
    KEXPECT(normal.loops > 0);
    KEXPECT_EQ(idle.loops, 0);

    /* An RT thread shuts out NORMAL threads (this one included) until it
     * sleeps or ends. */
    rt_watched = &normal;
    rt_done = false;
    struct thread *tr = kthread_create("ktest-rt", rt_probe, NULL);
    KEXPECT(!IS_ERR(tr));
    thread_set_priority(tr, SCHED_CLASS_RT, 0);
    u64 start = ktime_ns();
    msleep(4);
    KEXPECT(rt_done);
    KEXPECT(ktime_ns() - start >= 30 * NSEC_PER_MSEC);
    KEXPECT(rt_seen_before > 0);
    KEXPECT_EQ(rt_seen_after, rt_seen_before);
    KEXPECT(!normal.done);
    KEXPECT_EQ(idle.loops, 0);                  /* still starved by `normal` */
    KEXPECT(wait_done(&normal));
    KEXPECT(normal.loops > rt_seen_after);

    /* With everything else asleep the IDLE class runs. */
    msleep(20);
    KEXPECT(idle.loops > 0);
    idle.stop = true;
    KEXPECT(wait_done(&idle));
}

KTEST(sched_priority_limits)
{
    static struct spinner s;
    s = (struct spinner){0};
    struct thread *t = kthread_create("ktest-prio", spin, &s);
    KEXPECT(!IS_ERR(t));
    thread_set_priority(t, SCHED_CLASS_NORMAL, 100);
    KEXPECT_EQ(t->nice, PRIO_MAX);
    thread_set_priority(t, SCHED_CLASS_NORMAL, -100);
    KEXPECT_EQ(t->nice, PRIO_MIN);
    s.stop = true;
    KEXPECT(wait_done(&s));
}
