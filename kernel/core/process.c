/* Processes: the table, creation (fork, spawn, threads, init), exit,
 * identities and credentials.
 *
 * Locking: one CPU and no kernel preemption, so the lists are consistent
 * between blocking calls; they change only with interrupts off because
 * signals are also sent from interrupt handlers (timers, terminals).  A
 * process structure lives until its parent has waited for it; pointers found
 * in the table are valid until the caller blocks. */
#define LOG_CHANNEL "proc"
#include "proc.h"

#include <kernel/dev.h>
#include <kernel/init.h>
#ifdef __x86_64__
#include <kernel/linux64.h>
#endif
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>

list_t process_list = LIST_INIT(process_list);
static list_t free_list = LIST_INIT(free_list);
static struct work free_work;

/* --- The table ------------------------------------------------------------------ */
struct process *process_find(int pid)
{
    if (pid == 0) return &kernel_process;
    irqflags_t flags = irq_save();
    struct process *p, *found = NULL;
    list_for_each(p, &process_list, all_node)
        if (p->pid == pid) {
            found = p;
            break;
        }
    irq_restore(flags);
    return found;
}
struct process *process_first(void)
{
    return list_empty(&process_list) ? NULL : list_first(&process_list, struct process, all_node);
}
struct process *process_next(struct process *p)
{
    return p->all_node.next == &process_list ? NULL : list_next(p, all_node);
}

bool cred_in_group(const struct cred *c, u32 gid)
{
    if (c->egid == gid) return true;
    for (u32 i = 0; i < c->ngroups && i < NGROUPS_MAX; i++)
        if (c->groups[i] == gid) return true;
    return false;
}

struct process *process_create(struct process *parent)
{
    struct process *p = kzalloc(sizeof(*p));
    struct proc_ext *px = kzalloc(sizeof(*px));
    if (!p || !px) {
        kfree(p);
        kfree(px);
        return ERR_PTR(-ENOMEM);
    }
    p->exe_priv = px;
    px->proc = p;
    list_init(&p->children);
    list_init(&p->threads);
    list_init(&p->sibling);
    list_init(&p->all_node);
    list_init(&px->free_node);
    waitq_init(&p->child_wait);
    waitq_init(&px->exec_wait);
    ktimer_init(&p->alarm, alarm_fired);
    p->parent = parent;
    p->pgid = parent->pgid;
    p->sid = parent->sid;
    p->ctty = parent->ctty;
    p->umask = parent->umask;
    p->cred = parent->cred;
    p->cwd = parent->cwd;
    if (p->cwd.dentry) path_get(&p->cwd);
    strlcpy(p->name, parent->name, sizeof(p->name));
    memcpy(p->sigactions, parent->sigactions, sizeof(p->sigactions));
    p->start_ns = ktime_ns();
    signal_init_process(p);
    return p;
}

void process_publish(struct process *p, struct thread *first)
{
    irqflags_t flags = irq_save();
    struct process *pos;
    p->pid = first->tid;
    list_for_each(pos, &process_list, all_node)
        if (pos->pid > p->pid) break;
    list_insert_before(&pos->all_node, &p->all_node);
    list_push_back(&p->parent->children, &p->sibling);
    irq_restore(flags);
}

/* Structures are freed by the worker once their last thread is off the CPU
 * for good: thread_exit() still touches the process. */
static void free_processes(struct work *work)
{
    (void)work;
    for (;;) {
        irqflags_t flags = irq_save();
        struct list_node *node = list_pop_front(&free_list);
        irq_restore(flags);
        if (!node) return;
        struct proc_ext *px = list_entry(node, struct proc_ext, free_node);
        kfree(px->proc);
        kfree(px);
    }
}
static void process_free_later(struct process *p)
{
    struct proc_ext *px = PX(p);
    irqflags_t flags = irq_save();
    list_remove(&p->sibling);
    list_remove(&p->all_node);
    list_push_back(&free_list, &px->free_node);
    irq_restore(flags);
    work_queue(&free_work);
}

void process_reap(struct process *p)
{
    irqflags_t flags = irq_save();
    list_remove(&p->sibling);
    list_remove(&p->all_node);
    irq_restore(flags);
    kfree(PX(p));
    kfree(p);
}

/* --- Accounting ------------------------------------------------------------------- */
void process_times(const struct process *p, u64 *user_ns, u64 *system_ns)
{
    irqflags_t flags = irq_save();
    const struct thread *t;
    *user_ns = p->dead_user_ns;
    *system_ns = p->dead_system_ns;
    list_for_each(t, &p->threads, proc_node) {
        *user_ns += t->user_ns;
        *system_ns += t->system_ns;
    }
    irq_restore(flags);
}

u64 process_switches(const struct process *p)
{
    irqflags_t flags = irq_save();
    const struct thread *t;
    u64 n = PX(p) ? PX(p)->dead_switches : 0;
    list_for_each(t, &p->threads, proc_node) n += t->switches;
    irq_restore(flags);
    return n;
}

