/* Command line, log, random numbers, system calls and sysinfo. */
#include <arch/cpu.h>
#include <kernel/arch.h>
#include <kernel/dev.h>
#include <kernel/init.h>
#include <kernel/internal.h>
#include <kernel/ktest.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/process.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>
#include <kernel/vm.h>

KTEST(cmdline_options)
{
    char buf[64], tiny[3];
    KEXPECT(cmdline_has("ktest"));              /* how we got here */
    KEXPECT(!cmdline_has("ktes") && !cmdline_has("test") && !cmdline_has("ktest="));
    KEXPECT(!cmdline_has("no-such-option"));
    KEXPECT(strstr(cmdline_get(), "ktest") != NULL);
    KEXPECT(!cmdline_value("no-such-option", buf, sizeof(buf)));
    if (cmdline_value("panic", buf, sizeof(buf))) {
        KEXPECT(!strcmp(buf, "exit"));
        KEXPECT(cmdline_value("panic", tiny, sizeof(tiny)));
        KEXPECT(!strcmp(tiny, "ex"));           /* truncated, terminated */
        KEXPECT(!cmdline_value("pan", buf, sizeof(buf)));
        KEXPECT(!cmdline_value("panic", buf, 0));
    }
}

static volatile unsigned sink_lines;
static volatile enum log_level sink_level;
static volatile bool sink_active;
static char sink_text[128];
static void test_sink(enum log_level level, const char *line, size_t n)
{
    if (!sink_active) return;
    sink_lines++;
    sink_level = level;
    memcpy(sink_text, line, MIN(n, sizeof(sink_text) - 1));
    sink_text[MIN(n, sizeof(sink_text) - 1)] = 0;
}

KTEST(log_ring_and_sinks)
{
    char *copy = kmalloc(300 * 1024);
    KEXPECT(copy != NULL);
    klog(LOG_INFO, "ktest", "marker %d %s", 4711, "first");
    size_t size = log_size();
    KEXPECT(size > 0 && size <= 256 * 1024);
    size_t n = log_read(copy, 300 * 1024);
    KEXPECT_EQ(n, size);
    copy[n] = 0;
    const char *line = strstr(copy, "ktest: marker 4711 first\n");
    KEXPECT(line != NULL);
    KEXPECT(line[-2] == ']' && line[-1] == ' ');        /* "[    1.234567] " */
    KEXPECT(copy[0] == '[' && copy[n - 1] == '\n');
    /* A short buffer gets the oldest part. */
    char head[40];
    KEXPECT_EQ(log_read(head, sizeof(head)), sizeof(head));
    KEXPECT(!memcmp(head, copy, sizeof(head)));

    /* Sinks see what the console level lets through; the ring keeps all. */
    sink_lines = 0;
    sink_active = true;
    log_register_sink(test_sink);
    log_register_sink(test_sink);               /* registering twice: once */
    log_set_console_level(LOG_WARN);
    klog(LOG_INFO, "ktest", "quiet line");
    KEXPECT_EQ(sink_lines, 0);
    klog(LOG_ERR, "ktest", "loud line %u", 7u);
    KEXPECT_EQ(sink_lines, 1);
    KEXPECT_EQ(sink_level, LOG_ERR);
    KEXPECT(strstr(sink_text, "ktest: loud line 7\n") != NULL);
    log_set_console_level(LOG_DEBUG);
    klog(LOG_DEBUG, "ktest", "%s", "debug line");
    KEXPECT_EQ(sink_lines, 2);
    /* Over-long lines are cut, not overflowed. */
    memset(copy, 'x', 2000);
    copy[2000] = 0;
    klog(LOG_INFO, "ktest", "%s", copy);
    KEXPECT_EQ(sink_lines, 3);
    sink_active = false;
    log_set_console_level(LOG_INFO);

    /* Fill the ring more than once: it keeps the newest lines and starts at
     * a line boundary. */
    log_set_console_level(LOG_PANIC);           /* spare the screen */
    for (unsigned i = 0; i < 6000; i++) klog(LOG_DEBUG, "ktest", "wrap %05u %060d", i, 0);
    log_set_console_level(LOG_INFO);
    size = log_size();
    KEXPECT(size > 200 * 1024 && size <= 256 * 1024);
    n = log_read(copy, 300 * 1024);
    copy[n] = 0;
    KEXPECT(copy[0] == '[' && copy[n - 1] == '\n');
    KEXPECT(strstr(copy, "wrap 05999 ") != NULL);
    KEXPECT(strstr(copy, "wrap 00000 ") == NULL);
    KEXPECT(strstr(copy, "marker 4711") == NULL);
    kfree(copy);
}

