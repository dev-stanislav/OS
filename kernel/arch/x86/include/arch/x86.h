/* Internals of the x86 port: descriptor tables, control registers, page
 * tables.  Only kernel/arch, kernel/mm and kernel/core include this. */
#pragma once

#include <arch/cpu.h>
#include <arch/thread.h>
#include <arch/vmspace.h>
#include <kernel/types.h>

/* --- Segment selectors --------------------------------------------------- */
#define SEL_KCODE 0x08
#define SEL_KDATA 0x10
#ifdef __x86_64__
#define SEL_UDATA 0x1B
#define SEL_UCODE 0x23
#define SEL_TSS 0x28
#else
#define SEL_UCODE 0x1B
#define SEL_UDATA 0x23
#define SEL_UTLS 0x2B           /* base = the thread's TLS pointer (%gs) */
#define SEL_TSS 0x30
#define SEL_TSS_DF 0x38         /* double faults run as a separate task */
#endif

#define VEC_IRQ0 32
#define VEC_SYSCALL 0x80
#ifdef __x86_64__
#define VEC_LINUX64 256         /* synthetic frame, never installed in the IDT */
#define MSR_STAR 0xC0000081
#define MSR_LSTAR 0xC0000082
#define MSR_FMASK 0xC0000084
#endif

/* EFLAGS bits a user program may own; everything else is forced. */
#define EFLAGS_IF 0x200
#define EFLAGS_USER_MASK 0x00240DD5     /* CF PF AF ZF SF TF DF OF AC ID */

#define CR0_MP BIT(1)
#define CR0_EM BIT(2)
#define CR0_TS BIT(3)
#define CR0_NE BIT(5)
#define CR0_WP BIT(16)
#define CR4_PGE BIT(7)
#define CR4_OSFXSR BIT(9)
#define CR4_OSXMMEXCPT BIT(10)
#define CR4_SMEP BIT(20)
#define CR4_SMAP BIT(21)

#define MSR_PAT 0x277
#define MSR_EFER 0xC0000080
#define MSR_FS_BASE 0xC0000100

#define X86_CR_ACCESSORS(n)                                                    \
    static inline uintptr_t read_cr##n(void)                                   \
    {                                                                          \
        uintptr_t v;                                                           \
        __asm__ volatile("mov %%cr" #n ", %0" : "=r"(v));                      \
        return v;                                                              \
    }                                                                          \
    static inline void write_cr##n(uintptr_t v)                                \
    {                                                                          \
        __asm__ volatile("mov %0, %%cr" #n : : "r"(v) : "memory");             \
    }
X86_CR_ACCESSORS(0)
X86_CR_ACCESSORS(2)
X86_CR_ACCESSORS(3)
X86_CR_ACCESSORS(4)

static inline void fpu_save(void *area) { __asm__ volatile("fxsave (%0)" : : "r"(area) : "memory"); }
static inline void fpu_restore(const void *area) { __asm__ volatile("fxrstor (%0)" : : "r"(area)); }

/* --- Page tables ----------------------------------------------------------
 * Both architectures use 64-bit entries: 3 levels with PAE, 4 in long mode.
 * Level 0 is the page table proper. */
typedef u64 pte_t;
#define PTE_P 0x001ull
#define PTE_W 0x002ull
#define PTE_U 0x004ull
#define PTE_PWT 0x008ull
#define PTE_PCD 0x010ull
#define PTE_A 0x020ull
#define PTE_D 0x040ull
#define PTE_PS 0x080ull         /* 2 MiB page (level 1) */
#define PTE_G 0x100ull
#define PTE_NONE 0x200ull       /* software: page kept but PROT_NONE */
#define PTE_NX (1ull << 63)
#define PTE_ADDR 0x000FFFFFFFFFF000ull
#define LARGE_PAGE (512 * 4096ul)
#ifdef __x86_64__
#define PT_LEVELS 4
#define PT_USER_TOP 256         /* root entries below this belong to users */
#else
#define PT_LEVELS 3
#define PT_USER_TOP 3
#endif

extern pte_t pte_nx;            /* PTE_NX when the CPU has it, else 0 */
extern struct arch_vmspace kernel_space;
extern paddr_t direct_map_end;  /* physical memory below this is mapped */

static inline unsigned pt_index(vaddr_t va, unsigned level)
{
    return (unsigned)(va >> (12 + 9 * level)) & 0x1ff;
}
/* The entry mapping `va`, or NULL.  With `create`, missing tables are
 * allocated (user tables when va is a user address) and large pages split. */
pte_t *pt_walk(struct arch_vmspace *space, vaddr_t va, bool create);
/* Kernel mappings: 0 or -ENOMEM.  `flags` are PTE bits besides PTE_P. */
int kmap_range(vaddr_t va, paddr_t pa, size_t size, pte_t flags);
void kunmap_range(vaddr_t va, size_t size);
void tlb_flush_page(vaddr_t va);
void tlb_flush_all(void);

int arch_vmspace_init(struct arch_vmspace *space);
void arch_vmspace_destroy(struct arch_vmspace *space);  /* frees user tables */
void arch_vmspace_load(struct arch_vmspace *space);     /* NULL: kernel only */
struct arch_vmspace *arch_vmspace_loaded(void);

/* --- Boot order (see kmain) ------------------------------------------------ */
void cpu_init(void);            /* features, GDT, IDT, FPU */
void paging_init(void);         /* final kernel mappings; needs page_alloc */
void pic_init(void);
void serial_init(void);
void serial_write(const char *text, size_t n);
void trap_set_kernel_stack(vaddr_t top);
void arch_set_tls_base(uintptr_t base);

/* Exception table: a fault at `fault` continues at `fixup`. */
struct extable_entry {
    uintptr_t fault, fixup;
};
uintptr_t extable_find(uintptr_t ip);

/* Low-level user access (usercopy.asm): bytes NOT copied / cleared. */
extern u8 smap_enabled;
size_t arch_user_copy(void *dst, const void *src, size_t n);
size_t arch_user_clear(void *dst, size_t n);
/* Length without NUL, `max` when there is none, -1 on a fault. */
ssize_t arch_user_strncpy(char *dst, const char *src, size_t max);

/* Context switch (switch.asm). */
void arch_switch(struct arch_thread *prev, struct arch_thread *next);
void arch_thread_entry(void);
/* Copy `src` to `frame` (top of the kernel stack) and leave through it. */
void arch_user_start(struct trapframe *frame, const struct trapframe *src) __noreturn;
void trap_user_return(struct trapframe *tf);
extern void (*const isr_table[256])(void);
void trap_double_fault(struct trapframe *tf, uintptr_t sp) __noreturn;
extern u8 fpu_default[512];
extern u32 fpu_mxcsr_mask;