/* The peak is sampled where it is cheap: at exit, exec and when asked. */
void process_sample_rss(struct process *p)
{
    struct proc_ext *px = PX(p);
    if (px && p->vm && p->vm->resident > px->maxrss) px->maxrss = p->vm->resident;
}

/* --- Exit ---------------------------------------------------------------------------- */
bool thread_must_die(const struct thread *t)
{
    const struct process *p = t->proc;
    const struct proc_ext *px = PX(p);
    return p->exiting || (px && px->exec_owner && px->exec_owner != t);
}

/* Threads that sleep interruptibly or are stopped notice at once; one in an
 * uninterruptible wait finishes that first; running ones are caught on
 * their way back to user mode. */
static void wake_doomed(struct process *p)
{
    struct thread *t;
    list_for_each(t, &p->threads, proc_node)
        if (t != current && (t->state == THREAD_SLEEPING || t->state == THREAD_STOPPED))
            thread_wake(t);
}

static void release_resources(struct process *p)
{
    struct vmspace *vm = p->vm;
    struct files *files = p->files;
    struct path cwd = p->cwd;
    process_sample_rss(p);
    ktimer_cancel(&p->alarm);
    p->alarm_interval = 0;
    p->vm = NULL;
    p->files = NULL;
    p->cwd = (struct path){NULL, NULL};
    vmspace_put(vm);                    /* leaves it first when it is active */
    if (files) files_put(files);        /* may block: last close of a file */
    if (cwd.dentry) path_put(&cwd);
}

/* A process that never ran its program (failed spawn or fork) disappears
 * without a trace; called by its only thread. */
static void __noreturn process_abandon(void)
{
    struct process *p = current_proc;
    release_resources(p);
    irq_disable();
    if (init_process == p) init_process = NULL;
    process_free_later(p);
    thread_exit(0);
}

/* A process group is orphaned when no member has a parent in another group
 * of the same session: nobody is left to continue its stopped jobs.
 * `leaving` is about to disappear and no longer counts as such a parent. */
bool process_group_orphaned(int pgid, const struct process *leaving)
{
    struct process *p;
    list_for_each(p, &process_list, all_node) {
        if (p->pgid != pgid || p->zombie || p == leaving) continue;
        const struct process *parent = p->parent;
        if (parent && parent != leaving && parent->pgid != pgid && parent->sid == p->sid)
            return false;
    }
    return true;
}

static void hangup_if_orphaned(int pgid, const struct process *leaving)
{
    struct process *p;
    bool stopped = false;
    list_for_each(p, &process_list, all_node)
        if (p->pgid == pgid && p != leaving && p->stopped) stopped = true;
    if (!stopped || !process_group_orphaned(pgid, leaving)) return;
    signal_send_pgrp(pgid, SIGHUP);
    signal_send_pgrp(pgid, SIGCONT);
}

/* The last thread is leaving: the process becomes a zombie (or vanishes
 * when nobody will wait for it). */
static void process_finish(struct process *p, int status)
{
    struct proc_ext *px = PX(p);
    if (!p->exiting) {
        p->exiting = true;
        p->exit_status = status;
    }
    if (p == init_process) {
        int s = p->exit_status;
        if (WTERMSIG(s))
            panic("init (pid %d, %s) was killed by signal %d (%s)", p->pid, p->name,
                  WTERMSIG(s), signal_name(WTERMSIG(s)));
        panic("init (pid %d, %s) exited with status %d", p->pid, p->name, WEXITSTATUS(s));
    }
    bool leader = p->sid == p->pid;
    struct tty *tty = p->ctty;
    release_resources(p);
    p->ctty = NULL;
    if (leader && tty) tty_disassociate(tty, p->sid);

    /* From here on nothing blocks: the moment the zombie is visible this
     * thread must be gone for good. */
    irqflags_t flags = irq_save();
    struct process *reaper = init_process ?: &kernel_process, *child, *next;
    bool orphans = false;
    list_for_each_safe(child, next, &p->children, sibling) {
        list_remove(&child->sibling);
        list_push_back(&reaper->children, &child->sibling);
        child->parent = reaper;
        if (reaper == &kernel_process && PX(child)) PX(child)->autoreap = true;
        if (child->zombie) orphans = true;
        hangup_if_orphaned(child->pgid, p);
    }
    hangup_if_orphaned(p->pgid, p);
    p->stopped = p->continued = false;
    p->zombie = true;

    struct process *parent = p->parent;
    bool unwanted = px->autoreap || parent == &kernel_process ||
                    parent->sigactions[SIGCHLD - 1].sa_handler == SIG_IGN;
    if (unwanted) {
        /* Its times still count for the parent, as if it had waited. */
        u64 user, system;
        process_times(p, &user, &system);
        parent->children_user_ns += user + p->children_user_ns;
        parent->children_system_ns += system + p->children_system_ns;
        process_free_later(p);
        waitq_wake_all(&parent->child_wait);    /* a waiter may be out of children */
    } else {
        signal_notify_parent(p);
    }
    if (orphans) {
        if (reaper == &kernel_process) {
            list_for_each_safe(child, next, &reaper->children, sibling)
                if (child->zombie && PX(child)) process_free_later(child);
        } else {
            signal_send_process(reaper, SIGCHLD);
            waitq_wake_all(&reaper->child_wait);
        }
    }
    irq_restore(flags);
}

