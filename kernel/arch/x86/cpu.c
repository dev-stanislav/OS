/* CPU identification, descriptor tables and the FPU. */
#define LOG_CHANNEL "cpu"
#include <arch/x86.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>

struct cpu_info cpu_info;
pte_t pte_nx;
u8 smap_enabled;
u8 fpu_default[512] __aligned(16);      /* FXSAVE image of a fresh FPU */
u32 fpu_mxcsr_mask = 0xFFBF;

extern char boot_stack[], boot_stack_top[];
static u8 df_stack[8192] __aligned(16);

static void detect(void)
{
    u32 a, b, c, d, max, max_ext;
    cpuid(0, 0, &max, &b, &c, &d);
    memcpy(cpu_info.vendor, &b, 4);
    memcpy(cpu_info.vendor + 4, &d, 4);
    memcpy(cpu_info.vendor + 8, &c, 4);

    cpuid(1, 0, &a, &b, &c, &d);
    cpu_info.stepping = a & 15;
    cpu_info.model = (a >> 4) & 15;
    cpu_info.family = (a >> 8) & 15;
    if (cpu_info.family == 6 || cpu_info.family == 15)
        cpu_info.model |= ((a >> 16) & 15) << 4;
    if (cpu_info.family == 15) cpu_info.family += (a >> 20) & 0xff;
    static const struct { u8 bit; u32 feature; } edx_bits[] = {
        {0, CPU_FPU}, {4, CPU_TSC}, {5, CPU_MSR}, {6, CPU_PAE}, {9, CPU_APIC},
        {11, CPU_SEP}, {13, CPU_PGE}, {16, CPU_PAT}, {24, CPU_FXSR}, {25, CPU_SSE},
        {26, CPU_SSE2}};
    u32 features = 0;
    for (unsigned i = 0; i < ARRAY_SIZE(edx_bits); i++)
        if (d & BIT(edx_bits[i].bit)) features |= edx_bits[i].feature;
    if (c & BIT(30)) features |= CPU_RDRAND;
    if (c & BIT(31)) features |= CPU_HYPERVISOR;
    if (max >= 7) {
        cpuid(7, 0, &a, &b, &c, &d);
        if (b & BIT(7)) features |= CPU_SMEP;
        if (b & BIT(20)) features |= CPU_SMAP;
    }
    cpuid(0x80000000, 0, &max_ext, &b, &c, &d);
    if (max_ext >= 0x80000001) {
        cpuid(0x80000001, 0, &a, &b, &c, &d);
        if (d & BIT(20)) features |= CPU_NX;
        if (d & BIT(29)) features |= CPU_LM;
    }
    if (max_ext >= 0x80000007) {
        cpuid(0x80000007, 0, &a, &b, &c, &d);
        if (d & BIT(8)) features |= CPU_INVARIANT_TSC;
    }
    if (max_ext >= 0x80000004) {
        u32 words[12];
        for (u32 i = 0; i < 3; i++)
            cpuid(0x80000002 + i, 0, &words[i * 4], &words[i * 4 + 1], &words[i * 4 + 2],
                  &words[i * 4 + 3]);
        const char *brand = (const char *)words;
        size_t skip = 0;
        while (skip < 47 && brand[skip] == ' ') skip++;
        memcpy(cpu_info.brand, brand + skip, 48 - skip);
    } else {
        strlcpy(cpu_info.brand, cpu_info.vendor, sizeof(cpu_info.brand));
    }
    cpu_info.features = features;
    /* boot.asm set EFER.NXE exactly when CPUID offers NX. */
    if (features & CPU_NX) pte_nx = PTE_NX;
}

/* --- GDT and TSS ------------------------------------------------------------ */
static u64 gdt_entry(u32 base, u32 limit, u8 access, u8 flags)
{
    return (limit & 0xffff) | ((u64)(base & 0xffffff) << 16) | ((u64)access << 40) |
           ((u64)((limit >> 16) & 15) << 48) | ((u64)(flags & 15) << 52) |
           ((u64)(base >> 24) << 56);
}
struct table_pointer {
    u16 limit;
    uintptr_t base;
} __packed;

#ifdef __x86_64__
struct tss {
    u32 reserved0;
    u64 rsp[3];
    u64 reserved1;
    u64 ist[7];
    u64 reserved2;
    u16 reserved3, iomap;
} __packed;
static struct tss tss;
static u64 gdt[7];
vaddr_t x64_syscall_stack;
extern void x64_syscall_entry(void);

