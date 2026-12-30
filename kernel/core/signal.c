/* Signals.
 *
 * Sending only marks the signal pending and wakes the threads that could
 * take it; it works from interrupt context (timers, terminals).  Everything
 * else happens in signal_deliver(), which the target thread itself runs on
 * every return to user mode: default actions, handler frames on the user
 * stack, stopping, and the restart of interrupted system calls.
 * Synchronous faults (signal_fault) never become pending: their frame is
 * built at once, or the process ends. */
#define LOG_CHANNEL "signal"
#include "proc.h"
#ifdef __x86_64__
#include <kernel/linux64.h>
#endif

#include <arch/x86.h>
#include <kernel/dev.h>
#include <kernel/log.h>
#include <kernel/string.h>

#define SIGBIT(sig) ((sigset_t)1 << ((sig) - 1))
#define SIGURG 23
#define SIGXCPU 24
#define SIGXFSZ 25
#define SIGSYS 31
#define UNBLOCKABLE (SIGBIT(SIGKILL) | SIGBIT(SIGSTOP))
#define STOP_SIGNALS (SIGBIT(SIGSTOP) | SIGBIT(SIGTSTP) | SIGBIT(SIGTTIN) | SIGBIT(SIGTTOU))
/* SIGCONT continues when it is sent; delivering it does nothing more. */
#define DEFAULT_IGNORE (SIGBIT(SIGCHLD) | SIGBIT(SIGWINCH) | SIGBIT(SIGCONT) | SIGBIT(SIGURG))
/* Would dump core elsewhere; here they end the process with a log line. */
#define CRASH_SIGNALS (SIGBIT(SIGQUIT) | SIGBIT(SIGILL) | SIGBIT(SIGTRAP) | SIGBIT(SIGABRT) |  \
                       SIGBIT(SIGBUS) | SIGBIT(SIGFPE) | SIGBIT(SIGSEGV) | SIGBIT(SIGXCPU) | \
                       SIGBIT(SIGXFSZ) | SIGBIT(SIGSYS))
#ifdef __x86_64__
#define SA_ONSTACK 0x08000000
#else
#define SA_ONSTACK 0
#endif
#define SA_KNOWN (SA_ONSTACK | SA_SIGINFO | SA_RESTART | SA_NODEFER | SA_RESETHAND)
#define SI_USER 0
#define SI_KERNEL 0x80
#define SI_TKILL (-6)

/* System call arguments and the frame on the user stack. */
#ifdef __x86_64__
#define TF_ARG1(tf) ((tf)->rdi)
#define TF_ARG2(tf) ((tf)->rsi)
#define REDZONE 128             /* below rsp, owned by the interrupted code */
#define FRAME_AT_SP 0           /* frame address minus sp at sigreturn */
#else
#define TF_ARG1(tf) ((tf)->ebx)
#define TF_ARG2(tf) ((tf)->ecx)
#define REDZONE 0
#define FRAME_AT_SP 16          /* the three handler arguments and padding */
#endif
#define SYSCALL_INSN 2          /* bytes of "int 0x80" */

struct sigframe {
    u64 magic;                  /* process cookie ^ address of the frame */
    sigset_t mask;              /* restored by sigreturn */
    struct siginfo_min info;
    struct arch_sigcontext ctx;
};

const char *signal_name(int sig)
{
    static const char *const names[] = {
        [SIGHUP] = "SIGHUP", [SIGINT] = "SIGINT", [SIGQUIT] = "SIGQUIT", [SIGILL] = "SIGILL",
        [SIGTRAP] = "SIGTRAP", [SIGABRT] = "SIGABRT", [SIGBUS] = "SIGBUS", [SIGFPE] = "SIGFPE",
        [SIGKILL] = "SIGKILL", [SIGUSR1] = "SIGUSR1", [SIGSEGV] = "SIGSEGV",
        [SIGUSR2] = "SIGUSR2", [SIGPIPE] = "SIGPIPE", [SIGALRM] = "SIGALRM",
        [SIGTERM] = "SIGTERM", [SIGCHLD] = "SIGCHLD", [SIGCONT] = "SIGCONT",
        [SIGSTOP] = "SIGSTOP", [SIGTSTP] = "SIGTSTP", [SIGTTIN] = "SIGTTIN",
        [SIGTTOU] = "SIGTTOU", [SIGURG] = "SIGURG", [SIGXCPU] = "SIGXCPU",
        [SIGXFSZ] = "SIGXFSZ", [SIGWINCH] = "SIGWINCH", [SIGSYS] = "SIGSYS"};
    return sig > 0 && sig < (int)ARRAY_SIZE(names) && names[sig] ? names[sig] : "signal";
}