void thread_exit_user(int code)
{
    struct thread *t = current;
    struct process *p = t->proc;
    struct proc_ext *px = PX(p);
    /* Whoever joins this thread sleeps on the word that is cleared here;
     * pointless once nobody else shares the memory. */
    if (t->clear_tid && p->nthreads > 1 && p->vm) {
        int zero = 0;
        int *address = t->clear_tid;
        t->clear_tid = NULL;
        if (!copy_to_user(address, &zero, sizeof(zero))) futex_wake_user((vaddr_t)address, ~0u);
    }
    p->dead_user_ns += t->user_ns;
    p->dead_system_ns += t->system_ns;
    if (px) px->dead_switches += t->switches;
    if (p->nthreads > 1) {
        /* An exec waits for the others to go: its condition is checked
         * only after this thread has left the CPU for the last time. */
        if (px && px->exec_owner) waitq_wake_all(&px->exec_wait);
        thread_exit(code);
    }
    t->user_ns = t->system_ns = 0;      /* counted above; the thread stays listed */
    t->switches = 0;
    if (px) process_finish(p, (code & 0xff) << 8);
    thread_exit(code);
}

void process_exit(int status)
{
    struct process *p = current_proc;
    irqflags_t flags = irq_save();
    if (!p->exiting) {
        p->exiting = true;
        p->exit_status = status;
    }
    p->stopped = false;
    wake_doomed(p);
    irq_restore(flags);
    thread_exit_user(0);
}

int process_dethread(void)
{
    struct process *p = current_proc;
    struct proc_ext *px = PX(p);
    if (thread_must_die(current)) return -EINTR;
    if (p->nthreads == 1) return 0;
    irqflags_t flags = irq_save();
    px->exec_owner = current;
    wake_doomed(p);
    irq_restore(flags);
    wait_event(&px->exec_wait, p->nthreads == 1);
    px->exec_owner = NULL;
    if (p->exiting) return -EINTR;      /* an exit_group won the race */
    /* The survivor is the process: it takes over the identity of the
     * main thread, which no longer exists. */
    current->tid = p->pid;
    return 0;
}

SYSCALL1(exit_group, int, code) { process_exit((code & 0xff) << 8); }
SYSCALL1(thread_exit, int, code) { thread_exit_user(code); }

/* --- fork ------------------------------------------------------------------------- */
struct user_start {
    struct trapframe tf;
    struct thread_args args;
    bool abort;
};

static void inherit_scheduling(struct thread *t)
{
    t->sig_mask = current->sig_mask;
    thread_set_priority(t, current->sclass, current->nice);
}

static void fork_child_start(void *arg)
{
    struct user_start *start = arg;
    struct trapframe tf = start->tf;
    bool abort = start->abort;
    kfree(start);
    if (abort) process_abandon();
    arch_enter_user(&tf);
}

static long fork_process(uintptr_t stack)
{
    struct process *parent = current_proc;
    struct user_start *start = kzalloc(sizeof(*start));
    if (!start) return -ENOMEM;
    start->tf = *current->tf;
    TF_RET(&start->tf) = 0;
    if (stack) TF_SP(&start->tf) = stack;
    struct process *p = process_create(parent);
    if (IS_ERR(p)) {
        kfree(start);
        return PTR_ERR(p);
    }
    long error = -ENOMEM;
    struct vmspace *vm = vmspace_fork(parent->vm);
    if (IS_ERR(vm)) error = PTR_ERR(vm);
    else p->vm = vm;
    if (p->vm) p->files = files_clone(parent->files);
    struct thread *t = p->files ? thread_create(p, current->name, fork_child_start, start) : NULL;
    if (!t || IS_ERR(t)) {
        /* No thread exists that could clean up after itself. */
        release_resources(p);
        kfree(PX(p));
        kfree(p);
        kfree(start);
        return error;
    }
#ifdef __x86_64__
    strlcpy(PX(p)->executable, PX(parent)->executable, sizeof(PX(p)->executable));
    t->altstack = current->altstack;
    t->altstack_size = current->altstack_size;
#endif
    start->abort = arch_thread_user_init(t, current) != 0;
    inherit_scheduling(t);
    if (!start->abort) process_publish(p, t);
    int pid = t->tid;
    thread_wake(t);
    return start->abort ? -ENOMEM : pid;
}

SYSCALL0(fork) { return fork_process(0); }

/* --- Threads ------------------------------------------------------------------------ */
#ifdef __x86_64__
/* The musl clone trampoline resumes just past SYSCALL, with its argument
 * block at the new RSP. MiniOS's normal thread_create builds a C call instead. */
