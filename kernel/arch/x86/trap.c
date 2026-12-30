/* Exceptions, interrupts and system calls arrive here from isr.asm. */
#define LOG_CHANNEL "trap"
#include <arch/x86.h>
#include <kernel/arch.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#ifdef __x86_64__
#include <kernel/linux64.h>
#endif
#include <kernel/process.h>
#include <kernel/vm.h>

u64 stat_interrupts, stat_syscalls, stat_page_faults;
extern const struct extable_entry __extable_start[], __extable_end[];

static const char *const exception_names[32] = {
    "divide error", "debug exception", "non-maskable interrupt", "breakpoint",
    "overflow", "bound range exceeded", "invalid opcode", "device not available",
    "double fault", "coprocessor segment overrun", "invalid TSS", "segment not present",
    "stack segment fault", "general protection fault", "page fault", "reserved exception",
    "x87 floating point error", "alignment check", "machine check",
    "SIMD floating point error", "virtualization exception", "control protection exception"};

/* Signal and si_code for exceptions raised by user code. */
static const struct { u8 sig, code; } user_faults[32] = {
    [0] = {SIGFPE, FAULT_FPE_INTDIV}, [1] = {SIGTRAP, FAULT_TRAP_TRACE},
    [3] = {SIGTRAP, FAULT_TRAP_BRKPT}, [4] = {SIGSEGV, FAULT_SEGV_ACCERR},
    [5] = {SIGSEGV, FAULT_SEGV_ACCERR}, [6] = {SIGILL, FAULT_ILL_ILLOPN},
    [7] = {SIGILL, FAULT_ILL_ILLOPN}, [10] = {SIGSEGV, FAULT_SEGV_ACCERR},
    [11] = {SIGBUS, FAULT_BUS_ADRERR}, [12] = {SIGSEGV, FAULT_SEGV_ACCERR},
    [13] = {SIGSEGV, FAULT_SEGV_ACCERR}, [16] = {SIGFPE, FAULT_FPE_FLTINV},
    [17] = {SIGBUS, FAULT_BUS_ADRALN}, [19] = {SIGFPE, FAULT_FPE_FLTINV}};

/* Fallbacks until the process subsystem is linked in. */
__weak void signal_fault(int sig, int code, uintptr_t address, struct trapframe *tf)
{
    panic_with_frame(tf, "signal %d (code %d, address %p) for user code, but there is no "
                     "signal support", sig, code, (void *)address);
}
__weak void signal_deliver(struct trapframe *tf) { (void)tf; }

uintptr_t extable_find(uintptr_t ip)
{
    for (const struct extable_entry *e = __extable_start; e < __extable_end; e++)
        if (e->fault == ip) return e->fixup;
    return 0;
}

void trap_dump_frame(const struct trapframe *tf)
{
#ifdef __x86_64__
    panic_printf("rip %016lx  rsp %016lx  rflags %08lx  cs %02lx  error %lx", tf->rip, tf->rsp,
                 tf->rflags, tf->cs, tf->error);
    panic_printf("rax %016lx  rbx %016lx  rcx %016lx  rdx %016lx", tf->rax, tf->rbx, tf->rcx,
                 tf->rdx);
    panic_printf("rsi %016lx  rdi %016lx  rbp %016lx  r8  %016lx", tf->rsi, tf->rdi, tf->rbp,
                 tf->r8);
    panic_printf("r9  %016lx  r10 %016lx  r11 %016lx  r12 %016lx", tf->r9, tf->r10, tf->r11,
                 tf->r12);
    panic_printf("r13 %016lx  r14 %016lx  r15 %016lx", tf->r13, tf->r14, tf->r15);
#else
    /* Without a privilege change the CPU pushes no stack pointer: the
     * interrupted stack starts where the frame ends. */
    u32 esp = TF_FROM_USER(tf) || tf->vector == 8 ? tf->esp : (u32)&tf->esp;
    panic_printf("eip %08x  esp %08x  eflags %08x  cs %02x  error %x", tf->eip, esp, tf->eflags,
                 tf->cs, tf->error);
    panic_printf("eax %08x  ebx %08x  ecx %08x  edx %08x", tf->eax, tf->ebx, tf->ecx, tf->edx);
    panic_printf("esi %08x  edi %08x  ebp %08x  ds %02x  es %02x  fs %02x  gs %02x", tf->esi,
                 tf->edi, tf->ebp, tf->ds & 0xffff, tf->es & 0xffff, tf->fs & 0xffff,
                 tf->gs & 0xffff);
#endif
}

/* Did the stack pointer (or a fault address) run into the guard page below
 * the current thread's kernel stack? */
static bool stack_overflowed(uintptr_t address)
{
    return current && current->kstack && address < current->kstack + 256 &&
           address >= current->kstack - 2 * PAGE_SIZE;
}

void trap_double_fault(struct trapframe *tf, uintptr_t sp)
{
    if (stack_overflowed(sp))
        panic_with_frame(tf, "kernel stack overflow in thread \"%s\" (double fault)",
                         current->name);
    panic_with_frame(tf, "double fault");
}

