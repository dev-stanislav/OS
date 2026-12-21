/* Threads and the scheduler.
 *
 * One CPU.  A thread in kernel mode keeps it until it blocks or yields; the
 * tick only sets need_resched, which is honoured on the way back to user
 * mode, in cond_resched() and in the idle loop.
 *
 * Classes: RT (round robin) before NORMAL before IDLE.  NORMAL threads are
 * ordered by virtual runtime: real runtime scaled by the nice weight, so a
 * thread with twice the weight gets twice the CPU. */
#define LOG_CHANNEL "sched"
#include <arch/x86.h>
#include <kernel/arch.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/process.h>
#include <kernel/string.h>

#define KTHREAD_TID_BASE 0x40000000     /* kernel threads; users count from 1 */
#define RT_SLICE_NS (20 * NSEC_PER_MSEC)
#define WAKEUP_BONUS_NS (2 * NSEC_PER_MSEC)

/* Linux's table: each nice step changes the CPU share by about 10%. */
static const u32 nice_weight[40] = {
    88761, 71755, 56483, 46273, 36291, 29154, 23254, 18705, 14949, 11916,
    9548, 7620, 6100, 4904, 3906, 3121, 2501, 1991, 1586, 1277,
    1024, 820, 655, 526, 423, 335, 272, 215, 172, 137,
    110, 87, 70, 56, 45, 36, 29, 23, 18, 15};

extern char boot_stack[];

__weak struct process kernel_process = {.name = "kernel", .umask = 022};
__weak struct process *init_process;

/* The boot code runs as this thread from the first instruction; once the
 * scheduler is up it is the idle thread. */
static struct thread idle_thread = {.name = "idle", .proc = &kernel_process,
                                    .state = THREAD_RUNNING, .sclass = SCHED_CLASS_IDLE,
                                    .nice = 19};
struct thread *current = &idle_thread;
list_t all_threads = LIST_INIT(all_threads);

static list_t queues[3] = {LIST_INIT(queues[0]), LIST_INIT(queues[1]), LIST_INIT(queues[2])};
static u32 nr_runnable;
static u64 min_vruntime;
static u64 stamp;                       /* last accounting boundary */
static u64 total_user_ns, total_system_ns, total_irq_ns, total_switches;
static int next_tid = 1, next_ktid = KTHREAD_TID_BASE;

static struct thread *switched_from;
static list_t dead_threads = LIST_INIT(dead_threads);
static struct work reap_work;

/* --- Run queues ------------------------------------------------------------- */
static void enqueue(struct thread *t)
{
    list_t *queue = &queues[t->sclass];
    struct thread *pos;
    if (t->sclass == SCHED_CLASS_NORMAL) {
        list_for_each(pos, queue, run_node)
            if (pos->vruntime > t->vruntime) break;
        list_insert_before(&pos->run_node, &t->run_node);
    } else {
        list_push_back(queue, &t->run_node);
    }
    nr_runnable++;
}

static struct thread *pick_next(void)
{
    for (unsigned c = 0; c < ARRAY_SIZE(queues); c++) {
        if (list_empty(&queues[c])) continue;
        nr_runnable--;
        return list_entry(list_pop_front(&queues[c]), struct thread, run_node);
    }
    return &idle_thread;
}

/* Is somebody waiting who should run instead of `t`? */
static bool better_waiting(const struct thread *t, u64 ran_ns)
{
    if (t == &idle_thread) return nr_runnable > 0;
    for (unsigned c = 0; c < (unsigned)t->sclass; c++)
        if (!list_empty(&queues[c])) return true;
    const list_t *queue = &queues[t->sclass];
    if (list_empty(queue)) return false;
    if (t->sclass != SCHED_CLASS_NORMAL) return ran_ns >= RT_SLICE_NS;
    return list_first(queue, struct thread, run_node)->vruntime < t->vruntime;
}

/* Charge the time since the last boundary to `t`. */
static void charge(struct thread *t, u64 now)
{
    u64 delta = now - t->exec_start;
    t->exec_start = now;
    if (t->sclass == SCHED_CLASS_NORMAL) {
        t->vruntime += delta * 1024 / nice_weight[t->nice + 20];
        u64 least = t->vruntime;
        if (!list_empty(&queues[SCHED_CLASS_NORMAL]))
            least = MIN(least, list_first(&queues[SCHED_CLASS_NORMAL], struct thread,
                                          run_node)->vruntime);
        if (least > min_vruntime) min_vruntime = least;
    }
}

static void account_system(struct thread *t, u64 now)
{
    t->system_ns += now - stamp;
    if (t != &idle_thread) total_system_ns += now - stamp;
    stamp = now;
}
void sched_enter_kernel(void)
{
    u64 now = ktime_ns();
    current->user_ns += now - stamp;
    total_user_ns += now - stamp;
    stamp = now;
}
void sched_leave_kernel(void) { account_system(current, ktime_ns()); }
void sched_irq_time(u64 ns) { total_irq_ns += ns; }

