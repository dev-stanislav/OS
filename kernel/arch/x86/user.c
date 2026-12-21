/* User-mode register state: first frames, signal contexts, FPU, TLS. */
#include <arch/x86.h>
#include <kernel/arch.h>
#include <kernel/internal.h>
#include <kernel/mm.h>
#include <kernel/string.h>

/* Whatever the frame says, user code runs with user segments, interrupts on
 * and no I/O privilege. */
static void sanitize(struct trapframe *tf)
{
#ifdef __x86_64__
    tf->cs = SEL_UCODE;
    tf->ss = SEL_UDATA;
    tf->rflags = (tf->rflags & EFLAGS_USER_MASK) | EFLAGS_IF | 2;
    /* IRET to a non-canonical address faults in kernel mode. */
    if (tf->rip >= USER_END) tf->rip = 0;
#else
    tf->cs = SEL_UCODE;
    tf->ss = tf->ds = tf->es = SEL_UDATA;
    tf->fs = 0;
    tf->gs = SEL_UTLS;
    tf->eflags = (tf->eflags & EFLAGS_USER_MASK) | EFLAGS_IF | 2;
#endif
}

void arch_user_frame_init(struct trapframe *tf, vaddr_t entry, vaddr_t sp)
{
    memset(tf, 0, sizeof(*tf));
    TF_IP(tf) = entry;
    TF_SP(tf) = sp;
    sanitize(tf);
}

int arch_user_call(struct trapframe *tf, vaddr_t fn, vaddr_t sp, vaddr_t ret,
                   unsigned nargs, const uintptr_t *args)
{
    if (nargs > 3) return -EINVAL;
#ifdef __x86_64__
    /* At function entry rsp + 8 is a multiple of 16. */
    sp = ALIGN_DOWN(sp, 16) - 8;
    if (copy_to_user((void *)sp, &ret, sizeof(ret))) return -EFAULT;
    if (nargs > 0) tf->rdi = args[0];
    if (nargs > 1) tf->rsi = args[1];
    if (nargs > 2) tf->rdx = args[2];
    tf->rflags &= ~0x400ul;             /* the ABI wants DF clear */
#else
    /* Return address, then the arguments; esp + 4 is a multiple of 16. */
    uintptr_t block[4] = {ret, 0, 0, 0};
    for (unsigned i = 0; i < nargs; i++) block[i + 1] = args[i];
    sp = ALIGN_DOWN(sp - 16, 16) - 4;
    if (copy_to_user((void *)sp, block, sizeof(block))) return -EFAULT;
    tf->eflags &= ~0x400u;
#endif
    TF_IP(tf) = fn;
    TF_SP(tf) = sp;
    return 0;
}

void arch_enter_user(const struct trapframe *tf)
{
    /* The frame belongs at the very top of the kernel stack, where the
     * caller's own stack frames may be: go through a buffer and let
     * assembly move the stack pointer before the frame is written. */
    static struct trapframe frame;
    struct thread *t = current;
    if (!t->arch.fpu) panic("thread \"%s\" enters user mode without FPU state", t->name);
    irq_disable();
    frame = *tf;
    sanitize(&frame);
    vaddr_t top = ALIGN_DOWN(t->kstack + t->kstack_size, 16);
    t->tf = (struct trapframe *)(top - sizeof(frame));
    arch_user_start(t->tf, &frame);
}

void arch_sigcontext_save(struct arch_sigcontext *ctx, const struct trapframe *tf)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->regs = *tf;
    ctx->regs.vector = ctx->regs.error = 0;
#ifndef __x86_64__
    ctx->regs.__esp = 0;                /* a kernel stack address */
#endif
    fpu_save(ctx->fpu);
}

void arch_sigcontext_restore(struct trapframe *tf, const struct arch_sigcontext *ctx)
{
    static u8 image[512] __aligned(16);
    uintptr_t vector = tf->vector, error = tf->error;
#ifndef __x86_64__
    u32 kernel_esp = tf->__esp;
#endif
    *tf = ctx->regs;
    tf->vector = vector;
    tf->error = error;
#ifndef __x86_64__
    tf->__esp = kernel_esp;
#endif
    sanitize(tf);
    /* FXRSTOR faults on reserved MXCSR bits; the rest of the image cannot
     * harm the kernel.  Interrupts off: `image` is shared. */
    irqflags_t flags = irq_save();
    memcpy(image, ctx->fpu, sizeof(image));
    u32 mxcsr;
    memcpy(&mxcsr, image + 24, sizeof(mxcsr));
    mxcsr &= fpu_mxcsr_mask;
    memcpy(image + 24, &mxcsr, sizeof(mxcsr));
    fpu_restore(image);
    irq_restore(flags);
}

int arch_thread_user_init(struct thread *t, const struct thread *from)
{
    void *area = kmalloc(512);          /* kmalloc aligns to 16 bytes */
    if (!area) return -ENOMEM;
    if (from && from == current && from->arch.fpu) fpu_save(area);
    else if (from && from->arch.fpu) memcpy(area, from->arch.fpu, 512);
    else memcpy(area, fpu_default, 512);
    irqflags_t flags = irq_save();
    void *old = t->arch.fpu;
    t->arch.fpu = area;
    t->arch.tls_base = from ? from->arch.tls_base : 0;
    if (t == current) {                 /* e.g. a kernel thread becoming init */
        fpu_restore(area);
        arch_set_tls_base(t->arch.tls_base);
    }
    irq_restore(flags);
    kfree(old);
    return 0;
}

void arch_thread_user_reset(void)
{
    fpu_restore(fpu_default);
    arch_set_tls(current, 0);
}

void arch_set_tls(struct thread *t, uintptr_t base)
{
    irqflags_t flags = irq_save();
    t->arch.tls_base = base;
    if (t == current) {
        arch_set_tls_base(base);
#ifndef __x86_64__
        /* %gs is reloaded from the descriptor on the way out; make sure it
         * names the TLS segment even if the program cleared it. */
        if (t->tf && TF_FROM_USER(t->tf)) t->tf->gs = SEL_UTLS;
#endif
    }
    irq_restore(flags);
}