static void clone_child_start(void *arg)
{
    struct user_start *start = arg;
    struct trapframe tf = start->tf;
    bool abort = start->abort;
    kfree(start);
    if (abort || thread_must_die(current)) thread_exit_user(0);
    arch_enter_user(&tf);
}

long linux64_clone(unsigned long flags, uintptr_t sp, int __user *ptid, int __user *ctid,
                   uintptr_t tls)
{
    enum {
        SHARE = 0x10f00,    /* VM | FS | FILES | SIGHAND | THREAD */
        SYSVSEM = 0x40000, SETTLS = 0x80000, PARENT_SETTID = 0x100000,
        CHILD_CLEARTID = 0x200000, DETACHED = 0x400000, CHILD_SETTID = 0x1000000,
        OPTIONS = SHARE | SYSVSEM | SETTLS | PARENT_SETTID | CHILD_CLEARTID |
                  DETACHED | CHILD_SETTID,
    };
    /* musl posix_spawn supplies a separate child stack and synchronises via
     * a close-on-exec pipe. Use a copy-on-write process for this vfork form. */
    if (flags == SIGCHLD || flags == (0x4100 | SIGCHLD)) {
        if (sp >= USER_END) return -EINVAL;
        return fork_process(sp);
    }
    if ((flags & SHARE) != SHARE || (flags & ~(unsigned long)OPTIONS)) return -EINVAL;
    if (!sp || sp >= USER_END || ((flags & SETTLS) && tls >= USER_END)) return -EINVAL;
    if ((flags & PARENT_SETTID) && !access_ok(ptid, sizeof(int))) return -EFAULT;
    if ((flags & (CHILD_CLEARTID | CHILD_SETTID)) && !access_ok(ctid, sizeof(int)))
        return -EFAULT;
    struct process *p = current_proc;
    if (p->nthreads >= THREADS_MAX) return -EAGAIN;
    if (thread_must_die(current)) return -EINTR;
    struct user_start *start = kzalloc(sizeof(*start));
    if (!start) return -ENOMEM;
    start->tf = *current->tf;
    TF_RET(&start->tf) = 0;
    TF_SP(&start->tf) = sp;
    struct thread *t = thread_create(p, current->name, clone_child_start, start);
    if (IS_ERR(t)) {
        kfree(start);
        return PTR_ERR(t);
    }
    long result = t->tid;
    if (arch_thread_user_init(t, current)) result = -ENOMEM;
    if (flags & SETTLS) arch_set_tls(t, tls);
    inherit_scheduling(t);
    if (result > 0 && (flags & CHILD_SETTID) && copy_to_user(ctid, &t->tid, sizeof(int)))
        result = -EFAULT;
    if (result > 0 && (flags & PARENT_SETTID) && copy_to_user(ptid, &t->tid, sizeof(int)))
        result = -EFAULT;
    if (result > 0 && (flags & CHILD_CLEARTID)) t->clear_tid = ctid;
    start->abort = result < 0;
    thread_wake(t);
    return result;
}
#endif

static void user_thread_start(void *arg)
{
    struct user_start *start = arg;
    struct thread_args a = start->args;
    bool abort = start->abort;
    struct trapframe tf;
    uintptr_t uarg = (uintptr_t)a.arg;
    kfree(start);
    if (abort || thread_must_die(current)) thread_exit_user(0);
    arch_user_frame_init(&tf, (vaddr_t)a.entry, 0);
    if (arch_user_call(&tf, (vaddr_t)a.entry, (vaddr_t)a.stack + a.stack_size, 0, 1, &uarg))
        signal_kill_self(SIGSEGV, FAULT_SEGV_MAPERR, (vaddr_t)a.stack + a.stack_size, true);
    arch_enter_user(&tf);
}

SYSCALL1(thread_create, const struct thread_args __user *, uargs)
{
    struct process *p = current_proc;
    struct thread_args a;
    if (copy_from_user(&a, uargs, sizeof(a))) return -EFAULT;
    if (!access_ok((void *)(uintptr_t)a.entry, 1) || a.stack_size < 256 ||
        !access_ok(a.stack, a.stack_size) || a.tls >= USER_END ||
        (a.tid_ptr && !access_ok(a.tid_ptr, sizeof(int))))
        return -EINVAL;
    if (p->nthreads >= THREADS_MAX) return -EAGAIN;
    if (thread_must_die(current)) return -EINTR;
    /* Find a bad tid pointer before there is a thread to get rid of. */
    if (a.tid_ptr && clear_user(a.tid_ptr, sizeof(int))) return -EFAULT;
    struct user_start *start = kzalloc(sizeof(*start));
    if (!start) return -ENOMEM;
    start->args = a;
    struct thread *t = thread_create(p, current->name, user_thread_start, start);
    if (IS_ERR(t)) {
        kfree(start);
        return PTR_ERR(t);
    }
    long result = t->tid;
    if (arch_thread_user_init(t, current)) result = -ENOMEM;
    arch_set_tls(t, a.tls);
    inherit_scheduling(t);
    /* May block; the thread does not run yet, but it is in the list and
     * must be started in any case or the process could never end. */
    if (result > 0 && a.tid_ptr && copy_to_user(a.tid_ptr, &t->tid, sizeof(int)))
        result = -EFAULT;
    if (result > 0) t->clear_tid = a.tid_ptr;
    else start->abort = true;
    thread_wake(t);
    return result;
}

