/* Interfaces between the files of the kernel core (kernel/core, kernel/mm,
 * kernel/arch).  Drivers and other subsystems use the public headers. */
#pragma once

#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/sched.h>
#include <kernel/syscall.h>
#include <kernel/types.h>

struct trapframe;

/* --- Boot information (arch/x86/multiboot.c) ------------------------------ */
#define BOOT_MEM_USABLE 1
struct boot_mem_region {
    paddr_t start, end;
    u32 type;                   /* BOOT_MEM_USABLE or the firmware's code */
};
extern struct boot_mem_region boot_mem[];
extern unsigned boot_mem_count;
void boot_info_parse(uintptr_t magic, uintptr_t info);

/* --- Log and panic --------------------------------------------------------- */
void log_emit(enum log_level level, const char *line, size_t n);
size_t log_tail(char *buf, size_t size, unsigned lines, u64 end);
u64 log_position(void);
void panic_printf(const char *fmt, ...) __printf(1, 2);
void trap_dump_frame(const struct trapframe *tf);       /* via panic_printf */
bool kernel_address_mapped(uintptr_t address, size_t size);

/* --- Memory ---------------------------------------------------------------- */
void page_init(void);           /* buddy allocator from the boot memory map */
void page_init_late(void);      /* memory above the boot direct map */
void heap_init(void);
u64 page_free_count(void);
extern u64 mm_page_table_pages, mm_stack_pages, mm_heap_bytes, mm_vmalloc_bytes;
extern u64 mm_alloc_count, mm_free_count;
bool vmalloc_owns(const void *ptr);
size_t vmalloc_size(const void *ptr);
struct page *page_table_alloc(void);
void page_table_free(struct page *page);
/* Kernel stacks: `size` mapped bytes with an unmapped page on each side. */
void *kstack_alloc(size_t size);
void kstack_free(void *stack);

/* --- Time -------------------------------------------------------------------- */
void time_init(void);
/* Hardware clock (arch): PIT tick, TSC or PIT clocksource, CMOS clock. */
struct ktm;
void clock_init(void (*tick)(void));
u64 clock_ns(void);
void clock_delay(u32 us);
const char *clock_name(void);
bool rtc_read(struct ktm *tm);
void rtc_write(const struct ktm *tm);

/* --- Scheduler ------------------------------------------------------------- */
void sched_init(void);          /* the caller becomes the idle thread */
void sched_tick(u64 now);
void sched_idle_loop(void) __noreturn;
void sched_enter_kernel(void);  /* accounting at the user/kernel boundary */
void sched_leave_kernel(void);
void sched_irq_time(u64 ns);
void work_init_late(void);
extern list_t all_threads;

/* --- Interrupts and system calls --------------------------------------------- */
void irq_dispatch(unsigned irq);
ssize_t irq_sysinfo(void *buf, size_t size, uintptr_t arg);     /* SYSINFO_IRQS */
extern u64 stat_interrupts, stat_syscalls, stat_page_faults;
extern const syscall_fn_t syscall_table[MINIOS_SYSCALL_MAX];
void random_init(void);
void random_irq_sample(unsigned irq);
/* Kinds of sysinfo(2) are 1..SYSINFO_KINDS-1; the last two are for tests. */
#define SYSINFO_KINDS 34
void sysinfo_unregister(int what);
