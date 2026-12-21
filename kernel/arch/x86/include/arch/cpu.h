/* CPU control shared by i686 and x86_64. */
#pragma once

#include <kernel/types.h>

typedef uintptr_t irqflags_t;

static inline irqflags_t irq_save(void)
{
    irqflags_t flags;
#ifdef __x86_64__
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
#else
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
#endif
    return flags;
}
static inline void irq_restore(irqflags_t flags)
{
    if (flags & 0x200) __asm__ volatile("sti" : : : "memory");
}
static inline bool irqs_enabled(void)
{
    irqflags_t flags;
#ifdef __x86_64__
    __asm__ volatile("pushfq; popq %0" : "=r"(flags));
#else
    __asm__ volatile("pushfl; popl %0" : "=r"(flags));
#endif
    return (flags & 0x200) != 0;
}
static inline void irq_enable(void) { __asm__ volatile("sti" : : : "memory"); }
static inline void irq_disable(void) { __asm__ volatile("cli" : : : "memory"); }
/* Atomically enable interrupts and wait for one. */
static inline void cpu_idle(void) { __asm__ volatile("sti; hlt" : : : "memory"); }
static inline void cpu_relax(void) { __asm__ volatile("pause"); }

static inline u64 rdtsc(void)
{
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}
static inline void cpuid(u32 leaf, u32 subleaf, u32 *a, u32 *b, u32 *c, u32 *d)
{
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(subleaf));
}
static inline u64 rdmsr(u32 msr)
{
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((u64)hi << 32) | lo;
}
static inline void wrmsr(u32 msr, u64 value)
{
    __asm__ volatile("wrmsr" : : "c"(msr), "a"((u32)value), "d"((u32)(value >> 32)));
}

/* Detected once at boot. */
enum cpu_feature {
    CPU_FPU = BIT(0), CPU_TSC = BIT(1), CPU_MSR = BIT(2), CPU_PAE = BIT(3),
    CPU_APIC = BIT(4), CPU_SEP = BIT(5), CPU_SSE = BIT(6), CPU_FXSR = BIT(7),
    CPU_NX = BIT(8), CPU_SSE2 = BIT(9), CPU_PGE = BIT(10), CPU_PAT = BIT(11),
    CPU_RDRAND = BIT(12), CPU_SMEP = BIT(13), CPU_SMAP = BIT(14),
    CPU_HYPERVISOR = BIT(15), CPU_INVARIANT_TSC = BIT(16), CPU_LM = BIT(17)
};
struct cpu_info {
    char vendor[13];
    char brand[49];
    u32 family, model, stepping;
    u32 features;               /* enum cpu_feature bits */
    u32 mhz;
};
extern struct cpu_info cpu_info;
static inline bool cpu_has(u32 feature) { return (cpu_info.features & feature) == feature; }
