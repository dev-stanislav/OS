/* kmain(): from the first C instruction to the first user process. */
#define LOG_CHANNEL "kernel"
#include <arch/x86.h>
#include <kernel/blk.h>
#include <kernel/init.h>
#include <kernel/internal.h>
#include <kernel/ktest.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/power.h>
#include <kernel/process.h>
#include <kernel/string.h>
#include <kernel/vfs.h>

extern char boot_cmdline[];
extern const struct initcall __initcall_start[], __initcall1_start[], __initcall2_start[],
    __initcall3_start[], __initcall4_start[], __initcall5_start[], __initcall_end[];
bool boot_live_root;

/* Subsystems that may not be linked in yet: the kernel then still boots,
 * runs its tests and says what is missing. */
__typeof__(vfs_mount_root) vfs_mount_root __weak;
__typeof__(vfs_mount_next) vfs_mount_next __weak;
__typeof__(vfs_umount) vfs_umount __weak;
__typeof__(initrd_unpack) initrd_unpack __weak;
__typeof__(process_start_init) process_start_init __weak;
__typeof__(blk_next) blk_next __weak;
/* The VFS asks for block devices by name; without a block layer there are none. */
__weak struct block_device *blk_find(const char *name)
{
    (void)name;
    return NULL;
}

/* --- Command line ----------------------------------------------------------- */
const char *cmdline_get(void) { return boot_cmdline; }

/* The option `key` or `key=value`; *value points behind the '=' or is NULL. */
static bool cmdline_find(const char *key, const char **value, size_t *value_len)
{
    size_t key_len = strlen(key);
    for (const char *p = boot_cmdline; *p;) {
        while (*p == ' ') p++;
        const char *end = p;
        while (*end && *end != ' ') end++;
        if ((size_t)(end - p) >= key_len && !strncmp(p, key, key_len) &&
            (p + key_len == end || p[key_len] == '=')) {
            bool has_value = p[key_len] == '=';
            *value = has_value ? p + key_len + 1 : NULL;
            *value_len = has_value ? (size_t)(end - p) - key_len - 1 : 0;
            return true;
        }
        p = end;
    }
    return false;
}

bool cmdline_has(const char *flag)
{
    const char *value;
    size_t len;
    return cmdline_find(flag, &value, &len);
}

bool cmdline_value(const char *key, char *buf, size_t size)
{
    const char *value;
    size_t len;
    if (!size || !cmdline_find(key, &value, &len) || !value) return false;
    len = MIN(len, size - 1);
    memcpy(buf, value, len);
    buf[len] = 0;
    return true;
}

/* The splash screen overrides this. */
__weak void boot_progress(unsigned percent, const char *what)
{
    kdebug("boot %u%%: %s", percent, what);
}

/* --- Start-up thread ----------------------------------------------------------- */
static void run_initcalls(void)
{
    static const struct {
        const struct initcall *start, *end;
        const char *what;
    } levels[] = {
        {__initcall_start, __initcall1_start, "core"},
        {__initcall1_start, __initcall2_start, "buses"},
        {__initcall2_start, __initcall3_start, "filesystems"},
        {__initcall3_start, __initcall4_start, "drivers"},
        {__initcall4_start, __initcall5_start, "network"},
        {__initcall5_start, __initcall_end, "services"}};
    for (unsigned level = 0; level < ARRAY_SIZE(levels); level++) {
        boot_progress(5 + level * 6, levels[level].what);
        for (const struct initcall *call = levels[level].start; call < levels[level].end; call++) {
            int error = call->fn();
            if (error < 0) kerr("initcall %s failed: error %d", call->name, error);
            cond_resched();
        }
    }
}

#ifdef CONFIG_DEBUG
/* crashtest=...: provoke a failure to check the panic report by hand. */
static __noinline unsigned long overflow_stack(unsigned long depth)
{
    volatile char pad[512];
    pad[0] = (char)depth;
    /* The end condition is never met: the guard page stops the descent. */
    return depth == ~0ul ? 0 : overflow_stack(depth + 1) + (unsigned long)pad[0];
}
static void crash_test(void)
{
    char kind[16];
    if (!cmdline_value("crashtest", kind, sizeof(kind))) return;
    kwarn("crashtest=%s", kind);
    if (!strcmp(kind, "null")) *(volatile int *)8 = 1;
    else if (!strcmp(kind, "stack")) overflow_stack(0);
    else if (!strcmp(kind, "panic")) panic("requested by crashtest=panic");
    else if (!strcmp(kind, "assert")) ASSERT(!"crashtest=assert");
    else if (!strcmp(kind, "exec")) ((void (*)(void))(void *)kind)();
    else if (!strcmp(kind, "rodata")) *(volatile char *)"read-only" = 0;
    else if (!strcmp(kind, "free")) {
        void *p = kmalloc(32);
        kfree(p);
        kfree(p);
    } else if (!strcmp(kind, "overflow")) {
        volatile char *p = kmalloc(100);
        p[100] = 1;                     /* one byte too far */
        kfree((void *)p);
    } else if (!strcmp(kind, "stale")) {
        volatile char *p = kmalloc(100);
        kfree((void *)p);
        p[20] = 1;                      /* use after free */
        p = kmalloc(100);               /* the same object comes back */
    }
}
#endif