SYSCALL1(set_tid_address, int __user *, address)
{
    if (address && !access_ok(address, sizeof(int))) return -EFAULT;
    current->clear_tid = address;
    return current->tid;
}

SYSCALL1(set_tls, uintptr_t, base)
{
    /* The base is loaded into the CPU by the kernel: it must be a user
     * address (a non-canonical one would fault in kernel mode). */
    if (base >= USER_END) return -EINVAL;
    arch_set_tls(current, base);
    return 0;
}

SYSCALL1(set_name, const char __user *, uname)
{
    char name[sizeof(current->name)];
    ssize_t n = strncpy_from_user(name, uname, sizeof(name));
    if (n == -ENAMETOOLONG) n = sizeof(name) - 1;
    if (n < 0) return n;
    name[n] = 0;
    for (char *c = name; *c; c++)
        if ((u8)*c < 0x20 || *c == 0x7f) *c = '?';
    strlcpy(current->name, name, sizeof(current->name));
    return 0;
}

SYSCALL0(sched_yield)
{
    schedule();
    return 0;
}

/* --- spawn and init --------------------------------------------------------------- */
struct spawn_request {
    const char *path;
    struct exec_args *args;
    bool setctty, console, abort;
    int result;
    bool done;
    struct waitq wait;
};

/* Standard input, output and error of init.  The device nodes must be
 * there before the first program runs, so /dev is mounted here unless the
 * root filesystem already has a populated one. */
static int open_console(void)
{
    struct path null;
    if (path_lookup("/dev/null", LOOKUP_FOLLOW, &null)) {
        int r = vfs_mkdir("/dev", 0755);
        if (!r || r == -EEXIST) r = vfs_mount("devfs", "/dev", "devfs", 0, NULL);
        if (r) kwarn("cannot mount /dev: error %d", r);
    } else {
        path_put(&null);
    }
    struct file *f = file_open("/dev/console", O_RDWR | O_NOCTTY, 0);
    if (IS_ERR(f)) {
        kwarn("init: no /dev/console (error %d), using /dev/null", (int)PTR_ERR(f));
        f = file_open("/dev/null", O_RDWR, 0);
    }
    if (IS_ERR(f)) return (int)PTR_ERR(f);
    for (int fd = 0; fd < 3; fd++) {
        file_get(f);
        int r = fd_install_at(current_proc->files, f, fd, false);
        if (r < 0) {
            file_put(f);
            file_put(f);
            return r;
        }
    }
    file_put(f);
    return 0;
}

/* First thread of a spawned process: load the program with the identity,
 * directory and descriptors of the child, then tell the waiting parent. */
static void spawn_child_start(void *arg)
{
    struct spawn_request *req = arg;
    struct exec_image img;
    int r = req->abort ? -ENOMEM : 0;
    if (!r && req->console) r = open_console();
    if (!r) r = exec_load(req->path, req->args, &img);
    if (!r && req->setctty) {
        struct file *f = fd_get(0);
        r = f ? tty_set_controlling(f, current_proc) : -EBADF;
        if (f) file_put(f);
        if (r) vmspace_put(img.vm);
    }
    if (!r) exec_commit(&img);
    req->result = r;
    req->done = true;
    waitq_wake_all(&req->wait);         /* req is gone once we block */
    if (r) process_abandon();
    struct trapframe tf;
    arch_user_frame_init(&tf, img.entry, img.sp);
    arch_enter_user(&tf);
}

/* Starts the first thread of `p` (which has everything but a program) and
 * waits until the program is loaded.  Consumes p on failure. */
static int spawn_run(struct process *p, struct spawn_request *req, struct thread **out)
{
    waitq_init(&req->wait);
    req->done = false;
    struct thread *t = thread_create(p, p->name, spawn_child_start, req);
    if (IS_ERR(t)) {
        release_resources(p);
        kfree(PX(p));
        kfree(p);
        return (int)PTR_ERR(t);
    }
    req->abort = arch_thread_user_init(t, NULL) != 0;
    *out = t;
    return 0;
}

int process_start_init(const char *path, char *const argv[], char *const envp[])
{
    struct exec_args args;
    struct spawn_request req = {.path = path, .args = &args, .console = true};
    struct thread *t;
    if (init_process) return -EBUSY;
    int r = exec_args_from_kernel(&args, argv, envp);
    if (r) return r;
    struct process *p = process_create(&kernel_process);
    if (IS_ERR(p)) {
        exec_args_free(&args);
        return (int)PTR_ERR(p);
    }
    memset(p->sigactions, 0, sizeof(p->sigactions));
    p->umask = 022;
    p->files = files_create();
    r = p->files ? spawn_run(p, &req, &t) : -ENOMEM;
    if (r) {
        if (!p->files) {
            release_resources(p);
            kfree(PX(p));
            kfree(p);
        }
        exec_args_free(&args);
        return r;
    }
    process_publish(p, t);
    p->pgid = p->sid = p->pid;
    init_process = p;
    if (p->pid != 1) kwarn("init runs as pid %d, not 1", p->pid);
    thread_wake(t);
    wait_event(&req.wait, req.done);
    exec_args_free(&args);
    if (!req.result) kinfo("started %s as pid %d", path, p->pid);
    return req.result;
}

