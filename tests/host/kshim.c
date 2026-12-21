/* Kernel primitives for native unit tests.  See kshim.h. */
#define LOG_CHANNEL "host"
#include "kshim.h"

#include <kernel/ktest.h>
#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/dev.h>

bool host_irqs_enabled = true;

/* --- Logging ------------------------------------------------------------ */
static enum log_level console_level = LOG_WARN;
void log_set_console_level(enum log_level max) { console_level = max; }
void kvlog(enum log_level level, const char *channel, const char *fmt, va_list ap)
{
    char line[512];
    if (level > console_level) return;
    int n = scnprintf(line, sizeof(line), "    %s: ", channel);
    n += vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
    if (n > (int)sizeof(line) - 2) n = sizeof(line) - 2;
    line[n++] = '\n';
    host_write(line, (size_t)n);
}
void klog(enum log_level level, const char *channel, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    kvlog(level, channel, fmt, ap);
    va_end(ap);
}
void panic(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    kvlog(LOG_PANIC, "PANIC", fmt, ap);
    va_end(ap);
    host_abort();
}
void spinlock_deadlock(struct spinlock *lock) { panic("spinlock %p already held", (void *)lock); }

/* --- Memory --------------------------------------------------------------- */
static unsigned fail_after;
static size_t live;
void host_fail_alloc_after(unsigned n) { fail_after = n; }
size_t host_live_allocations(void) { return live; }
static bool should_fail(void) { return fail_after && --fail_after == 0; }

void *kmalloc(size_t size)
{
    if (should_fail()) return NULL;
    void *p = host_malloc(size, size >= PAGE_SIZE ? PAGE_SIZE : 16);
    if (p) {
        memset(p, 0xa5, size);
        live++;
    }
    return p;
}
void *kzalloc(size_t size)
{
    void *p = kmalloc(size);
    if (p) memset(p, 0, size);
    return p;
}
void *kcalloc(size_t n, size_t size)
{
    size_t total;
    if (__builtin_mul_overflow(n, size, &total)) return NULL;
    return kzalloc(total);
}
void kfree(const void *ptr)
{
    if (!ptr) return;
    live--;
    host_free((void *)ptr);
}
size_t ksize(const void *ptr) { return ptr ? host_usable_size((void *)ptr) : 0; }
void *krealloc(void *ptr, size_t size)
{
    void *p = kmalloc(size);
    if (p && ptr) {
        size_t old = ksize(ptr);
        memcpy(p, ptr, old < size ? old : size);
        kfree(ptr);
    }
    return p;
}
char *kstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = kmalloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
char *kasprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *p = kmalloc((size_t)n + 1);
    if (!p) return NULL;
    va_start(ap, fmt);
    vsnprintf(p, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return p;
}
void *vmalloc(size_t size) { return kmalloc(ALIGN_UP(size, PAGE_SIZE)); }
void *vzalloc(size_t size) { return kzalloc(ALIGN_UP(size, PAGE_SIZE)); }
void vfree(const void *ptr) { kfree(ptr); }
void *dma_alloc(size_t size, paddr_t *pa)
{
    void *p = vzalloc(size);
    if (pa) *pa = (paddr_t)(uintptr_t)p;
    return p;
}
void dma_free(void *va, size_t size) { (void)size; vfree(va); }

struct host_page {
    struct page page;           /* first: struct page * == struct host_page * */
    void *memory;
};
struct page *page_alloc(unsigned order, unsigned gfp)
{
    if (should_fail()) return NULL;
    struct host_page *hp = host_malloc(sizeof(*hp), 16);
    if (!hp) return NULL;
    memset(hp, 0, sizeof(*hp));
    hp->memory = host_malloc(PAGE_SIZE << order, PAGE_SIZE);
    memset(hp->memory, gfp & GFP_ZERO ? 0 : 0xa5, PAGE_SIZE << order);
    list_init(&hp->page.node);
    hp->page.refcount = 1;
    hp->page.order = (u8)order;
    live++;
    return &hp->page;
}
void page_free(struct page *page, unsigned order)
{
    struct host_page *hp = (struct host_page *)page;
    ASSERT(page->order == order);
    host_free(hp->memory);
    host_free(hp);
    live--;
}
void page_get(struct page *page) { page->refcount++; }
void page_put(struct page *page)
{
    ASSERT(page->refcount > 0);
    if (--page->refcount == 0) page_free(page, 0);
}
void *page_address(const struct page *page) { return ((const struct host_page *)page)->memory; }
paddr_t page_to_phys(const struct page *page) { return (paddr_t)(uintptr_t)page_address(page); }
paddr_t virt_to_phys(const void *va) { return (paddr_t)(uintptr_t)va; }
bool is_direct_mapped(const void *va) { (void)va; return true; }