static int mount_root_device(const char *device)
{
    static const char *const types[] = {"mnfs", "fat"};
    int error = -ENODEV;
    for (unsigned i = 0; i < ARRAY_SIZE(types); i++) {
        error = vfs_mount_root(device, types[i], 0, NULL);
        if (!error) {
            kinfo("root filesystem: %s on %s", types[i], device);
            return 0;
        }
    }
    return error;
}

/* root=auto: the first partition that mounts as MNFS and is labelled
 * "MiniOS".  Other MNFS volumes are unmounted again. */
static int mount_root_auto(void)
{
    if (!blk_next || !vfs_mount_next || !vfs_umount) return -ENOSYS;
    for (struct block_device *bd = blk_next(NULL); bd; bd = blk_next(bd)) {
        char device[32];
        if (!(bd->flags & BLK_PARTITION)) continue;
        snprintf(device, sizeof(device), "/dev/%s", bd->name);
        if (vfs_mount_root(device, "mnfs", 0, NULL)) continue;
        struct mount *root = vfs_mount_next(NULL);
        if (root && !strcmp(root->label, "MiniOS")) {
            kinfo("root filesystem: mnfs on %s", device);
            return 0;
        }
        vfs_umount("/", 0);
    }
    return -ENODEV;
}

static int mount_root(void)
{
    char root[64];
    if (!vfs_mount_root) return -ENOSYS;
    if (cmdline_value("root", root, sizeof(root))) {
        /* Disks on slow buses (USB) may appear a little later. */
        int error = -ENODEV;
        for (int attempt = 0; attempt < 30; attempt++) {
            error = strcmp(root, "auto") ? mount_root_device(root) : mount_root_auto();
            if (error != -ENODEV && error != -ENOENT) break;
            msleep(100);
        }
        if (error) kerr("cannot mount root=%s: error %d", root, error);
        return error;
    }
    if (!boot_module_count || !initrd_unpack) {
        kerr("no root= option and no init ramdisk");
        return -ENODEV;
    }
    int error = vfs_mount_root("none", "tmpfs", 0, NULL);
    if (!error) error = initrd_unpack(boot_modules[0].data, boot_modules[0].size);
    if (error) {
        kerr("cannot set up the RAM root from the init ramdisk: error %d", error);
        return error;
    }
    boot_live_root = true;
    kinfo("root filesystem: init ramdisk (%lu KiB) in RAM",
          (unsigned long)boot_modules[0].size / 1024);
    return 0;
}

static void kernel_init(void *arg)
{
    (void)arg;
    char option[64];
    run_initcalls();
#ifdef CONFIG_DEBUG
    crash_test();
#endif
    if (cmdline_has("ktest")) {
        bool prefixed = cmdline_value("ktest", option, sizeof(option));
        int failed = ktest_run_all(prefixed ? option : NULL);
        qemu_exit(failed ? 1 : 0);
        machine_poweroff();             /* no debug-exit port: a real machine */
    }

    boot_progress(40, "root filesystem");
    int error = mount_root();
    if (error == -ENOSYS || !process_start_init) {
        kwarn("no filesystem or process support in this kernel: nothing to start");
        return;
    }
    if (error) panic("no root filesystem (error %d)", error);

    /* Process 1 moves the bar from here on (TIOCBOOTPROGRESS). */
    bool custom = cmdline_value("init", option, sizeof(option));
    if (!custom) strlcpy(option, "/System/Services/init", sizeof(option));
    boot_progress(custom ? 100 : 50, "init");
    char *argv[] = {option, NULL};
    char *envp[] = {"PATH=/System/Commands", "HOME=/", NULL};
    error = process_start_init(option, argv, envp);
    if (error) panic("cannot start %s (error %d)", option, error);
}

void kmain(uintptr_t magic, uintptr_t info)
{
    char option[16];
    u32 level;
    log_init_early();
    kinfo("MiniOS %s (%s) for %s%s", MINIOS_VERSION, MINIOS_REVISION, ARCH_NAME,
#ifdef CONFIG_DEBUG
          ", debug build"
#else
          ""
#endif
    );
    cpu_init();
    boot_info_parse(magic, info);
    if (cmdline_value("loglevel", option, sizeof(option)) && !kstrtou32(option, 10, &level))
        log_set_console_level((enum log_level)MIN(level, (u32)LOG_DEBUG));

    page_init();
    heap_init();
    paging_init();
    page_init_late();
    pic_init();
    sched_init();
    time_init();
    random_init();
    work_init_late();

    /* Everything else may sleep, so it runs in a thread of its own; this
     * context becomes the idle thread. */
    if (IS_ERR(kthread_create("kinit", kernel_init, NULL))) panic("cannot start kinit");
    sched_idle_loop();
}