static bool group_in_session(int pgid, int sid)
{
    struct process *p;
    list_for_each(p, &process_list, all_node)
        if (p->pgid == pgid && p->sid == sid) return true;
    return false;
}

/* The child's descriptor table: everything inheritable, or exactly the
 * listed descriptors. */
static int spawn_files(struct process *child, const struct spawn_fdmap *map, u32 n,
                       bool mapped)
{
    struct files *mine = current_proc->files;
    if (!mapped) {
        child->files = files_clone(mine);
        if (!child->files) return -ENOMEM;
        files_close_on_exec(child->files);
        return 0;
    }
    child->files = files_create();
    if (!child->files) return -ENOMEM;
    for (u32 i = 0; i < n; i++) {
        int from = map[i].parent_fd, to = map[i].child_fd;
        if (from < 0 || (u32)from >= mine->capacity || !mine->slots[from]) return -EBADF;
        if (to < 0 || to >= FILES_MAX) return -EBADF;
        struct file *f = mine->slots[from];
        file_get(f);
        int r = fd_install_at(child->files, f, to, false);
        if (r < 0) {
            file_put(f);
            return r;
        }
    }
    return 0;
}

#define SPAWN_FLAGS (SPAWN_SETPGID | SPAWN_SETSID | SPAWN_SETCTTY | SPAWN_SETCRED |    \
                     SPAWN_SETNICE | SPAWN_DEFSIGNALS)

SYSCALL1(spawn, const struct spawn_args __user *, uargs)
{
    struct process *parent = current_proc;
    struct spawn_args sa;
    struct exec_args args = {0};
    struct spawn_fdmap *map = NULL;
    struct process *p = NULL;
    char *path = NULL, *cwd = NULL;
    long r;

    if (copy_from_user(&sa, uargs, sizeof(sa))) return -EFAULT;
    if ((sa.flags & ~(u32)SPAWN_FLAGS) || sa.nfdmap > FILES_MAX) return -EINVAL;
    if ((sa.flags & SPAWN_SETPGID) && (sa.flags & SPAWN_SETSID)) return -EINVAL;
    if ((sa.flags & SPAWN_SETPGID) && sa.pgid < 0) return -EINVAL;
    if ((sa.flags & SPAWN_SETNICE) && (sa.nice < PRIO_MIN || sa.nice > PRIO_MAX)) return -EINVAL;
    if ((sa.flags & SPAWN_SETCRED) && !capable()) return -EPERM;
    if ((sa.flags & SPAWN_SETNICE) && sa.nice < current->nice && !capable()) return -EPERM;
    if ((sa.flags & SPAWN_SETPGID) && sa.pgid && !group_in_session(sa.pgid, parent->sid))
        return -EPERM;

    r = -ENOMEM;
    if (!(path = kmalloc(MINIOS_PATH_MAX))) goto out;
    r = strncpy_from_user(path, sa.path, MINIOS_PATH_MAX);
    if (r < 0) goto out;
    if (sa.cwd) {
        r = -ENOMEM;
        if (!(cwd = kmalloc(MINIOS_PATH_MAX))) goto out;
        r = strncpy_from_user(cwd, sa.cwd, MINIOS_PATH_MAX);
        if (r < 0) goto out;
    }
    if (sa.fdmap && sa.nfdmap) {
        r = -ENOMEM;
        if (!(map = kmalloc(sa.nfdmap * sizeof(*map)))) goto out;
        r = -EFAULT;
        if (copy_from_user(map, sa.fdmap, sa.nfdmap * sizeof(*map))) goto out;
    }
    r = exec_args_from_user(&args, sa.argv, sa.envp);
    if (r) goto out;

    p = process_create(parent);
    if (IS_ERR(p)) {
        r = PTR_ERR(p);
        p = NULL;
        goto out;
    }
    r = spawn_files(p, map, sa.nfdmap, sa.fdmap != NULL);
    if (!r && cwd) {
        struct path dir;
        r = path_lookup(cwd, LOOKUP_FOLLOW | LOOKUP_DIRECTORY, &dir);
        if (!r && (r = vfs_permission(dir.dentry->vnode, X_OK))) path_put(&dir);
        if (!r) {
            if (p->cwd.dentry) path_put(&p->cwd);
            p->cwd = dir;
        }
    }
    if (r) goto out;
    if (sa.flags & SPAWN_SETCRED) {
        p->cred.uid = p->cred.euid = p->cred.suid = sa.uid;
        p->cred.gid = p->cred.egid = p->cred.sgid = sa.gid;
    }
    if (sa.flags & SPAWN_DEFSIGNALS) memset(p->sigactions, 0, sizeof(p->sigactions));

    struct spawn_request req = {.path = path, .args = &args,
                                .setctty = sa.flags & SPAWN_SETCTTY};
    struct thread *t;
    struct process *child = p;
    p = NULL;                           /* spawn_run() owns it now */
    r = spawn_run(child, &req, &t);
    if (r) goto out;
    inherit_scheduling(t);
    if (sa.flags & SPAWN_SETNICE) thread_set_priority(t, t->sclass, sa.nice);
    process_publish(child, t);
    if (sa.flags & SPAWN_SETSID) {
        child->sid = child->pgid = child->pid;
        child->ctty = NULL;
    } else if (sa.flags & SPAWN_SETPGID) {
        child->pgid = sa.pgid ? sa.pgid : child->pid;
    }
    int pid = child->pid;
    thread_wake(t);
    wait_event(&req.wait, req.done);
    r = req.result ? req.result : pid;
out:
    if (p) {
        release_resources(p);
        kfree(PX(p));
        kfree(p);
    }
    exec_args_free(&args);
    kfree(map);
    kfree(cwd);
    kfree(path);
    return r;
}