#define MAX_SHRINKERS 8
static size_t (*shrinkers[MAX_SHRINKERS])(size_t);
void mm_register_shrinker(size_t (*shrink)(size_t want_pages))
{
    for (unsigned i = 0; i < MAX_SHRINKERS; i++)
        if (!shrinkers[i]) { shrinkers[i] = shrink; return; }
}
size_t mm_reclaim(size_t want_pages)
{
    size_t got = 0;
    for (unsigned i = 0; i < MAX_SHRINKERS && shrinkers[i] && got < want_pages; i++)
        got += shrinkers[i](want_pages - got);
    return got;
}
__weak void mm_get_stats(struct mm_stats *out)
{
    memset(out, 0, sizeof(*out));
    out->total_pages = 65536;
    out->free_pages = 32768;
}

/* User memory is ordinary memory, except that NULL faults. */
int copy_from_user(void *dst, const void __user *src, size_t n)
{
    if (!access_ok(src, n)) return -EFAULT;
    memcpy(dst, src, n);
    return 0;
}
int copy_to_user(void __user *dst, const void *src, size_t n)
{
    if (!access_ok(dst, n)) return -EFAULT;
    memcpy(dst, src, n);
    return 0;
}
int clear_user(void __user *dst, size_t n)
{
    if (!access_ok(dst, n)) return -EFAULT;
    memset(dst, 0, n);
    return 0;
}
ssize_t strncpy_from_user(char *dst, const char __user *src, size_t size)
{
    if (!access_ok(src, 1)) return -EFAULT;
    size_t n = strnlen(src, size);
    if (n == size) return -ENAMETOOLONG;
    memcpy(dst, src, n + 1);
    return (ssize_t)n;
}
bool access_ok(const void __user *ptr, size_t n)
{
    return n == 0 || (uintptr_t)ptr >= PAGE_SIZE;
}

/* --- Time ------------------------------------------------------------------- */
static u64 now_ns = 1000 * NSEC_PER_MSEC;
static s64 realtime_offset = 1700000000ll * (s64)NSEC_PER_SEC;
static list_t timers = LIST_INIT(timers);
u64 ktime_ns(void) { return now_ns; }
s64 realtime_ns(void) { return realtime_offset + (s64)now_ns; }
void realtime_set(s64 unix_ns) { realtime_offset = unix_ns - (s64)now_ns; }
void udelay(u32 us) { now_ns += us * NSEC_PER_USEC; }
__weak struct timespec ns_to_timespec(s64 ns)
{
    struct timespec ts = {ns / (s64)NSEC_PER_SEC, ns % (s64)NSEC_PER_SEC};
    if (ts.tv_nsec < 0) { ts.tv_nsec += NSEC_PER_SEC; ts.tv_sec--; }
    return ts;
}
void ktimer_start(struct ktimer *timer, u64 deadline_ns)
{
    list_remove(&timer->node);
    timer->deadline = deadline_ns;
    struct ktimer *t;
    list_for_each(t, &timers, node)
        if (t->deadline > deadline_ns) break;
    list_insert_before(&t->node, &timer->node);
}
bool ktimer_cancel(struct ktimer *timer)
{
    bool pending = list_linked(&timer->node);
    list_remove(&timer->node);
    return pending;
}
static void run_timers(void)
{
    while (!list_empty(&timers)) {
        struct ktimer *t = list_first(&timers, struct ktimer, node);
        if (t->deadline > now_ns) return;
        list_remove(&t->node);
        irqflags_t flags = irq_save();
        t->fn(t);
        irq_restore(flags);
    }
}

/* --- Threads ------------------------------------------------------------------ */
struct process kernel_process = {.name = "kernel", .umask = 022,
                                 .threads = LIST_INIT(kernel_process.threads),
                                 .children = LIST_INIT(kernel_process.children),
                                 .child_wait = WAITQ_INIT(kernel_process.child_wait)};
struct process *init_process = &kernel_process;
static struct thread main_thread = {.name = "main", .proc = &kernel_process,
                                    .state = THREAD_RUNNING};
struct thread *current = &main_thread;
static list_t run_queue = LIST_INIT(run_queue);
static struct thread *dead_thread;
static int next_tid = 1;