static void syscall_init(void)
{
    u32 a, b, c, d;
    cpuid(0x80000001, 0, &a, &b, &c, &d);
    if (!(d & BIT(11))) return;
    x64_syscall_stack = tss.rsp[0];
    wrmsr(MSR_STAR, (u64)SEL_KCODE << 32);
    wrmsr(MSR_LSTAR, (uintptr_t)x64_syscall_entry);
    /* Mask IF, TF, DF, NT and AC before the first instruction. Use the
     * normal IRET path for return, including signal delivery and exec. */
    wrmsr(MSR_FMASK, EFLAGS_IF | BIT(8) | BIT(10) | BIT(14) | BIT(18));
    wrmsr(MSR_EFER, rdmsr(MSR_EFER) | 1);
}

static void gdt_init(void)
{
    gdt[1] = gdt_entry(0, 0xfffff, 0x9A, 0xA);          /* kernel code, long */
    gdt[2] = gdt_entry(0, 0xfffff, 0x92, 0xC);
    gdt[3] = gdt_entry(0, 0xfffff, 0xF2, 0xC);          /* user data */
    gdt[4] = gdt_entry(0, 0xfffff, 0xFA, 0xA);          /* user code, long */
    uintptr_t base = (uintptr_t)&tss;
    gdt[5] = gdt_entry((u32)base, sizeof(tss) - 1, 0x89, 0);
    gdt[6] = base >> 32;
    tss.rsp[0] = (uintptr_t)boot_stack_top;
    tss.ist[0] = (uintptr_t)df_stack + sizeof(df_stack);        /* IST1 */
    tss.iomap = sizeof(tss);

    struct table_pointer pointer = {sizeof(gdt) - 1, (uintptr_t)gdt};
    /* User data selectors in the data segment registers survive IRET to
     * ring 3, so the FS base (TLS) is never clobbered on the way out. */
    __asm__ volatile("lgdt %0\n"
                     "pushq %1\n"
                     "leaq 1f(%%rip), %%rax\n"
                     "pushq %%rax\n"
                     "lretq\n"
                     "1: movw %w2, %%ss\n"
                     "movw %w3, %%ds\n"
                     "movw %w3, %%es\n"
                     "movw %w3, %%fs\n"
                     "movw %w3, %%gs\n"
                     "ltr %w4"
                     : : "m"(pointer), "i"(SEL_KCODE), "r"(SEL_KDATA), "r"(SEL_UDATA),
                       "r"((u16)SEL_TSS) : "rax", "memory");
}
void trap_set_kernel_stack(vaddr_t top) { x64_syscall_stack = tss.rsp[0] = top; }
void arch_set_tls_base(uintptr_t base) { wrmsr(MSR_FS_BASE, base); }
#else
struct tss {
    u32 link, esp0, ss0, esp1, ss1, esp2, ss2, cr3, eip, eflags;
    u32 eax, ecx, edx, ebx, esp, ebp, esi, edi;
    u32 es, cs, ss, ds, fs, gs, ldt;
    u16 trap, iomap;
} __packed;
static struct tss tss, tss_df;
static u64 gdt[8];

/* A double fault usually means the kernel stack is gone, so the CPU switches
 * to this task (own stack, registers of the faulting code saved in `tss`). */
static void __noreturn double_fault_task(void)
{
    struct trapframe tf = {
        .edi = tss.edi, .esi = tss.esi, .ebp = tss.ebp, .ebx = tss.ebx, .edx = tss.edx,
        .ecx = tss.ecx, .eax = tss.eax, .vector = 8, .eip = tss.eip, .cs = tss.cs,
        .eflags = tss.eflags, .esp = tss.esp, .ss = tss.ss,
        .ds = tss.ds, .es = tss.es, .fs = tss.fs, .gs = tss.gs};
    trap_double_fault(&tf, tss.esp);
}

static void gdt_init(void)
{
    gdt[1] = gdt_entry(0, 0xfffff, 0x9A, 0xC);
    gdt[2] = gdt_entry(0, 0xfffff, 0x92, 0xC);
    gdt[3] = gdt_entry(0, 0xfffff, 0xFA, 0xC);          /* user code */
    gdt[4] = gdt_entry(0, 0xfffff, 0xF2, 0xC);          /* user data */
    gdt[5] = gdt_entry(0, 0xfffff, 0xF2, 0xC);          /* user TLS (%gs) */
    gdt[6] = gdt_entry((u32)&tss, sizeof(tss) - 1, 0x89, 0);
    gdt[7] = gdt_entry((u32)&tss_df, sizeof(tss_df) - 1, 0x89, 0);
    tss.ss0 = SEL_KDATA;
    tss.esp0 = (u32)boot_stack_top;
    tss.iomap = sizeof(tss);
    tss_df.cr3 = (u32)read_cr3();
    tss_df.eip = (u32)double_fault_task;
    tss_df.esp = (u32)df_stack + sizeof(df_stack) - 16;
    tss_df.eflags = 2;
    tss_df.cs = SEL_KCODE;
    tss_df.ss = tss_df.ds = tss_df.es = SEL_KDATA;
    tss_df.iomap = sizeof(tss_df);

    struct table_pointer pointer = {sizeof(gdt) - 1, (uintptr_t)gdt};
    __asm__ volatile("lgdt %0\n"
                     "ljmp %1, $1f\n"
                     "1: movw %w2, %%ds\n"
                     "movw %w2, %%es\n"
                     "movw %w2, %%ss\n"
                     "movw %w3, %%fs\n"
                     "movw %w3, %%gs\n"
                     "ltr %w4"
                     : : "m"(pointer), "i"(SEL_KCODE), "r"(SEL_KDATA), "r"(0),
                       "r"((u16)SEL_TSS) : "memory");
}
void trap_set_kernel_stack(vaddr_t top) { tss.esp0 = top; }
void arch_set_tls_base(uintptr_t base) { gdt[5] = gdt_entry(base, 0xfffff, 0xF2, 0xC); }
#endif