/* --- Identity ----------------------------------------------------------------------- */
SYSCALL0(getpid) { return current_proc->pid; }
SYSCALL0(getppid) { return current_proc->parent ? current_proc->parent->pid : 0; }
SYSCALL0(gettid) { return current->tid; }

/* A process by pid, 0 meaning the caller; NULL when there is none. */
static struct process *process_by_pid(int pid)
{
    if (pid < 0) return NULL;
    struct process *p = pid ? process_find(pid) : current_proc;
    return p == &kernel_process ? NULL : p;
}

SYSCALL2(setpgid, int, pid, int, pgid)
{
    struct process *me = current_proc, *p = process_by_pid(pid);
    if (pgid < 0) return -EINVAL;
    if (!p || p->zombie || (p != me && p->parent != me)) return -ESRCH;
    if (p->sid != me->sid || p->sid == p->pid) return -EPERM;
    if (p != me && PX(p)->did_exec) return -EACCES;
    if (!pgid) pgid = p->pid;
    if (pgid != p->pid && !group_in_session(pgid, p->sid)) return -EPERM;
    p->pgid = pgid;
    return 0;
}

SYSCALL1(getpgid, int, pid)
{
    struct process *p = process_by_pid(pid);
    return p ? p->pgid : -ESRCH;
}

SYSCALL0(setsid)
{
    struct process *me = current_proc, *p;
    /* A group leader would take its group along into the new session. */
    list_for_each(p, &process_list, all_node)
        if (p->pgid == me->pid) return -EPERM;
    me->sid = me->pgid = me->pid;
    me->ctty = NULL;
    return me->sid;
}

SYSCALL1(getsid, int, pid)
{
    struct process *p = process_by_pid(pid);
    return p ? p->sid : -ESRCH;
}

SYSCALL0(getuid) { return current_proc->cred.uid; }
SYSCALL0(geteuid) { return current_proc->cred.euid; }
SYSCALL0(getgid) { return current_proc->cred.gid; }
SYSCALL0(getegid) { return current_proc->cred.egid; }

SYSCALL1(setuid, u32, uid)
{
    struct cred *c = &current_proc->cred;
    if (uid == (u32)-1) return -EINVAL;
    if (cred_is_root(c)) c->uid = c->euid = c->suid = uid;      /* for good */
    else if (uid == c->uid || uid == c->suid) c->euid = uid;
    else return -EPERM;
    return 0;
}

SYSCALL1(setgid, u32, gid)
{
    struct cred *c = &current_proc->cred;
    if (gid == (u32)-1) return -EINVAL;
    if (cred_is_root(c)) c->gid = c->egid = c->sgid = gid;
    else if (gid == c->gid || gid == c->sgid) c->egid = gid;
    else return -EPERM;
    return 0;
}

SYSCALL2(getgroups, int, n, u32 __user *, list)
{
    const struct cred *c = &current_proc->cred;
    if (n < 0) return -EINVAL;
    if (n == 0) return c->ngroups;
    if ((u32)n < c->ngroups) return -EINVAL;
    if (c->ngroups && copy_to_user(list, c->groups, c->ngroups * sizeof(u32))) return -EFAULT;
    return c->ngroups;
}

SYSCALL2(setgroups, int, n, const u32 __user *, list)
{
    u32 groups[NGROUPS_MAX];
    if (!capable()) return -EPERM;
    if (n < 0 || n > NGROUPS_MAX) return -EINVAL;
    if (n && copy_from_user(groups, list, (size_t)n * sizeof(u32))) return -EFAULT;
    struct cred *c = &current_proc->cred;
    memcpy(c->groups, groups, (size_t)n * sizeof(u32));
    c->ngroups = (u32)n;
    return 0;
}

SYSCALL1(umask, u32, mask)
{
    u32 old = current_proc->umask;
    current_proc->umask = mask & 0777;
    return old;
}

