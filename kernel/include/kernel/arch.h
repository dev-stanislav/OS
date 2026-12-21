/* What the process subsystem (ELF loading, fork, exec, signals, system
 * calls) needs from the kernel core and the architecture.  Everything here
 * is the same on i686 and x86_64; only struct trapframe differs, and it is
 * accessed through TF_IP/TF_SP/TF_RET and the helpers below.
 *
 * Life of a user thread
 *   t = thread_create(proc, name, fn, arg);     kernel-mode start function
 *   arch_thread_user_init(t, parent or NULL);   FPU state, TLS base
 *   thread_wake(t);
 *   ... fn(arg) runs on t's kernel stack, builds a frame and calls
 *   arch_enter_user(&frame), which never returns.
 * From then on the thread enters the kernel through interrupts, exceptions
 * and int 0x80; current->tf points at its user registers.  On every return
 * to user mode the core calls schedule() when need_resched is set and then
 * signal_deliver(tf).
 *
 * fork:    copy *current->tf, set TF_RET(&copy) = 0 and let the child's
 *          start function pass it to arch_enter_user().
 * exec:    after the point of no return: assign the new address space to
 *          proc->vm, vm_activate() it, vmspace_put() the old one, call
 *          arch_thread_user_reset() and arch_user_frame_init(current->tf,
 *          entry, sp); the system call then returns into the new program.
 *          The dispatcher stores the handler's return value in the frame's
 *          result register, so sys_execve returns 0 and sys_sigreturn
 *          returns TF_RET(current->tf) after restoring the frame.
 * exit:    the last user of an address space may simply vmspace_put() it,
 *          also while it is active.  thread_exit() unlinks the thread from
 *          proc->threads; its stack and structure are freed later by the
 *          kernel, which never looks at t->proc again.  Do the process
 *          accounting (dead_user_ns, clear_tid, zombie state) before
 *          calling thread_exit().
 * stop:    set current->state = THREAD_STOPPED and call schedule();
 *          thread_wake() continues the thread. */
#pragma once

#include <arch/thread.h>
#include <kernel/sched.h>
#include <kernel/vm.h>

/* --- Threads ------------------------------------------------------------- */
/* A thread of `proc` that will run fn(arg) in kernel mode.  It is linked into
 * proc->threads (nthreads is incremented) and stays THREAD_NEW until
 * thread_wake().  Threads of user processes get tids 1, 2, 3...: use the tid
 * of a process's first thread as its pid.  Returns ERR_PTR(-ENOMEM). */
struct thread *thread_create(struct process *proc, const char *name, void (*fn)(void *),
                             void *arg);
/* NULL when gone.  Dead threads are freed by a kernel thread: the result
 * (like any thread pointer taken from a list) is valid until the caller
 * blocks. */
struct thread *thread_find(int tid);
extern list_t all_threads;              /* every thread, via all_node */

/* Give `t` (not yet started) user-mode state: an FPU save area and a TLS
 * base.  `from` == NULL: fresh FPU, no TLS.  `from` == current (fork,
 * thread_create): a copy of the caller's live FPU state and TLS base.
 * 0 or -ENOMEM. */
int arch_thread_user_init(struct thread *t, const struct thread *from);
/* exec: the calling thread gets a fresh FPU state and no TLS. */
void arch_thread_user_reset(void);
/* TLS pointer of a thread: %gs base on i686 (the user %gs selector always
 * refers to it), FS base on x86_64.  Takes effect at once for current. */
void arch_set_tls(struct thread *t, uintptr_t base);

/* --- User register frames ---------------------------------------------------- */
/* A frame that starts user code at `entry` with stack pointer `sp`: all
 * other registers zero, interrupts enabled. */
void arch_user_frame_init(struct trapframe *tf, vaddr_t entry, vaddr_t sp);
/* Arrange a C call fn(args...) in user mode that returns to `ret`: used for
 * thread start functions (ret = 0) and signal handlers (ret = sa_restorer).
 * `sp` is the first free address below which the callee may build its
 * stack; it is aligned as the ABI demands.  On i686 the arguments and the
 * return address are written to the user stack of the CURRENT address
 * space; on x86_64 the arguments travel in rdi, rsi, rdx.  At most three
 * arguments.  0 or -EFAULT. */
int arch_user_call(struct trapframe *tf, vaddr_t fn, vaddr_t sp, vaddr_t ret,
                   unsigned nargs, const uintptr_t *args);
/* Leave the kernel through a copy of `tf` placed on the current thread's
 * kernel stack (it becomes current->tf).  Segments and flags are forced to
 * user values, so a frame from an untrusted source is safe. */
void arch_enter_user(const struct trapframe *tf) __noreturn;

/* --- Signal frames --------------------------------------------------------------- */
/* Everything a signal handler may change and sigreturn restores.  Copy it to
 * and from the user stack as a block; the layout is part of the user ABI of
 * each architecture (ucontext). */
struct arch_sigcontext {
    struct trapframe regs;      /* kernel-only fields are zeroed */
    u8 fpu[512] __aligned(16);  /* FXSAVE image */
};
/* Capture the interrupted user state of the current thread. */
void arch_sigcontext_save(struct arch_sigcontext *ctx, const struct trapframe *tf);
/* Make `tf` and the FPU continue from `ctx`, which comes from user memory:
 * privileged bits are forced, so no validation by the caller is needed. */
void arch_sigcontext_restore(struct trapframe *tf, const struct arch_sigcontext *ctx);

/* --- Address spaces ----------------------------------------------------------------- */
/* Make `vm` the active address space of the CPU (NULL: kernel mappings
 * only).  The scheduler activates next->proc->vm on every switch; call this
 * after changing current->proc->vm. */
void vm_activate(struct vmspace *vm);

/* --- si_code values passed to signal_fault() (Linux numbering) ------------------ */
#define FAULT_SEGV_MAPERR 1     /* nothing mapped at the address */
#define FAULT_SEGV_ACCERR 2     /* mapped, but not for this access */
#define FAULT_BUS_ADRALN 1
#define FAULT_BUS_ADRERR 2      /* file mapping could not be read */
#define FAULT_FPE_INTDIV 1
#define FAULT_FPE_FLTINV 7
#define FAULT_ILL_ILLOPN 2
#define FAULT_TRAP_BRKPT 1
#define FAULT_TRAP_TRACE 2
