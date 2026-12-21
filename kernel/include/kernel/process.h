/* Processes, credentials and signals. */
#pragma once

#include <kernel/file.h>
#include <kernel/sched.h>
#include <kernel/vfs.h>
#include <kernel/vm.h>
#include <minios/process.h>

#define NGROUPS_MAX 16
struct cred {
    u32 uid, gid;               /* real */
    u32 euid, egid;             /* effective: used for every check */
    u32 suid, sgid;
    u32 ngroups;
    u32 groups[NGROUPS_MAX];
};
#define ROOT_UID 0

struct tty;

struct process {
    int pid;
    int pgid, sid;
    struct process *parent;
    list_t children;            /* via sibling */
    struct list_node sibling;
    struct list_node all_node;
    list_t threads;             /* via proc_node */
    u32 nthreads;
    char name[64];              /* basename of the program */

    struct vmspace *vm;         /* NULL for the kernel process */
    struct files *files;        /* descriptor table */
    struct path cwd;
    u32 umask;
    struct cred cred;
    struct tty *ctty;

    struct sigaction sigactions[NSIG];
    sigset_t sig_pending;       /* process-directed */
    struct ktimer alarm;
    u64 alarm_interval;

    bool exiting;
    bool zombie;
    bool stopped, stop_reported, continued;
    int exit_status;            /* waitpid() encoding */
    int stop_signal;
    struct waitq child_wait;    /* parent sleeps here */

    u64 start_ns;
    u64 dead_user_ns, dead_system_ns;   /* of finished threads */
    u64 children_user_ns, children_system_ns;
    u64 read_bytes, write_bytes, net_rx, net_tx;
    u64 page_faults;
    void *exe_priv;
};

extern struct process kernel_process;   /* pid 0 */
extern struct process *init_process;    /* pid 1 */
#define current_proc (current->proc)

struct process *process_find(int pid);
struct process *process_first(void);    /* iterate in pid order... */
struct process *process_next(struct process *p);

/* Starts /path as pid 1 with stdio on /dev/console. */
int process_start_init(const char *path, char *const argv[], char *const envp[]);
void process_exit(int status) __noreturn;       /* waitpid() encoding */

/* --- Permission checks --------------------------------------------------- */
static inline bool cred_is_root(const struct cred *c) { return c->euid == ROOT_UID; }
bool cred_in_group(const struct cred *c, u32 gid);
static inline bool capable(void) { return cred_is_root(&current_proc->cred); }

/* --- Signals ------------------------------------------------------------- */
int signal_send_process(struct process *p, int sig);
int signal_send_thread(struct thread *t, int sig);
int signal_send_pgrp(int pgid, int sig);        /* -ESRCH when empty */
bool signal_pending(struct thread *t);          /* deliverable now? */
/* Synchronous fault in user mode (SIGSEGV, SIGFPE...): cannot be ignored. */
void signal_fault(int sig, int code, uintptr_t address, struct trapframe *tf);
/* Called on every return to user mode. */
void signal_deliver(struct trapframe *tf);