void signal_init_process(struct process *p)
{
    struct proc_ext *px = PX(p);
    random_bytes(&px->sigcookie, sizeof(px->sigcookie));
}

/* exec: handlers belong to the old program; what was ignored stays so. */
void signal_exec_reset(struct process *p)
{
    for (int i = 0; i < NSIG; i++) {
        bool ignored = p->sigactions[i].sa_handler == SIG_IGN;
        memset(&p->sigactions[i], 0, sizeof(p->sigactions[i]));
        if (ignored) p->sigactions[i].sa_handler = SIG_IGN;
    }
    signal_init_process(p);     /* frames of the old program are void */
}

/* --- Sending ---------------------------------------------------------------------- */
static bool sig_ignored(const struct process *p, int sig)
{
    sighandler_t handler = p->sigactions[sig - 1].sa_handler;
    return handler == SIG_IGN || (handler == SIG_DFL && (SIGBIT(sig) & DEFAULT_IGNORE));
}

static void discard(struct process *p, sigset_t set)
{
    struct thread *t;
    p->sig_pending &= ~set;
    list_for_each(t, &p->threads, proc_node) t->sig_pending &= ~set;
}

static int send(struct process *p, struct thread *t, int sig, const struct siginfo_min *info);

void signal_notify_parent(struct process *child)
{
    struct process *parent = child->parent;
    if (!parent) return;
    struct siginfo_min info = {SIGCHLD, SI_KERNEL, child->pid, child->cred.uid, 0};
    send(parent, NULL, SIGCHLD, &info);
    waitq_wake_all(&parent->child_wait);
}

/* Interrupts are off.  `t` == NULL: for the process, any thread may take it. */
static int send(struct process *p, struct thread *t, int sig, const struct siginfo_min *info)
{
    struct proc_ext *px = PX(p);
    if (sig < 0 || sig > NSIG) return -EINVAL;
    /* Kernel threads never return to user mode: a pending signal would
     * only poison their interruptible waits. */
    if (!px) return p == &kernel_process ? 0 : -EPERM;
    if (!sig || p->zombie || p->exiting) return 0;
    sigset_t bit = SIGBIT(sig);

    /* Continuing and stopping cancel each other the moment they are sent,
     * whatever the target does with the signal itself. */
    if (sig == SIGCONT || sig == SIGKILL) {
        discard(p, STOP_SIGNALS);
        if (p->stopped) {
            struct thread *each;
            p->stopped = false;
            list_for_each(each, &p->threads, proc_node)
                if (each->state == THREAD_STOPPED) thread_wake(each);
            if (sig == SIGCONT) {
                p->continued = true;
                signal_notify_parent(p);
            }
        }
    } else if (bit & STOP_SIGNALS) {
        discard(p, SIGBIT(SIGCONT));
    }
    /* Init gets only what it has a handler for: it cannot be killed or
     * stopped by mistake. */
    if (p == init_process && p->sigactions[sig - 1].sa_handler == SIG_DFL) return 0;
    if (sig_ignored(p, sig)) return 0;

    px->siginfo[sig - 1] = *info;
    if (t) {
        t->sig_pending |= bit;
        if (!(t->sig_mask & bit) && t->state == THREAD_SLEEPING) thread_wake(t);
    } else {
        struct thread *each;
        p->sig_pending |= bit;
        list_for_each(each, &p->threads, proc_node)
            if (!(each->sig_mask & bit) && each->state == THREAD_SLEEPING) thread_wake(each);
    }
    return 0;
}

static int send_kernel(struct process *p, struct thread *t, int sig)
{
    struct siginfo_min info = {sig, SI_KERNEL, 0, 0, 0};
    irqflags_t flags = irq_save();
    int r = send(p, t, sig, &info);
    irq_restore(flags);
    return r;
}
int signal_send_process(struct process *p, int sig) { return send_kernel(p, NULL, sig); }
int signal_send_thread(struct thread *t, int sig) { return send_kernel(t->proc, t, sig); }

