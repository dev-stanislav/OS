/* Threads and the scheduler. */
#pragma once

#include <arch/thread.h>
#include <kernel/list.h>
#include <kernel/sync.h>
#include <kernel/time.h>
#include <kernel/types.h>
#include <minios/process.h>

struct process;
struct trapframe;

enum thread_state {
    THREAD_NEW,
    THREAD_RUNNABLE,            /* on the run queue */
    THREAD_RUNNING,
    THREAD_SLEEPING,            /* interruptible wait */
    THREAD_BLOCKED,             /* uninterruptible wait */
    THREAD_STOPPED,             /* job control */
    THREAD_DEAD
};
enum sched_class {
    SCHED_CLASS_RT,             /* always before NORMAL (audio, compositor) */
    SCHED_CLASS_NORMAL,         /* fair: least weighted runtime first */
    SCHED_CLASS_IDLE
};

struct thread {
    struct arch_thread arch;    /* saved context, FPU area, TLS base */
    int tid;                    /* unique; equals pid for the main thread */
    char name[32];
    struct process *proc;       /* never NULL; kernel threads: pid 0 */
    enum thread_state state;
    enum sched_class sclass;
    s8 nice;
    bool need_resched;
    bool in_syscall;
    u64 vruntime;
    u64 exec_start;             /* when it was last put on the CPU */
    u64 user_ns, system_ns;
    u32 switches;
    vaddr_t kstack;             /* lowest mapped address */
    size_t kstack_size;
    struct trapframe *tf;       /* user registers of the current entry */
    struct ktimer sleep_timer;
    bool timed_out;

    sigset_t sig_pending;
    sigset_t sig_mask;
    sigset_t sig_saved_mask;    /* sigsuspend */
    bool sig_restore_mask;
#ifdef __x86_64__
    vaddr_t altstack;
    size_t altstack_size;
#endif
    int *clear_tid;             /* user address: cleared + woken at exit */
    int exit_code;

    struct list_node run_node;
    struct list_node proc_node;
    struct list_node all_node;
};

extern struct thread *current;          /* the running thread */

/* Kernel threads run fn(arg) and end when it returns. */
struct thread *kthread_create(const char *name, void (*fn)(void *), void *arg);

void schedule(void);                    /* give up the CPU per ->state */
void cond_resched(void);                /* yield if someone better waits */
void thread_wake(struct thread *t);     /* any context; no-op if runnable */
void thread_set_priority(struct thread *t, enum sched_class sclass, int nice);
void thread_exit(int code) __noreturn;

struct sched_stats {
    u64 user_ns, system_ns, idle_ns, irq_ns, switches;
    u32 runnable, threads;
};
void sched_get_stats(struct sched_stats *out);
