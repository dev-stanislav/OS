/* sysinfo(2): a registry of providers, and the ones the kernel core owns. */
#define LOG_CHANNEL "sysinfo"
#include <arch/cpu.h>
#include <kernel/blk.h>
#include <kernel/init.h>
#include <kernel/internal.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>
#include <kernel/time.h>
#include <kernel/vm.h>

#define SYSINFO_KINDS 16
#define SYSINFO_MAX_BYTES (1024 * 1024)

static sysinfo_fn providers[SYSINFO_KINDS];
extern char __kernel_phys_start[], __kernel_end[];
extern u64 vm_object_pages;
extern bool boot_live_root;

__typeof__(bcache_bytes) bcache_bytes __weak;
/* The owner of sethostname(2) may provide the name. */
__weak const char *system_hostname(void) { return "minios"; }

int sysinfo_register(int what, sysinfo_fn fn)
{
    if (what <= 0 || what >= SYSINFO_KINDS || !fn) return -EINVAL;
    if (providers[what]) return -EBUSY;
    providers[what] = fn;
    return 0;
}

void sysinfo_unregister(int what)
{
    if (what > 0 && what < SYSINFO_KINDS) providers[what] = NULL;
}

SYSCALL4(sysinfo, int, what, void __user *, buf, size_t, size, uintptr_t, arg)
{
    if (what <= 0 || what >= SYSINFO_KINDS || !providers[what]) return -EINVAL;
    size = MIN(size, (size_t)SYSINFO_MAX_BYTES);
    /* Zeroed: what a provider leaves untouched must not leak heap data. */
    void *kbuf = size ? kzalloc(size) : NULL;
    if (size && !kbuf) return -ENOMEM;
    ssize_t need = providers[what](kbuf, size, arg);
    if (need > 0 && size && copy_to_user(buf, kbuf, MIN((size_t)need, size))) need = -EFAULT;
    kfree(kbuf);
    return need;
}

static ssize_t info_system(void *buf, size_t size, uintptr_t arg)
{
    (void)arg;
    struct si_system si = {0};
    struct mm_stats mm;
    mm_get_stats(&mm);
    strlcpy(si.os_name, "MiniOS", sizeof(si.os_name));
    strlcpy(si.version, MINIOS_VERSION, sizeof(si.version));
#ifdef CONFIG_DEBUG
    snprintf(si.build, sizeof(si.build), "%s debug", MINIOS_REVISION);
    si.flags |= SI_FLAG_DEBUG_BUILD;
#else
    snprintf(si.build, sizeof(si.build), "%s release", MINIOS_REVISION);
#endif
    strlcpy(si.arch, ARCH_NAME, sizeof(si.arch));
    strlcpy(si.hostname, system_hostname(), sizeof(si.hostname));
    strlcpy(si.cpu_vendor, cpu_info.vendor, sizeof(si.cpu_vendor));
    strlcpy(si.cpu_brand, cpu_info.brand, sizeof(si.cpu_brand));
    strlcpy(si.bootloader, boot_loader_name, sizeof(si.bootloader));
    si.uptime_ns = ktime_ns();
    si.boot_time = (realtime_ns() - (s64)si.uptime_ns) / (s64)NSEC_PER_SEC;
    si.cpu_mhz = cpu_info.mhz;
    si.ncpu = 1;
    si.total_ram = mm.total_pages * PAGE_SIZE;
    si.cpu_features = cpu_info.features;
    if (cmdline_has("safe")) si.flags |= SI_FLAG_SAFE_MODE;
    if (cmdline_has("recovery")) si.flags |= SI_FLAG_RECOVERY;
    if (boot_live_root) si.flags |= SI_FLAG_LIVE;
    if (size >= sizeof(si)) memcpy(buf, &si, sizeof(si));
    return sizeof(si);
}

static ssize_t info_memory(void *buf, size_t size, uintptr_t arg)
{
    (void)arg;
    struct mm_stats mm;
    mm_get_stats(&mm);
    struct si_memory si = {
        .total = mm.total_pages * PAGE_SIZE, .free = mm.free_pages * PAGE_SIZE,
        .kernel_heap = mm.heap_bytes + mm.vmalloc_bytes,
        .kernel_image = virt_to_phys(__kernel_end) - (uintptr_t)__kernel_phys_start,
        .page_tables = mm.page_table_pages * PAGE_SIZE, .user = mm.user_pages * PAGE_SIZE,
        .shared = vm_object_pages * PAGE_SIZE, .cache = bcache_bytes ? bcache_bytes() : 0,
        .kernel_stacks = mm.stack_pages * PAGE_SIZE, .alloc_count = mm.alloc_count,
        .free_count = mm.free_count};
    if (size >= sizeof(si)) memcpy(buf, &si, sizeof(si));
    return sizeof(si);
}

static ssize_t info_cpu(void *buf, size_t size, uintptr_t arg)
{
    (void)arg;
    struct sched_stats st;
    sched_get_stats(&st);
    struct si_cpu si = {
        .user_ns = st.user_ns, .system_ns = st.system_ns, .idle_ns = st.idle_ns,
        .irq_ns = st.irq_ns, .context_switches = st.switches, .interrupts = stat_interrupts,
        .syscalls = stat_syscalls, .page_faults = stat_page_faults, .runnable = st.runnable,
        .threads = st.threads};
    if (size >= sizeof(si)) memcpy(buf, &si, sizeof(si));
    return sizeof(si);
}

static ssize_t info_cmdline(void *buf, size_t size, uintptr_t arg)
{
    (void)arg;
    size_t need = strlen(cmdline_get()) + 1;
    if (size >= need) memcpy(buf, cmdline_get(), need);
    return (ssize_t)need;
}

static int sysinfo_core_init(void)
{
    sysinfo_register(SYSINFO_SYSTEM, info_system);
    sysinfo_register(SYSINFO_MEMORY, info_memory);
    sysinfo_register(SYSINFO_CPU, info_cpu);
    return sysinfo_register(SYSINFO_CMDLINE, info_cmdline);
}
INITCALL_CORE(sysinfo_core_init);