int signal_send_pgrp(int pgid, int sig)
{
    struct siginfo_min info = {sig, SI_KERNEL, 0, 0, 0};
    struct process *p;
    int r = -ESRCH;
    if (pgid <= 0) return -ESRCH;
    irqflags_t flags = irq_save();
    list_for_each(p, &process_list, all_node)
        if (p->pgid == pgid && !p->zombie) {
            send(p, NULL, sig, &info);
            r = 0;
        }
    irq_restore(flags);
    return r;
}

void alarm_fired(struct ktimer *timer)
{
    struct process *p = container_of(timer, struct process, alarm);
    struct siginfo_min info = {SIGALRM, SI_KERNEL, 0, 0, 0};
    send(p, NULL, SIGALRM, &info);
    /* Never in the past: the timer code would call us again at once. */
    if (p->alarm_interval && !p->zombie)
        ktimer_start(timer, MAX(timer->deadline + p->alarm_interval,
                                ktime_ns() + NSEC_PER_SEC / HZ));
}

bool signal_pending(struct thread *t)
{
    return ((t->sig_pending | t->proc->sig_pending) & ~t->sig_mask) != 0 || thread_must_die(t);
}

/* --- Ending the process --------------------------------------------------------------- */
static const char *fault_reason(int sig, int code)
{
    switch (sig) {
    case SIGSEGV: return code == FAULT_SEGV_ACCERR ? "access not permitted" : "nothing mapped";
    case SIGBUS: return code == FAULT_BUS_ADRALN ? "misaligned access" : "mapped object unreadable";
    case SIGFPE: return code == FAULT_FPE_INTDIV ? "division by zero" : "floating point error";
    case SIGILL: return "illegal or privileged instruction";
    case SIGTRAP: return "breakpoint";
    case SIGKILL: return "out of memory";
    default: return "fault";
    }
}

void signal_kill_self(int sig, int code, uintptr_t address, bool have_address)
{
    struct process *p = current_proc;
    const struct trapframe *tf = current->tf;
    uintptr_t ip = tf ? TF_IP(tf) : 0;
    /* One line per crash, also when several threads run into it. */
    if (p->exiting) {
    } else if (have_address) {
        kwarn("%s[%d]: %s (%s) at address %p, ip %p", p->name, p->pid, signal_name(sig),
              fault_reason(sig, code), (void *)address, (void *)ip);
    } else if (SIGBIT(sig) & CRASH_SIGNALS) {
        kwarn("%s[%d]: killed by %s, ip %p", p->name, p->pid, signal_name(sig), (void *)ip);
    }
    process_exit(sig);
}

/* --- Handler frames ------------------------------------------------------------------- */
static int setup_frame(int sig, const struct sigaction *sa, const struct siginfo_min *info,
                       struct trapframe *tf, sigset_t saved_mask)
{
    struct sigframe frame;
    vaddr_t sp = TF_SP(tf);
#ifdef __x86_64__
    if ((sa->sa_flags & SA_ONSTACK) && current->altstack_size &&
        sp - current->altstack >= current->altstack_size)
        sp = current->altstack + current->altstack_size;
#endif
    if (sp < REDZONE + sizeof(frame) + PAGE_SIZE) return -EFAULT;
    vaddr_t at = ALIGN_DOWN(sp - REDZONE - sizeof(frame), 16);
    memset(&frame, 0, sizeof(frame));
    frame.magic = PX(current_proc)->sigcookie ^ at;
    frame.mask = saved_mask;
    frame.info = *info;
    arch_sigcontext_save(&frame.ctx, tf);
    if (copy_to_user((void *)at, &frame, sizeof(frame))) return -EFAULT;
    uintptr_t args[3] = {(uintptr_t)sig, at + offsetof(struct sigframe, info),
                         at + offsetof(struct sigframe, ctx)};
    return arch_user_call(tf, (vaddr_t)sa->sa_handler, at, (vaddr_t)sa->sa_restorer, 3, args);
}

static void enter_handler(struct thread *t, int sig, const struct sigaction *sa)
{
    t->sig_mask |= sa->sa_mask;
    if (!(sa->sa_flags & SA_NODEFER)) t->sig_mask |= SIGBIT(sig);
    t->sig_mask &= ~UNBLOCKABLE;
    if (sa->sa_flags & SA_RESETHAND)
        memset(&t->proc->sigactions[sig - 1], 0, sizeof(struct sigaction));
}

