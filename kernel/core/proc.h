/* Shared by the files of the process subsystem: process.c, exec.c,
 * signal.c, wait.c, futex.c and syscalls_*.c. */
#pragma once

#include <kernel/arch.h>
#include <kernel/process.h>
#include <kernel/syscall.h>

#include "elf.h"

/* Results of interrupted system calls that user space never sees:
 * signal_deliver() turns them into a restart of the call or into -EINTR. */
#define ERESTARTSYS 512         /* restart unless a handler without SA_RESTART runs */
#define ERESTARTNOHAND 514      /* restart unless a handler runs */
#define ERESTART_SLEEP 516      /* nanosleep: restart with the remaining time */

#define THREADS_MAX 1024        /* per process */

/* What a process needs beyond the public structure (p->exe_priv).  The
 * kernel process and made-up processes of tests have none. */
struct proc_ext {
    struct process *proc;
    struct siginfo_min siginfo[NSIG];   /* of the pending signals */
    u64 sigcookie;              /* guards signal frames against forgery */
    struct thread *exec_owner;  /* execve in progress: everybody else dies */
    struct waitq exec_wait;
#ifdef __x86_64__
    char executable[MINIOS_PATH_MAX];    /* absolute path for /proc/self/exe */
#endif
    bool did_exec;
    bool autoreap;              /* nobody will wait for it */
    u64 maxrss;                 /* pages */
    u64 dead_switches;
    struct {
        u64 maxrss, faults, switches, read_bytes, write_bytes;
    } kids;                     /* of children that were waited for */
    struct list_node free_node;
};
static inline struct proc_ext *PX(const struct process *p) { return p->exe_priv; }

/* --- process.c ---------------------------------------------------------------- */
extern list_t process_list;     /* by pid; change only with interrupts off */
/* A process inheriting from `parent`, without threads, memory or files and
 * not yet visible.  ERR_PTR(-ENOMEM). */
struct process *process_create(struct process *parent);
void process_publish(struct process *p, struct thread *first);
/* Remove a zombie for good. */
void process_reap(struct process *p);
/* The calling thread ends; the last one turns the process into a zombie. */
void thread_exit_user(int code) __noreturn;
/* Somebody decided that the process (or all but one thread) ends. */
bool thread_must_die(const struct thread *t);
void process_times(const struct process *p, u64 *user_ns, u64 *system_ns);
u64 process_switches(const struct process *p);
void process_sample_rss(struct process *p);
/* exec: end every other thread.  -EINTR when the caller itself must die. */
int process_dethread(void);

/* --- exec.c --------------------------------------------------------------------- */
struct exec_args {
    char *buf;                  /* argc strings, then envc strings */
    size_t size, used;
    unsigned argc, envc;
};
int exec_args_from_user(struct exec_args *a, char *const __user *argv,
                        char *const __user *envp);
int exec_args_from_kernel(struct exec_args *a, char *const argv[], char *const envp[]);
void exec_args_free(struct exec_args *a);

struct exec_image {
    struct vmspace *vm;
    vaddr_t entry, sp;
    char name[64];
#ifdef __x86_64__
    char executable[MINIOS_PATH_MAX];
#endif
    bool set_uid, set_gid;
    u32 uid, gid;
};
/* Build the address space of a new program: nothing of the caller changes.
 * `args` may be rewritten (interpreter scripts). */
int exec_load(const char *path, struct exec_args *args, struct exec_image *img);
/* Make the image the program of the current process; cannot fail. */
void exec_commit(struct exec_image *img);

/* --- signal.c ------------------------------------------------------------------- */
void signal_init_process(struct process *p);
void signal_exec_reset(struct process *p);
/* Tell the parent about a state change of `child`: SIGCHLD and a wake-up. */
void signal_notify_parent(struct process *child);
/* End the current process because of `sig`, with a line in the log. */
void signal_kill_self(int sig, int code, uintptr_t address, bool have_address) __noreturn;
const char *signal_name(int sig);
void alarm_fired(struct ktimer *timer);
bool process_group_orphaned(int pgid, const struct process *leaving);

/* --- futex.c --------------------------------------------------------------------- */
int futex_wake_user(vaddr_t address, unsigned count);