/* --- Priorities ------------------------------------------------------------------------ */
SYSCALL3(setpriority, int, which, int, who, int, nice)
{
    const struct cred *c = &current_proc->cred;
    if (which != PRIO_PROCESS) return -EINVAL;
    struct process *p = process_by_pid(who);
    if (!p || p->zombie) return -ESRCH;
    nice = CLAMP(nice, PRIO_MIN, PRIO_MAX);
    if (!capable() && c->euid != p->cred.uid && c->euid != p->cred.euid) return -EPERM;
    irqflags_t flags = irq_save();
    struct thread *t;
    long r = 0;
    /* Only root may make anything more urgent than it is. */
    list_for_each(t, &p->threads, proc_node)
        if (nice < t->nice && !capable()) r = -EACCES;
    if (!r) list_for_each(t, &p->threads, proc_node) thread_set_priority(t, t->sclass, nice);
    irq_restore(flags);
    return r;
}

SYSCALL2(getpriority, int, which, int, who)
{
    if (which != PRIO_PROCESS) return -EINVAL;
    struct process *p = process_by_pid(who);
    if (!p || p->zombie || list_empty(&p->threads)) return -ESRCH;
    int nice = PRIO_MAX;
    struct thread *t;
    list_for_each(t, &p->threads, proc_node) nice = MIN(nice, (int)t->nice);
    return 20 - nice;
}

/* --- sysinfo --------------------------------------------------------------------------- */
static char thread_state_char(const struct thread *t)
{
    switch (t->state) {
    case THREAD_SLEEPING: return 'S';
    case THREAD_BLOCKED: return 'D';
    case THREAD_STOPPED: return 'T';
    default: return 'R';
    }
}

static void fill_proc(struct si_proc *si, const struct process *p)
{
    const struct thread *t;
    si->pid = p->pid;
    si->ppid = p->parent ? p->parent->pid : 0;
    si->pgid = p->pgid;
    si->sid = p->sid;
    si->uid = p->cred.euid;
    si->gid = p->cred.egid;
    strlcpy(si->name, p->name, sizeof(si->name));
    /* The most active thread decides: running, sleeping, waiting for I/O. */
    static const char order[] = "TDSR";
    const char *best = order;
    si->nice = list_empty(&p->threads) ? 0 : PRIO_MAX;
    list_for_each(t, &p->threads, proc_node) {
        const char *c = strchr(order, thread_state_char(t));
        if (c > best) best = c;
        si->nice = MIN(si->nice, t->nice);
    }
    si->state = p->zombie ? 'Z' : p->stopped ? 'T' : *best;
    si->threads = (u16)MIN(p->nthreads, 0xffffu);
    si->fds = p->files ? files_count(p->files) : 0;
    si->start_ns = p->start_ns;
    process_times(p, &si->user_ns, &si->system_ns);
    if (p->vm) {
        si->rss = (u64)p->vm->resident * PAGE_SIZE;
        si->vsize = (u64)p->vm->total * PAGE_SIZE;
        si->shared = (u64)p->vm->shared * PAGE_SIZE;
    }
    si->read_bytes = p->read_bytes;
    si->write_bytes = p->write_bytes;
    si->net_rx = p->net_rx;
    si->net_tx = p->net_tx;
    si->page_faults = p->page_faults;
}

static ssize_t info_procs(void *buf, size_t size, uintptr_t arg)
{
    (void)arg;
    struct si_proc *out = buf;
    size_t n = 0;
    irqflags_t flags = irq_save();
    for (struct process *p = &kernel_process; p; p = p == &kernel_process ? process_first()
                                                                         : process_next(p)) {
        if ((n + 1) * sizeof(*out) <= size) fill_proc(&out[n], p);
        n++;
    }
    irq_restore(flags);
    return (ssize_t)(n * sizeof(*out));
}

static ssize_t info_threads(void *buf, size_t size, uintptr_t arg)
{
    struct si_thread *out = buf;
    size_t n = 0;
    irqflags_t flags = irq_save();
    struct thread *t;
    list_for_each(t, &all_threads, all_node) {
        if (t->state == THREAD_DEAD || (arg && (uintptr_t)t->proc->pid != arg)) continue;
        if ((n + 1) * sizeof(*out) <= size) {
            struct si_thread *si = &out[n];
            si->tid = t->tid;
            si->pid = t->proc->pid;
            strlcpy(si->name, t->name, sizeof(si->name));
            si->state = thread_state_char(t);
            si->nice = t->nice;
            si->switches = t->switches;
            si->user_ns = t->user_ns;
            si->system_ns = t->system_ns;
        }
        n++;
    }
    irq_restore(flags);
    return (ssize_t)(n * sizeof(*out));
}

static int process_init(void)
{
    work_init(&free_work, free_processes);
    sysinfo_register(SYSINFO_PROCS, info_procs);
    return sysinfo_register(SYSINFO_THREADS, info_threads);
}
INITCALL_CORE(process_init);