SYSCALL0(sigreturn)
{
    struct thread *t = current;
    struct trapframe *tf = t->tf;
    struct sigframe frame;
    vaddr_t at = TF_SP(tf) + FRAME_AT_SP;
    /* A frame that is not the one the kernel wrote there: the program's
     * stack is beyond repair. */
    if (copy_from_user(&frame, (void *)at, sizeof(frame)) ||
        frame.magic != (PX(t->proc)->sigcookie ^ at))
        signal_kill_self(SIGSEGV, FAULT_SEGV_MAPERR, at, true);
    arch_sigcontext_restore(tf, &frame.ctx);
    t->sig_mask = frame.mask & ~UNBLOCKABLE;
    t->sig_restore_mask = false;
    tf->error = 0;              /* not the result of a system call to restart */
    return (long)TF_RET(tf);
}

/* --- Delivery ----------------------------------------------------------------------- */
/* The calls that continue as if nothing had happened when a handler with
 * SA_RESTART (or no handler at all) interrupted them. */
static bool restartable(uintptr_t nr)
{
    switch (nr) {
    case SYS_read: case SYS_write: case SYS_pread: case SYS_pwrite: case SYS_readv:
    case SYS_writev: case SYS_open: case SYS_ioctl: case SYS_flock: case SYS_fcntl:
    case SYS_fsync: case SYS_accept4: case SYS_recvfrom: case SYS_recvmsg: case SYS_sendto:
    case SYS_sendmsg: case SYS_waitpid:
        return true;
    default:
        return false;
    }
}

/* The frame may hold the result of an interrupted system call (the
 * dispatcher left the number in tf->error): decide once between restarting
 * and -EINTR. */
static void syscall_interrupted(struct trapframe *tf, bool handler, u32 sa_flags)
{
    if (tf->vector != VEC_SYSCALL || !tf->error) return;
    uintptr_t nr = tf->error - 1;
    bool restart;
    tf->error = 0;
    switch ((long)TF_RET(tf)) {
    case -EINTR:
        if (!restartable(nr)) return;
        restart = !handler || (sa_flags & SA_RESTART);
        break;
    case -ERESTARTSYS:
        restart = !handler || (sa_flags & SA_RESTART);
        break;
    case -ERESTARTNOHAND:
        restart = !handler;
        break;
    case -ERESTART_SLEEP:
        /* The remaining time is in the caller's second buffer, if any. */
        restart = !handler && TF_ARG2(tf);
        if (restart) TF_ARG1(tf) = TF_ARG2(tf);
        break;
    default:
        return;
    }
    if (restart) {
        TF_RET(tf) = nr;
        TF_IP(tf) -= SYSCALL_INSN;
    } else {
        TF_RET(tf) = (uintptr_t)-EINTR;
    }
}

static int dequeue(struct thread *t, struct siginfo_min *info)
{
    struct process *p = t->proc;
    irqflags_t flags = irq_save();
    sigset_t *set = &t->sig_pending, ready = *set & ~t->sig_mask;
    if (!ready) {
        set = &p->sig_pending;
        ready = *set & ~t->sig_mask;
    }
    int sig = 0;
    if (ready) {
        sig = ready & SIGBIT(SIGKILL) ? SIGKILL : __builtin_ctzll(ready) + 1;
        *set &= ~SIGBIT(sig);
        *info = PX(p)->siginfo[sig - 1];
        info->si_signo = sig;
    }
    irq_restore(flags);
    return sig;
}

static void stop_process(struct process *p, int sig)
{
    irqflags_t flags = irq_save();
    if (!p->stopped && !p->exiting) {
        p->stopped = true;
        p->stop_signal = sig;
        p->stop_reported = false;
        p->continued = false;
        signal_notify_parent(p);
    }
    irq_restore(flags);
}

/* Park the thread while its process is stopped.  The state is set before
 * the check, so a wake-up in between is not lost. */
static void stop_here(struct thread *t)
{
    irq_disable();
    t->state = THREAD_STOPPED;
    if (t->proc->stopped && !thread_must_die(t)) schedule();
    t->state = THREAD_RUNNING;
    irq_enable();
}