KTEST(random_generator)
{
    u8 a[4096], b[sizeof(a)];
    random_bytes(a, sizeof(a));
    random_bytes(b, sizeof(b));
    KEXPECT(memcmp(a, b, sizeof(a)) != 0);
    /* About half of the bits are set, and no byte value dominates. */
    unsigned ones = 0, histogram[256] = {0};
    for (unsigned i = 0; i < sizeof(a); i++) {
        ones += (unsigned)__builtin_popcount(a[i]);
        histogram[a[i]]++;
    }
    KEXPECT(ones > 4096 * 4 - 800 && ones < 4096 * 4 + 800);
    for (unsigned i = 0; i < 256; i++) KEXPECT(histogram[i] < 64);
    /* Odd lengths, including none, stay inside the buffer. */
    memset(b, 0xCC, sizeof(b));
    random_bytes(b + 1, 0);
    random_bytes(b + 1, 67);
    KEXPECT(b[0] == 0xCC && b[68] == 0xCC);
    u32 x = random_u32(), y = random_u32(), z = random_u32();
    KEXPECT(x != y || y != z);
    /* Callable from interrupt context and with interrupts off. */
    irqflags_t flags = irq_save();
    random_add_entropy("ktest", 5, 0);
    random_add_entropy(a, sizeof(a), 100);
    u32 w = random_u32();
    irq_restore(flags);
    KEXPECT(w != x || w != y);
}