static void page_fault(struct trapframe *tf)
{
    uintptr_t address = read_cr2();
    u32 error = (u32)tf->error;         /* 1 present, 2 write, 4 user, 8 reserved, 16 fetch */
    u32 access = error & 2 ? VM_ACCESS_WRITE : error & 16 ? VM_ACCESS_EXEC : VM_ACCESS_READ;
    struct vmspace *vm = current ? current->proc->vm : NULL;
    stat_page_faults++;

    if (TF_FROM_USER(tf)) {
        irq_enable();
        current->proc->page_faults++;
        int r = vm && !(error & 8) ? vm_fault(vm, address, access) : -EFAULT;
        if (r == -ENOMEM) signal_fault(SIGKILL, 0, address, tf);
        else if (r == -EIO) signal_fault(SIGBUS, FAULT_BUS_ADRERR, address, tf);
        else if (r) signal_fault(SIGSEGV, error & 1 ? FAULT_SEGV_ACCERR : FAULT_SEGV_MAPERR,
                                 address, tf);
        return;
    }

    /* The only tolerated kernel fault: the user-copy routines touching a
     * user address.  Fault the page in, or make the routine fail. */
    uintptr_t fixup = extable_find(TF_IP(tf));
    if (fixup && address < USER_END) {
        if (vm && !(error & 8) && !in_interrupt()) {
#ifdef __x86_64__
            bool irqs = tf->rflags & EFLAGS_IF;
#else
            bool irqs = tf->eflags & EFLAGS_IF;
#endif
            if (irqs) irq_enable();
            int r = vm_fault(vm, address, access);
            irq_disable();
            if (r == 0) return;
        }
        TF_IP(tf) = fixup;
        return;
    }
    if (stack_overflowed(address))
        panic_with_frame(tf, "kernel stack overflow in thread \"%s\"", current->name);
    panic_with_frame(tf, "page fault in kernel mode: %s%s address %p%s",
                     error & 16 ? "executing" : error & 2 ? "writing" : "reading",
                     error & 1 ? " protected" : "", (void *)address,
                     address < PAGE_SIZE ? " (NULL pointer)" : "");
}

static void exception(struct trapframe *tf)
{
    unsigned vector = (unsigned)tf->vector;
    if (vector == 14) {
        page_fault(tf);
        return;
    }
#ifdef __x86_64__
    if (vector == 8) trap_double_fault(tf, tf->rsp);
#endif
    if (TF_FROM_USER(tf) && user_faults[vector].sig) {
        irq_enable();
        signal_fault(user_faults[vector].sig, user_faults[vector].code, TF_IP(tf), tf);
        return;
    }
    /* A user-copy routine given a non-canonical address faults with #GP. */
    uintptr_t fixup = vector == 13 ? extable_find(TF_IP(tf)) : 0;
    if (fixup) {
        TF_IP(tf) = fixup;
        return;
    }
    panic_with_frame(tf, "%s in %s mode", exception_names[vector] ?: "unknown exception",
                     TF_FROM_USER(tf) ? "user" : "kernel");
}

static void syscall(struct trapframe *tf)
{
    uintptr_t nr = TF_RET(tf);
    long result = -ENOSYS;
    stat_syscalls++;
    current->in_syscall = true;
    irq_enable();
#ifdef __x86_64__
    if (tf->vector == VEC_LINUX64) {
        result = linux64_syscall(tf);
    } else
#endif
    if (nr < MINIOS_SYSCALL_MAX && syscall_table[nr]) {
        /* The vector/error slots are free in a system call frame: remember
         * the number, signal_deliver() needs it to restart the call. */
        tf->error = nr + 1;
#ifdef __x86_64__
        result = syscall_table[nr](tf->rdi, tf->rsi, tf->rdx, tf->r10, tf->r8, tf->r9);
#else
        result = syscall_table[nr](tf->ebx, tf->ecx, tf->edx, tf->esi, tf->edi, tf->ebp);
#endif
    }
    irq_disable();
    current->in_syscall = false;
    /* The handler may have replaced the frame (exec, sigreturn): it then
     * returns the value that belongs into the result register. */
    TF_RET(tf) = (uintptr_t)result;
}

/* Work to do before going back to user code: let others run, deliver
 * signals.  Returns with interrupts off. */
void trap_user_return(struct trapframe *tf)
{
    for (;;) {
        irq_enable();
        if (current->need_resched) schedule();
        signal_deliver(tf);
        irq_disable();
        if (!current->need_resched) break;
    }
#ifdef __x86_64__
    /* IRET to a non-canonical address would fault in kernel mode; such a
     * frame (a bad signal handler, say) faults at address 0 in user mode. */
    if (unlikely(tf->rip >= USER_END)) tf->rip = 0;
    if (unlikely(tf->rsp >= USER_END)) tf->rsp = 0;
#endif
    sched_leave_kernel();
}

void trap_dispatch(struct trapframe *tf)
{
    unsigned vector = (unsigned)tf->vector;
    bool user = TF_FROM_USER(tf);
    if (user) {
        sched_enter_kernel();
        current->tf = tf;
    }
    if (vector >= VEC_IRQ0 && vector < VEC_IRQ0 + 16) {
        irq_dispatch(vector - VEC_IRQ0);
#ifdef __x86_64__
    } else if (vector == VEC_LINUX64 && user) {
        tf->rflags = (tf->rflags & EFLAGS_USER_MASK) | EFLAGS_IF | 2;
        syscall(tf);
#endif
    } else if (vector == VEC_SYSCALL && user) {
        syscall(tf);
    } else if (vector < 32) {
        exception(tf);
    } else {
        static unsigned reported;
        if (reported < 8 && ++reported)
            kwarn("unexpected interrupt vector %u", vector);
    }
    if (user) trap_user_return(tf);
}