void signal_deliver(struct trapframe *tf)
{
    struct thread *t = current;
    struct process *p = t->proc;
    bool handled = false;
    if (!PX(p)) return;                 /* a made-up process of a kernel test */
again:
    for (;;) {
        struct siginfo_min info;
        if (thread_must_die(t)) thread_exit_user(0);
        if (p->stopped) {
            stop_here(t);
            continue;
        }
        if (!((t->sig_pending | p->sig_pending) & ~t->sig_mask)) break;
        int sig = dequeue(t, &info);
        if (!sig) break;
        struct sigaction sa = p->sigactions[sig - 1];
        if (sa.sa_handler == SIG_IGN) continue;
        if (sa.sa_handler == SIG_DFL) {
            if (SIGBIT(sig) & DEFAULT_IGNORE) continue;
            if (SIGBIT(sig) & STOP_SIGNALS) {
                /* A stop from the terminal means nothing to an orphaned
                 * group: nobody could ever continue it. */
                irqflags_t flags = irq_save();
                bool orphaned = sig != SIGSTOP && process_group_orphaned(p->pgid, NULL);
                irq_restore(flags);
                if (!orphaned) stop_process(p, sig);
                continue;
            }
            signal_kill_self(sig, info.si_code, info.si_addr, false);
        }
        syscall_interrupted(tf, true, sa.sa_flags);
        sigset_t saved = t->sig_restore_mask ? t->sig_saved_mask : t->sig_mask;
        t->sig_restore_mask = false;
        if (setup_frame(sig, &sa, &info, tf, saved))
            signal_kill_self(SIGSEGV, FAULT_SEGV_MAPERR, TF_SP(tf), true);
        enter_handler(t, sig, &sa);
        handled = true;
    }
    if (!handled && t->sig_restore_mask) {
        /* sigsuspend woke up for nothing it could handle. */
        t->sig_mask = t->sig_saved_mask;
        t->sig_restore_mask = false;
        goto again;
    }
    if (!handled) syscall_interrupted(tf, false, 0);
}

void signal_fault(int sig, int code, uintptr_t address, struct trapframe *tf)
{
    struct thread *t = current;
    struct process *p = t->proc;
    if (!PX(p))
        panic_with_frame(tf, "%s (code %d, address %p) in user code of \"%s\", which has no "
                         "signal state", signal_name(sig), code, (void *)address, p->name);
    struct sigaction sa = p->sigactions[sig - 1];
    bool catchable = sig != SIGKILL && sa.sa_handler != SIG_DFL && sa.sa_handler != SIG_IGN &&
                     !(t->sig_mask & SIGBIT(sig)) && !thread_must_die(t);
    if (catchable) {
        struct siginfo_min info = {sig, code, 0, 0, address};
        if (!setup_frame(sig, &sa, &info, tf, t->sig_mask)) {
            enter_handler(t, sig, &sa);
            return;
        }
    }
    /* Ignored, blocked or unhandled: the faulting instruction cannot
     * continue, so the process ends. */
    signal_kill_self(sig, code, address, true);
}

/* --- System calls ---------------------------------------------------------------------- */
static bool may_signal(const struct process *target, int sig)
{
    const struct cred *c = &current_proc->cred, *tc = &target->cred;
    if (cred_is_root(c)) return true;
    if (c->euid == tc->uid || c->euid == tc->suid || c->uid == tc->uid || c->uid == tc->suid)
        return true;
    return sig == SIGCONT && target->sid == current_proc->sid;
}

SYSCALL2(kill, int, pid, int, sig)
{
    struct process *me = current_proc, *p;
    struct siginfo_min info = {sig, SI_USER, me->pid, me->cred.uid, 0};
    if (sig < 0 || sig > NSIG) return -EINVAL;
    irqflags_t flags = irq_save();
    long r = -ESRCH;
    if (pid > 0) {
        p = process_find(pid);
        if (p && p != &kernel_process) r = may_signal(p, sig) ? send(p, NULL, sig, &info) : -EPERM;
    } else {
        /* 0: the caller's group; -1: everybody but init and the caller. */
        int pgid = pid == 0 ? me->pgid : -pid;
        list_for_each(p, &process_list, all_node) {
            if (pid == -1 ? (p == init_process || p == me) : p->pgid != pgid) continue;
            if (p->zombie) continue;
            if (!may_signal(p, sig)) {
                if (r == -ESRCH) r = -EPERM;
                continue;
            }
            send(p, NULL, sig, &info);
            r = 0;
        }
    }
    irq_restore(flags);
    return r;
}