struct start {
    void (*fn)(void *);
    void *arg;
};
static void thread_entry(void *opaque)
{
    struct start start = *(struct start *)opaque;
    host_free(opaque);
    start.fn(start.arg);
    thread_exit(0);
}
static void sleep_expired(struct ktimer *timer)
{
    struct thread *t = container_of(timer, struct thread, sleep_timer);
    t->timed_out = true;
    thread_wake(t);
}
struct thread *kthread_create(const char *name, void (*fn)(void *), void *arg)
{
    struct thread *t = host_malloc(sizeof(*t), 16);
    struct start *start = host_malloc(sizeof(*start), 16);
    memset(t, 0, sizeof(*t));
    *start = (struct start){fn, arg};
    strlcpy(t->name, name, sizeof(t->name));
    t->tid = next_tid++;
    t->proc = current->proc;
    t->state = THREAD_NEW;
    list_init(&t->run_node);
    ktimer_init(&t->sleep_timer, sleep_expired);
    t->arch.context = host_context_new(thread_entry, start, KSTACK_SIZE);
    thread_wake(t);
    return t;
}
void thread_wake(struct thread *t)
{
    if (t->state == THREAD_RUNNABLE || t->state == THREAD_RUNNING || t->state == THREAD_DEAD)
        return;
    t->state = THREAD_RUNNABLE;
    list_push_back(&run_queue, &t->run_node);
}
void schedule(void)
{
    struct thread *prev = current;
    ASSERT(host_irqs_enabled);
    if (prev->state == THREAD_RUNNING) {        /* a plain yield */
        prev->state = THREAD_RUNNABLE;
        list_push_back(&run_queue, &prev->run_node);
    }
    while (list_empty(&run_queue)) {            /* idle: jump to the next timer */
        if (list_empty(&timers)) panic("deadlock: every thread sleeps forever");
        u64 deadline = list_first(&timers, struct ktimer, node)->deadline;
        if (deadline > now_ns) now_ns = deadline;
        run_timers();
    }
    struct thread *next = list_entry(list_pop_front(&run_queue), struct thread, run_node);
    next->state = THREAD_RUNNING;
    now_ns += 1000;
    run_timers();
    if (next != prev) {
        next->switches++;
        current = next;
        host_context_switch(prev->arch.context, next->arch.context);
    }
    if (dead_thread) {
        host_context_free(dead_thread->arch.context);
        host_free(dead_thread);
        dead_thread = NULL;
    }
}
void cond_resched(void) { schedule(); }
void thread_exit(int code)
{
    current->exit_code = code;
    current->state = THREAD_DEAD;
    ktimer_cancel(&current->sleep_timer);
    dead_thread = current;
    schedule();
    panic("dead thread scheduled");
}
void thread_sleep_ns(u64 ns)
{
    current->state = THREAD_BLOCKED;
    schedule_until(now_ns + ns);
}
int thread_sleep_interruptible(u64 ns)
{
    current->state = THREAD_SLEEPING;
    schedule_until(now_ns + ns);
    return 0;
}
void host_run_for(u64 ns) { thread_sleep_ns(ns); }

/* --- Wait queues, mutexes, work ------------------------------------------------- */
void waitq_wake_one(struct waitq *q)
{
    if (!list_empty(&q->waiters))
        thread_wake(list_first(&q->waiters, struct wait_entry, node)->thread);
}
void waitq_wake_all(struct waitq *q)
{
    struct wait_entry *w;
    list_for_each(w, &q->waiters, node) thread_wake(w->thread);
}
void wait_entry_init(struct wait_entry *entry)
{
    list_init(&entry->node);
    entry->thread = current;
}
void wait_prepare(struct waitq *q, struct wait_entry *entry, bool interruptible)
{
    if (!list_linked(&entry->node)) list_push_back(&q->waiters, &entry->node);
    current->state = interruptible ? THREAD_SLEEPING : THREAD_BLOCKED;
}
void wait_finish(struct wait_entry *entry)
{
    list_remove(&entry->node);
    current->state = THREAD_RUNNING;
}
u64 wait_deadline(u64 timeout_ns)
{
    return timeout_ns >= UINT64_MAX - now_ns ? WAIT_FOREVER : now_ns + timeout_ns;
}
bool wait_signalled(void) { return signal_pending(current); }
bool wait_expired(u64 deadline) { return now_ns >= deadline; }
void schedule_until(u64 deadline)
{
    if (deadline != WAIT_FOREVER) ktimer_start(&current->sleep_timer, deadline);
    schedule();
    ktimer_cancel(&current->sleep_timer);
}
void mutex_lock(struct mutex *m)
{
    ASSERT(m->owner != current);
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
    ASSERT(m->owner == current);
    m->owner = NULL;
    waitq_wake_one(&m->wait);
}
bool mutex_held(const struct mutex *m) { return m->owner == current; }