/* --- IDT ---------------------------------------------------------------------- */
#ifdef __x86_64__
struct idt_gate {
    u16 offset_low, selector;
    u8 ist, type;
    u16 offset_mid;
    u32 offset_high, zero;
} __packed;
#else
struct idt_gate {
    u16 offset_low, selector;
    u8 zero, type;
    u16 offset_high;
} __packed;
#endif
static struct idt_gate idt[256];

static void idt_set(unsigned vector, u8 type, u8 ist)
{
    uintptr_t handler = (uintptr_t)isr_table[vector];
    struct idt_gate *g = &idt[vector];
    g->offset_low = (u16)handler;
    g->selector = SEL_KCODE;
    g->type = type;
#ifdef __x86_64__
    g->ist = ist;
    g->offset_mid = (u16)(handler >> 16);
    g->offset_high = (u32)(handler >> 32);
#else
    (void)ist;
    g->offset_high = (u16)(handler >> 16);
#endif
}

static void idt_init(void)
{
    /* Interrupt gates everywhere: handlers start with interrupts off. */
    for (unsigned v = 0; v < 256; v++) idt_set(v, 0x8E, 0);
    idt_set(3, 0xEE, 0);                /* int3 and into are for users too */
    idt_set(4, 0xEE, 0);
    idt_set(VEC_SYSCALL, 0xEE, 0);
#ifdef __x86_64__
    idt_set(8, 0x8E, 1);
    /* An NMI or machine check can interrupt SYSCALL before the stack switch. */
    idt_set(2, 0x8E, 1);
    idt_set(18, 0x8E, 1);
#else
    idt[8] = (struct idt_gate){.selector = SEL_TSS_DF, .type = 0x85};   /* task gate */
#endif
    struct table_pointer pointer = {sizeof(idt) - 1, (uintptr_t)idt};
    __asm__ volatile("lidt %0" : : "m"(pointer));
}

static void fpu_init(void)
{
    if (!cpu_has(CPU_FXSR | CPU_SSE2))
        panic("this CPU has no FXSR/SSE2; MiniOS programs need both");
    write_cr0((read_cr0() & ~(uintptr_t)(CR0_EM | CR0_TS)) | CR0_MP | CR0_NE);
    write_cr4(read_cr4() | CR4_OSFXSR | CR4_OSXMMEXCPT);
    u32 mxcsr = 0x1F80;
    __asm__ volatile("fninit; ldmxcsr %0" : : "m"(mxcsr));
    fpu_save(fpu_default);
    u32 mask;
    memcpy(&mask, fpu_default + 28, sizeof(mask));
    if (mask) fpu_mxcsr_mask = mask;
}

void cpu_init(void)
{
    detect();
    gdt_init();
    idt_init();
#ifdef __x86_64__
    syscall_init();
#endif
    fpu_init();
    /* PAT entry 1 (PWT) becomes write combining; see ioremap(). */
    if (cpu_has(CPU_PAT | CPU_MSR)) wrmsr(MSR_PAT, 0x0007010600070106ull);
    if (cpu_has(CPU_SMEP)) write_cr4(read_cr4() | CR4_SMEP);
    if (cpu_has(CPU_SMAP)) {
        write_cr4(read_cr4() | CR4_SMAP);
        smap_enabled = 1;
    }
    kinfo("%s, family %u model %u stepping %u%s%s%s%s", cpu_info.brand, cpu_info.family,
          cpu_info.model, cpu_info.stepping, pte_nx ? ", NX" : "",
          cpu_has(CPU_SMEP) ? ", SMEP" : "", smap_enabled ? ", SMAP" : "",
          cpu_has(CPU_HYPERVISOR) ? ", virtual" : "");
}
