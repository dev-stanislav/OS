/* MiniOS system interfaces for host tests: fixed accounting data and
 * a log of calls ($FAKE_LOG).
 * $FAKE_CONFIG replaces /System/Config. */
#include <minios.h>
#include <cmd.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

__attribute__((constructor)) static void setup(void)
{
    if (getenv("FAKE_CONFIG")) cmd_config_dir = getenv("FAKE_CONFIG");
}

static void record(const char *fmt, ...)
{
    const char *path = getenv("FAKE_LOG");
    FILE *f = path ? fopen(path, "a") : NULL;
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static const struct si_system sys = {
    .os_name = "MiniOS", .version = "0.2.0", .build = "abc1234 2026-01-02", .arch = "i686",
    .hostname = "testbox", .cpu_vendor = "GenuineIntel", .cpu_brand = "Test CPU 1000",
    .bootloader = "GRUB", .uptime_ns = 93784000000000ull, .boot_time = 1760000000, .cpu_mhz = 1000,
    .ncpu = 1, .total_ram = 512ull << 20, .flags = SI_FLAG_LIVE,
};
static const struct si_memory mem = {
    .total = 512ull << 20, .free = 300ull << 20, .kernel_heap = 20ull << 20, .kernel_image = 2ull << 20,
    .page_tables = 1ull << 20, .user = 100ull << 20, .shared = 30ull << 20, .cache = 80ull << 20,
    .kernel_stacks = 1ull << 20,
};
static struct si_cpu cpu = {
    .user_ns = 5000000000ull, .system_ns = 3000000000ull, .idle_ns = 90000000000000ull, .irq_ns = 1000000000ull,
    .context_switches = 1000, .interrupts = 5000, .runnable = 1, .threads = 5,
};
/* The numbers belong to real processes of the build machine: tests must not
 * send signals with killall or top. */
static const struct si_proc procs[] = {
    {.pid = 1, .ppid = 0, .pgid = 1, .sid = 1, .name = "init", .state = 'S', .threads = 1, .fds = 4,
     .start_ns = 1000000000ull, .user_ns = 10000000, .system_ns = 20000000, .rss = 1 << 20, .vsize = 2 << 20},
    {.pid = 7, .ppid = 1, .pgid = 7, .sid = 7, .name = "netd", .state = 'S', .threads = 2, .fds = 5,
     .start_ns = 2000000000ull, .user_ns = 1500000000, .rss = 3 << 20, .vsize = 8 << 20, .nice = 5},
    {.pid = 12, .ppid = 1, .pgid = 12, .sid = 12, .uid = 1000, .gid = 100, .name = "sh", .state = 'R',
     .threads = 1, .fds = 3, .start_ns = 90000000000ull, .user_ns = 61000000000ull, .rss = 700 << 10, .vsize = 2 << 20},
};
static const struct si_blockdev disks[] = {
    {.name = "hda", .model = "QEMU HARDDISK", .driver = "ata", .size = 512ull << 20, .sector_size = 512},
    {.name = "hda1", .driver = "ata", .size = 64ull << 20, .sector_size = 512, .flags = 2, .part_type = 0x83,
     .start = 1 << 20, .parent = "hda"},
    {.name = "cd0", .driver = "ata", .size = 0, .sector_size = 2048, .flags = 5},
};
static const struct si_mount mounts[] = {
    {.source = "/dev/hda1", .target = "/", .fstype = "mnfs", .label = "MiniOS", .block_size = 4096,
     .blocks = 100000, .blocks_free = 25000, .files = 1000, .files_free = 400},
    {.source = "none", .target = "/dev", .fstype = "devfs", .block_size = 4096},
    {.source = "none", .target = "/Temporary", .fstype = "tmpfs", .flags = 6, .block_size = 4096,
     .blocks = 1024, .blocks_free = 1000, .files = 100, .files_free = 90},
};
static const struct si_netif netifs[] = {
    {.name = "lo", .driver = "loopback", .up = 1, .running = 1, .ipv4 = {127, 0, 0, 1}, .netmask = {255, 0, 0, 0},
     .mtu = 65535, .flags = 1},
    {.name = "eth0", .driver = "e1000", .mac = {0x52, 0x54, 0, 0x12, 0x34, 0x56}, .up = 1, .running = 1,
     .ipv4 = {10, 0, 2, 15}, .netmask = {255, 255, 255, 0}, .gateway = {10, 0, 2, 2}, .dns = {10, 0, 2, 3},
     .mtu = 1500, .flags = 2, .rx_packets = 10, .rx_bytes = 1000, .tx_packets = 12, .tx_bytes = 1200},
};
static const struct si_socket sockets[] = {
    {.pid = 7, .family = 2, .type = 1, .laddr = {0}, .lport = 22, .state = 10},
    {.pid = 12, .family = 2, .type = 1, .laddr = {10, 0, 2, 15}, .raddr = {1, 1, 1, 1}, .lport = 40000,
     .rport = 80, .state = 1, .tx_queued = 5},
    {.pid = 7, .family = 2, .type = 2, .laddr = {0}, .lport = 68},
};
static const struct si_pci pci[] = {
    {.bus = 0, .dev = 0, .fn = 0, .vendor = 0x8086, .device = 0x1237, .class_code = 6, .name = "Intel 440FX"},
    {.bus = 0, .dev = 3, .fn = 0, .irq = 11, .vendor = 0x8086, .device = 0x100e, .class_code = 2, .revision = 3,
     .driver = "e1000"},
};

ssize_t minios_sysinfo(int what, void *buf, size_t size, uintptr_t arg)
{
    const void *data = NULL;
    size_t n = 0;
    (void)arg;
#define GIVE(x) (data = &(x), n = sizeof(x))
    switch (what) {
    case SYSINFO_SYSTEM: GIVE(sys); break;
    case SYSINFO_MEMORY: GIVE(mem); break;
    case SYSINFO_CPU: GIVE(cpu); break;
    case SYSINFO_PROCS: GIVE(procs); break;
    case SYSINFO_BLOCKDEVS: GIVE(disks); break;
    case SYSINFO_MOUNTS: GIVE(mounts); break;
    case SYSINFO_NETIFS: GIVE(netifs); break;
    case SYSINFO_SOCKETS: GIVE(sockets); break;
    case SYSINFO_PCI: GIVE(pci); break;
    case SYSINFO_CMDLINE:
        data = getenv("FAKE_CMDLINE") ? getenv("FAKE_CMDLINE") : "";
        n = strlen(data) + 1;
        break;
    default: return errno = EINVAL, -1;
    }
    if (size) memcpy(buf, data, n < size ? n : size);
    return (ssize_t)n;
}

void *minios_sysinfo_list(int what, size_t record_size, uintptr_t arg, size_t *count)
{
    ssize_t n = minios_sysinfo(what, NULL, 0, arg);
    *count = 0;
    if (n < 0) return NULL;
    void *p = malloc(n + 1);
    minios_sysinfo(what, p, n, arg);
    *count = n / record_size;
    return p;
}

int minios_mount(const char *source, const char *target, const char *fstype, uint32_t flags, const char *options)
{
    record("mount %s %s %s %u %s", source, target, fstype ? fstype : "-", flags, options ? options : "-");
    return 0;
}
int minios_umount(const char *target, uint32_t flags) { return record("umount %s %u", target, flags), 0; }
int minios_reboot(int command) { return record("reboot %d", command), 0; }
int minios_klog_write(const char *line) { return record("klog %s", line), 0; }

ssize_t minios_klog_read(char *buf, size_t size)
{
    static const char text[] = "[    0.000000] MiniOS 0.2.0\n[    1.500000] net: e1000 ready\n";
    size_t n = sizeof(text) - 1;
    if (size && buf) memcpy(buf, text, n < size ? n : size);
    return (ssize_t)n;
}