static list_t work_list = LIST_INIT(work_list);
static struct waitq work_wait = WAITQ_INIT(work_wait), work_done = WAITQ_INIT(work_done);
static bool worker_started, worker_busy;
static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        wait_event(&work_wait, !list_empty(&work_list));
        struct work *w = list_entry(list_pop_front(&work_list), struct work, node);
        worker_busy = true;
        w->fn(w);
        worker_busy = false;
        waitq_wake_all(&work_done);
    }
}
void work_queue(struct work *work)
{
    if (!worker_started) {
        worker_started = true;
        struct process *saved = current->proc;
        current->proc = &kernel_process;
        kthread_create("kworker", worker, NULL);
        current->proc = saved;
    }
    if (!list_linked(&work->node)) list_push_back(&work_list, &work->node);
    waitq_wake_one(&work_wait);
}
void work_flush(void) { wait_event(&work_done, list_empty(&work_list) && !worker_busy); }

/* --- Processes, signals (enough for IPC, tty and permission tests) --------------- */
bool cred_in_group(const struct cred *c, u32 gid)
{
    if (c->egid == gid) return true;
    for (u32 i = 0; i < c->ngroups; i++)
        if (c->groups[i] == gid) return true;
    return false;
}
__weak struct process *process_find(int pid) { return pid == current_proc->pid ? current_proc : NULL; }
int signal_send_thread(struct thread *t, int sig)
{
    t->sig_pending |= 1ull << (sig - 1);
    if (t->state == THREAD_SLEEPING) thread_wake(t);
    return 0;
}
__weak int signal_send_process(struct process *p, int sig)
{
    if (p != current_proc) return -ESRCH;
    return signal_send_thread(current, sig);
}
__weak int signal_send_pgrp(int pgid, int sig)
{
    if (pgid != current_proc->pgid) return -ESRCH;
    return signal_send_thread(current, sig);
}
bool signal_pending(struct thread *t) { return (t->sig_pending & ~t->sig_mask) != 0; }

/* --- Entropy ------------------------------------------------------------------------ */
void random_bytes(void *buf, size_t n) { host_entropy(buf, n); }
u32 random_u32(void)
{
    u32 v;
    host_entropy(&v, sizeof(v));
    return v;
}
void random_add_entropy(const void *data, size_t n, unsigned bits)
{
    (void)data; (void)n; (void)bits;
}

/* --- Test runner ---------------------------------------------------------------------- */
extern const struct ktest __start_ktest_section[] __weak, __stop_ktest_section[] __weak;
static const char *running;
static unsigned failures;
void ktest_fail(const char *file, int line, const char *fmt, ...)
{
    char text[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    char out[600];
    int n = scnprintf(out, sizeof(out), "FAIL %s: %s:%d: %s\n", running, file, line, text);
    host_write(out, (size_t)n);
    failures++;
}
__weak void host_setup(void) {}
int main(int argc, char **argv)
{
    unsigned passed = 0, failed = 0;
    char out[200];
    main_thread.arch.context = host_context_main();
    ktimer_init(&main_thread.sleep_timer, sleep_expired);
    list_init(&main_thread.run_node);
    if (argc > 1 && !strcmp(argv[1], "-v")) {
        log_set_console_level(LOG_DEBUG);
        argc--, argv++;
    }
    host_setup();
    for (const struct ktest *t = __start_ktest_section; t < __stop_ktest_section; t++) {
        if (argc > 1 && strncmp(t->name, argv[1], strlen(argv[1]))) continue;
        running = t->name;
        failures = 0;
        t->fn();
        current->sig_pending = 0;
        if (failures) failed++;
        else passed++;
        int n = scnprintf(out, sizeof(out), "%s %s\n", failures ? "FAILED" : "ok    ", t->name);
        host_write(out, (size_t)n);
    }
    int n = scnprintf(out, sizeof(out), "%u passed, %u failed\n", passed, failed);
    host_write(out, (size_t)n);
    host_exit(failed ? 1 : 0);
}