SYSCALL2(tkill, int, tid, int, sig)
{
    struct process *me = current_proc;
    struct siginfo_min info = {sig, SI_TKILL, me->pid, me->cred.uid, 0};
    if (sig < 0 || sig > NSIG || tid <= 0) return -EINVAL;
    irqflags_t flags = irq_save();
    struct thread *t = thread_find(tid);
    long r = -ESRCH;
    if (t && PX(t->proc)) r = may_signal(t->proc, sig) ? send(t->proc, t, sig, &info) : -EPERM;
    irq_restore(flags);
    return r;
}

SYSCALL3(sigaction, int, sig, const struct sigaction __user *, uact,
         struct sigaction __user *, uold)
{
    struct process *p = current_proc;
    struct sigaction act, old;
    if (sig < 1 || sig > NSIG) return -EINVAL;
    if (uact) {
        if (sig == SIGKILL || sig == SIGSTOP) return -EINVAL;
        if (copy_from_user(&act, uact, sizeof(act))) return -EFAULT;
        act.sa_flags &= SA_KNOWN;
        act.sa_mask &= ~UNBLOCKABLE;
    }
    old = p->sigactions[sig - 1];
    if (uold && copy_to_user(uold, &old, sizeof(old))) return -EFAULT;
    if (uact) {
        irqflags_t flags = irq_save();
        p->sigactions[sig - 1] = act;
        if (sig_ignored(p, sig)) discard(p, SIGBIT(sig));
        irq_restore(flags);
    }
    return 0;
}

#ifdef __x86_64__
/* The Linux syscall layout has restorer before mask. The restorer hands
 * control back to our existing checked sigreturn implementation. */
long linux64_sigaction(int sig, uintptr_t action, uintptr_t old, size_t size)
{
    struct linux_action {
        sighandler_t handler;
        unsigned long flags;
        void (*restore)(void);
        sigset_t mask;
    } in;
    if (size != 8 || sig < 1 || sig > NSIG) return -EINVAL;
    if (action && (sig == SIGKILL || sig == SIGSTOP)) return -EINVAL;
    if (action && copy_from_user(&in, (void *)action, sizeof(in))) return -EFAULT;
    struct process *p = current_proc;
    if (old) {
        struct sigaction prev = p->sigactions[sig - 1];
        struct linux_action out = {prev.sa_handler, prev.sa_flags, prev.sa_restorer, prev.sa_mask};
        if (prev.sa_restorer) out.flags |= 0x04000000;  /* SA_RESTORER */
        if (copy_to_user((void *)old, &out, sizeof(out))) return -EFAULT;
    }
    if (action) {
        irqflags_t flags = irq_save();
        p->sigactions[sig - 1] = (struct sigaction){
            .sa_handler = in.handler, .sa_flags = (u32)in.flags & SA_KNOWN,
            .sa_restorer = in.restore, .sa_mask = in.mask & ~UNBLOCKABLE};
        if (sig_ignored(p, sig)) discard(p, SIGBIT(sig));
        irq_restore(flags);
    }
    return 0;
}
#endif

SYSCALL3(sigprocmask, int, how, const sigset_t __user *, uset, sigset_t __user *, uold)
{
    struct thread *t = current;
    sigset_t set, old = t->sig_mask;
    if (uset) {
        if (copy_from_user(&set, uset, sizeof(set))) return -EFAULT;
        if (how != SIG_BLOCK && how != SIG_UNBLOCK && how != SIG_SETMASK) return -EINVAL;
    }
    if (uold && copy_to_user(uold, &old, sizeof(old))) return -EFAULT;
    if (uset) {
        sigset_t mask = how == SIG_BLOCK ? old | set : how == SIG_UNBLOCK ? old & ~set : set;
        t->sig_mask = mask & ~UNBLOCKABLE;
    }
    return 0;
}

SYSCALL1(sigpending, sigset_t __user *, uset)
{
    struct thread *t = current;
    sigset_t set = (t->sig_pending | t->proc->sig_pending) & t->sig_mask;
    return copy_to_user(uset, &set, sizeof(set)) ? -EFAULT : 0;
}

SYSCALL1(sigsuspend, const sigset_t __user *, umask)
{
    struct thread *t = current;
    sigset_t mask;
    if (copy_from_user(&mask, umask, sizeof(mask))) return -EFAULT;
    t->sig_saved_mask = t->sig_mask;
    t->sig_mask = mask & ~UNBLOCKABLE;
    t->sig_restore_mask = true;         /* undone by signal_deliver() */
    while (!signal_pending(t)) thread_sleep_interruptible(WAIT_FOREVER);
    return -ERESTARTNOHAND;
}