/* --- Switching ---------------------------------------------------------------- */
static void reap(struct work *work)
{
    (void)work;
    for (;;) {
        irqflags_t flags = irq_save();
        struct list_node *node = list_pop_front(&dead_threads);
        if (node) list_remove(&list_entry(node, struct thread, run_node)->all_node);
        irq_restore(flags);
        if (!node) return;
        struct thread *t = list_entry(node, struct thread, run_node);
        kstack_free((void *)t->kstack);
        kfree(t->arch.fpu);
        kfree(t);
    }
}

/* First thing after every switch, on the new thread's stack: the previous
 * thread is off its stack now, so a dead one can be handed to the reaper. */
static void finish_switch(void)
{
    struct thread *prev = switched_from;
    switched_from = NULL;
    if (prev && prev->state == THREAD_DEAD) {
        list_push_back(&dead_threads, &prev->run_node);
        work_queue(&reap_work);
    }
}

void schedule(void)
{
    irqflags_t flags = irq_save();
    struct thread *prev = current;
    if (in_interrupt()) panic("schedule() in interrupt context");
    u64 now = ktime_ns();
    charge(prev, now);
    account_system(prev, now);
    bool preempted = prev->need_resched;
    prev->need_resched = false;

    if (prev->state == THREAD_RUNNING) {
        prev->state = THREAD_RUNNABLE;
        if (prev != &idle_thread) {
            /* A voluntary yield steps behind the next thread in line;
             * otherwise the least-runtime thread would be picked again. */
            list_t *queue = &queues[SCHED_CLASS_NORMAL];
            if (!preempted && prev->sclass == SCHED_CLASS_NORMAL && !list_empty(queue)) {
                u64 first = list_first(queue, struct thread, run_node)->vruntime;
                if (prev->vruntime <= first) prev->vruntime = first + 1;
            }
            enqueue(prev);
        }
    }
    struct thread *next = pick_next();
    next->state = THREAD_RUNNING;
    if (next != prev) {
        next->exec_start = now;
        next->switches++;
        total_switches++;
        if (prev->arch.fpu) fpu_save(prev->arch.fpu);
        current = next;
        trap_set_kernel_stack(next->kstack + next->kstack_size);
        arch_vmspace_load(next->proc->vm ? &next->proc->vm->arch : NULL);
        if (next->arch.fpu) {
            fpu_restore(next->arch.fpu);
            arch_set_tls_base(next->arch.tls_base);
        }
        switched_from = prev;
        arch_switch(&prev->arch, &next->arch);
        finish_switch();
    }
    irq_restore(flags);
}

void cond_resched(void)
{
    if (current->need_resched && !in_interrupt() && irqs_enabled()) schedule();
}

void sched_tick(u64 now)
{
    struct thread *t = current;
    u64 ran = now - t->exec_start;
    if (t->sclass == SCHED_CLASS_NORMAL) {
        charge(t, now);
        ran = 0;
    }
    if (better_waiting(t, ran)) t->need_resched = true;
}

void thread_wake(struct thread *t)
{
    irqflags_t flags = irq_save();
    if (t == current) {
        /* Still on the CPU, about to sleep: cancel that. */
        if (t->state != THREAD_DEAD) t->state = THREAD_RUNNING;
    } else if (t->state != THREAD_RUNNABLE && t->state != THREAD_RUNNING &&
               t->state != THREAD_DEAD) {
        /* A long sleeper must not monopolise the CPU to catch up. */
        u64 floor = min_vruntime > WAKEUP_BONUS_NS ? min_vruntime - WAKEUP_BONUS_NS : 0;
        if (t->vruntime < floor) t->vruntime = floor;
        t->state = THREAD_RUNNABLE;
        enqueue(t);
        struct thread *cur = current;
        if (cur == &idle_thread || t->sclass < cur->sclass ||
            (t->sclass == cur->sclass && t->sclass == SCHED_CLASS_NORMAL &&
             t->vruntime + WAKEUP_BONUS_NS < cur->vruntime))
            cur->need_resched = true;
    }
    irq_restore(flags);
}

void thread_set_priority(struct thread *t, enum sched_class sclass, int nice)
{
    irqflags_t flags = irq_save();
    bool queued = t != current && t->state == THREAD_RUNNABLE && t != &idle_thread;
    if (queued) {
        list_remove(&t->run_node);
        nr_runnable--;
    }
    t->sclass = sclass;
    t->nice = (s8)CLAMP(nice, PRIO_MIN, PRIO_MAX);
    if (queued) enqueue(t);
    irq_restore(flags);
}

/* --- Creation and exit ----------------------------------------------------------- */
static void sleep_expired(struct ktimer *timer)
{
    struct thread *t = container_of(timer, struct thread, sleep_timer);
    t->timed_out = true;
    thread_wake(t);
}