KTEST(syscall_table_is_complete)
{
#define X(number, name)                                                        \
    KEXPECT(number < MINIOS_SYSCALL_MAX && syscall_table[number] == sys_##name);
    MINIOS_SYSCALL_LIST(X)
#undef X
    /* Gaps in the numbering have no handler: the dispatcher answers ENOSYS. */
    KEXPECT(syscall_table[41] == NULL && syscall_table[159] == NULL);
    KEXPECT_EQ(syscall_table[SYS_ping](0, 0, 0, 0, 0, 0), SYS_PING_MAGIC);
}

#define TEST_KIND (SYSINFO_KINDS - 1)

static ssize_t fake_provider(void *buf, size_t size, uintptr_t arg)
{
    /* Three 8-byte records, as many whole ones as fit. */
    for (size_t i = 0; i < 3 && (i + 1) * 8 <= size; i++) memset((u8 *)buf + i * 8, (int)(arg + i), 8);
    return 24;
}

KTEST(sysinfo_providers)
{
    KEXPECT_EQ(sysinfo_register(0, fake_provider), -EINVAL);
    KEXPECT_EQ(sysinfo_register(999, fake_provider), -EINVAL);
    KEXPECT_EQ(sysinfo_register(TEST_KIND, NULL), -EINVAL);
    KEXPECT_EQ(sysinfo_register(SYSINFO_SYSTEM, fake_provider), -EBUSY);
    KEXPECT_EQ(sysinfo_register(TEST_KIND, fake_provider), 0);

    struct vmspace *vm = vmspace_create();
    KEXPECT(!IS_ERR(vm));
    kernel_process.vm = vm;
    vm_activate(vm);
    vaddr_t user = 0x20000000;
    int error = vm_map_anon(vm, &user, 4 * PAGE_SIZE, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_FIXED);
    struct si_system sys;
    struct si_memory mem;
    struct si_cpu cpu;
    char line[256];
    u8 records[32];
    long r_sys = sys_sysinfo(SYSINFO_SYSTEM, user, sizeof(sys), 0, 0, 0);
    int c_sys = copy_from_user(&sys, (void *)user, sizeof(sys));
    long r_mem = sys_sysinfo(SYSINFO_MEMORY, user, sizeof(mem), 0, 0, 0);
    int c_mem = copy_from_user(&mem, (void *)user, sizeof(mem));
    long r_cpu = sys_sysinfo(SYSINFO_CPU, user, sizeof(cpu), 0, 0, 0);
    int c_cpu = copy_from_user(&cpu, (void *)user, sizeof(cpu));
    long r_size = sys_sysinfo(SYSINFO_CMDLINE, 0, 0, 0, 0, 0);     /* size query */
    long r_line = sys_sysinfo(SYSINFO_CMDLINE, user, sizeof(line), 0, 0, 0);
    int c_line = copy_from_user(line, (void *)user, sizeof(line));
    long r_irqs = sys_sysinfo(SYSINFO_IRQS, 0, 0, 0, 0, 0);
    /* A buffer for two and a half records receives two; the rest is zero. */
    memset(records, 0xEE, sizeof(records));
    (void)copy_to_user((void *)user, records, sizeof(records));
    long r_part = sys_sysinfo(TEST_KIND, user, 20, 0x40, 0, 0);
    int c_part = copy_from_user(records, (void *)user, sizeof(records));
    long r_bad = sys_sysinfo(SYSINFO_SYSTEM, 0x1000, sizeof(sys), 0, 0, 0);
    long r_kernel = sys_sysinfo(SYSINFO_SYSTEM, (uintptr_t)&sys, sizeof(sys), 0, 0, 0);
    long r_small = sys_sysinfo(SYSINFO_SYSTEM, user, 8, 0, 0, 0);
    long r_none = sys_sysinfo(TEST_KIND - 1, user, 64, 0, 0, 0);
    long r_range = sys_sysinfo(-5, user, 64, 0, 0, 0);
    kernel_process.vm = NULL;
    vm_activate(NULL);
    vmspace_put(vm);
    sysinfo_unregister(TEST_KIND);

    KEXPECT_EQ(error | c_sys | c_mem | c_cpu | c_line | c_part, 0);
    KEXPECT_EQ(r_sys, sizeof(sys));
    KEXPECT(!strcmp(sys.os_name, "MiniOS") && !strcmp(sys.arch, ARCH_NAME));
    KEXPECT(!strcmp(sys.version, MINIOS_VERSION) && sys.hostname[0] && sys.cpu_vendor[0]);
    KEXPECT(sys.ncpu == 1 && sys.uptime_ns > 0 && sys.uptime_ns <= ktime_ns());
    KEXPECT(sys.boot_time > 1600000000 || sys.boot_time == 1234567890 - (s64)(ktime_ns() / NSEC_PER_SEC));
    KEXPECT(sys.total_ram >= 16u << 20);
    KEXPECT(!(sys.flags & SI_FLAG_LIVE));
#ifdef CONFIG_DEBUG
    KEXPECT(sys.flags & SI_FLAG_DEBUG_BUILD);
#endif
    KEXPECT_EQ(r_mem, sizeof(mem));
    KEXPECT(mem.total == sys.total_ram && mem.free > 0 && mem.free < mem.total);
    KEXPECT(mem.kernel_image > 100 * 1024 && mem.kernel_heap > 0 && mem.kernel_stacks > 0);
    KEXPECT(mem.user >= PAGE_SIZE && mem.page_tables >= PAGE_SIZE);
    KEXPECT(mem.alloc_count > mem.free_count);
    KEXPECT_EQ(r_cpu, sizeof(cpu));
    KEXPECT(cpu.threads >= 3 && cpu.runnable >= 1 && cpu.context_switches > 0);
    KEXPECT(cpu.interrupts > 0 && cpu.system_ns > 0 && cpu.page_faults > 0);
    KEXPECT_EQ(r_size, strlen(cmdline_get()) + 1);
    KEXPECT_EQ(r_line, r_size);
    KEXPECT(!strcmp(line, cmdline_get()));
    KEXPECT(r_irqs >= (long)sizeof(struct si_irq) && r_irqs % sizeof(struct si_irq) == 0);
    KEXPECT_EQ(r_part, 24);
    KEXPECT(records[0] == 0x40 && records[8] == 0x41 && records[15] == 0x41);
    KEXPECT(records[16] == 0 && records[19] == 0 && records[20] == 0xEE);
    KEXPECT_EQ(r_bad, -EFAULT);
    KEXPECT_EQ(r_kernel, -EFAULT);
    KEXPECT_EQ(r_small, sizeof(sys));           /* too small: only the size */
    KEXPECT_EQ(r_none, -EINVAL);
    KEXPECT_EQ(r_range, -EINVAL);
}