void thread_bootstrap(void (*fn)(void *), void *arg)
{
    finish_switch();
    irq_enable();
    fn(arg);
    thread_exit(0);
}

struct thread *thread_create(struct process *proc, const char *name, void (*fn)(void *),
                             void *arg)
{
    struct thread *t = kzalloc(sizeof(*t));
    void *stack = t ? kstack_alloc(KSTACK_SIZE) : NULL;
    if (!stack) {
        kfree(t);
        return ERR_PTR(-ENOMEM);
    }
    strlcpy(t->name, name, sizeof(t->name));
    t->proc = proc;
    t->state = THREAD_NEW;
    t->sclass = SCHED_CLASS_NORMAL;
    t->kstack = (vaddr_t)stack;
    t->kstack_size = KSTACK_SIZE;
    list_init(&t->run_node);
    ktimer_init(&t->sleep_timer, sleep_expired);

    /* What arch_switch() pops: callee-saved registers, then the address
     * of arch_thread_entry, which calls thread_bootstrap(fn, arg). */
    uintptr_t *sp = (uintptr_t *)(t->kstack + KSTACK_SIZE);
#ifdef __x86_64__
    *--sp = (uintptr_t)arch_thread_entry;
    *--sp = 0;                          /* rbp */
    *--sp = (uintptr_t)fn;              /* rbx */
    *--sp = (uintptr_t)arg;             /* r12 */
    *--sp = 0, *--sp = 0, *--sp = 0;    /* r13, r14, r15 */
#else
    *--sp = (uintptr_t)arch_thread_entry;
    *--sp = 0;                          /* ebp */
    *--sp = (uintptr_t)fn;              /* ebx */
    *--sp = (uintptr_t)arg;             /* esi */
    *--sp = 0;                          /* edi */
#endif
    t->arch.sp = (uintptr_t)sp;

    irqflags_t flags = irq_save();
    t->tid = proc == &kernel_process ? next_ktid++ : next_tid++;
    t->vruntime = min_vruntime;
    list_push_back(&all_threads, &t->all_node);
    list_push_back(&proc->threads, &t->proc_node);
    proc->nthreads++;
    irq_restore(flags);
    return t;
}

struct thread *kthread_create(const char *name, void (*fn)(void *), void *arg)
{
    struct thread *t = thread_create(&kernel_process, name, fn, arg);
    if (!IS_ERR(t)) thread_wake(t);
    return t;
}

void thread_exit(int code)
{
    struct thread *t = current;
    if (t == &idle_thread) panic("the idle thread exits");
    irq_disable();
    ktimer_cancel(&t->sleep_timer);
    t->exit_code = code;
    list_remove(&t->proc_node);
    t->proc->nthreads--;
    t->state = THREAD_DEAD;
    schedule();
    panic("a dead thread was scheduled");
}

struct thread *thread_find(int tid)
{
    struct thread *t;
    list_for_each(t, &all_threads, all_node)
        if (t->tid == tid && t->state != THREAD_DEAD) return t;
    return NULL;
}

/* --- Start-up, idle, statistics ---------------------------------------------------- */
void sched_init(void)
{
    struct thread *idle = &idle_thread;
    /* A strong kernel_process from the process subsystem may not have
     * initialised its lists statically. */
    if (!kernel_process.threads.next) list_init(&kernel_process.threads);
    if (!kernel_process.children.next) list_init(&kernel_process.children);
    if (!kernel_process.child_wait.waiters.next) waitq_init(&kernel_process.child_wait);
    idle->kstack = (vaddr_t)boot_stack;
    idle->kstack_size = KSTACK_SIZE;
    idle->tid = 0;
    list_init(&idle->run_node);
    ktimer_init(&idle->sleep_timer, sleep_expired);
    list_push_back(&all_threads, &idle->all_node);
    list_push_back(&kernel_process.threads, &idle->proc_node);
    kernel_process.nthreads++;
    work_init(&reap_work, reap);
}

void sched_idle_loop(void)
{
    for (;;) {
        irq_disable();
        if (current->need_resched || nr_runnable) {
            irq_enable();
            schedule();
        } else {
            cpu_idle();                 /* enables interrupts and halts */
        }
    }
}

void sched_get_stats(struct sched_stats *out)
{
    irqflags_t flags = irq_save();
    u32 threads = 0;
    struct thread *t;
    list_for_each(t, &all_threads, all_node) threads += t->state != THREAD_DEAD;
    *out = (struct sched_stats){
        .user_ns = total_user_ns, .system_ns = total_system_ns,
        .idle_ns = idle_thread.system_ns, .irq_ns = total_irq_ns, .switches = total_switches,
        .runnable = nr_runnable + (current != &idle_thread), .threads = threads};
    irq_restore(flags);
}
