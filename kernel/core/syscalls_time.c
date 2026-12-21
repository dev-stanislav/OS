/* Clocks, sleeping, interval timers and the system calls about the machine
 * as a whole: uname, host name, kernel log, random numbers, reboot. */
#define LOG_CHANNEL "kernel"
#include "proc.h"

#include <arch/memlayout.h>
#include <kernel/dev.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/power.h>
#include <kernel/string.h>
#include <kernel/vfs.h>
#include <minios/utsname.h>

#define HOSTNAME_MAX 63         /* fits struct si_system and struct utsname */
#define KLOG_LINE_MAX 512
#define GRND_KNOWN 3            /* GRND_NONBLOCK | GRND_RANDOM: the pool never blocks */

static char hostname[HOSTNAME_MAX + 1] = "minios";
const char *system_hostname(void) { return hostname; }

/* --- Clocks ------------------------------------------------------------------------- */
static int clock_read(int id, s64 *ns)
{
    u64 user, system;
    switch (id) {
    case CLOCK_REALTIME:
        *ns = realtime_ns();
        return 0;
    case CLOCK_MONOTONIC:
        *ns = (s64)ktime_ns();
        return 0;
    case CLOCK_PROCESS_CPUTIME_ID:
        process_times(current_proc, &user, &system);
        *ns = (s64)(user + system);
        return 0;
    case CLOCK_THREAD_CPUTIME_ID:
        *ns = (s64)(current->user_ns + current->system_ns);
        return 0;
    default:
        return -EINVAL;
    }
}

SYSCALL2(clock_gettime, int, id, struct timespec __user *, uts)
{
    s64 ns;
    int r = clock_read(id, &ns);
    if (r) return r;
    struct timespec ts = ns_to_timespec(ns);
    return copy_to_user(uts, &ts, sizeof(ts)) ? -EFAULT : 0;
}

SYSCALL2(clock_settime, int, id, const struct timespec __user *, uts)
{
    struct timespec ts;
    if (id != CLOCK_REALTIME) return -EINVAL;
    if (!capable()) return -EPERM;
    if (copy_from_user(&ts, uts, sizeof(ts))) return -EFAULT;
    if (!timespec_valid(&ts) || ts.tv_sec > INT64_MAX / (s64)NSEC_PER_SEC - 1) return -EINVAL;
    realtime_set(timespec_to_ns(&ts));
    return 0;
}

SYSCALL2(clock_getres, int, id, struct timespec __user *, uts)
{
    /* Every clock is read from the same nanosecond counter. */
    struct timespec ts = {0, 1};
    s64 unused;
    int r = clock_read(id, &unused);
    if (r) return r;
    return uts && copy_to_user(uts, &ts, sizeof(ts)) ? -EFAULT : 0;
}

SYSCALL2(nanosleep, const struct timespec __user *, ureq, struct timespec __user *, urem)
{
    struct timespec ts;
    if (copy_from_user(&ts, ureq, sizeof(ts))) return -EFAULT;
    if (!timespec_valid(&ts)) return -EINVAL;
    bool forever = ts.tv_sec > INT64_MAX / (s64)NSEC_PER_SEC - 1;
    u64 ns = forever ? WAIT_FOREVER : (u64)timespec_to_ns(&ts), start = ktime_ns();
    if (!thread_sleep_interruptible(ns)) return 0;
    /* Interrupted: report what is left.  When no handler runs after all,
     * the call is restarted with that remainder (see signal_deliver). */
    if (!urem) return -EINTR;
    u64 slept = ktime_ns() - start;
    struct timespec rem = forever ? ts : ns_to_timespec(slept < ns ? (s64)(ns - slept) : 0);
    if (copy_to_user(urem, &rem, sizeof(rem))) return -EFAULT;
    return -ERESTART_SLEEP;
}

SYSCALL3(setitimer, int, which, const struct itimerval __user *, unew,
         struct itimerval __user *, uold)
{
    struct process *p = current_proc;
    struct itimerval new = {{0, 0}, {0, 0}}, old = {{0, 0}, {0, 0}};
    const s64 limit = INT64_MAX / (s64)NSEC_PER_SEC - 1;
    if (which != ITIMER_REAL) return -EINVAL;
    if (unew) {
        if (copy_from_user(&new, unew, sizeof(new))) return -EFAULT;
        const struct timeval *tv[2] = {&new.it_value, &new.it_interval};
        for (int i = 0; i < 2; i++)
            if (tv[i]->tv_sec < 0 || tv[i]->tv_sec > limit || tv[i]->tv_usec < 0 ||
                tv[i]->tv_usec >= 1000000)
                return -EINVAL;
    }
    irqflags_t flags = irq_save();
    u64 now = ktime_ns();
    if (list_linked(&p->alarm.node)) {
        u64 left = p->alarm.deadline > now ? p->alarm.deadline - now : NSEC_PER_USEC;
        old.it_value = (struct timeval){(s64)(left / NSEC_PER_SEC),
                                        (s64)(left % NSEC_PER_SEC / NSEC_PER_USEC)};
        old.it_interval = (struct timeval){(s64)(p->alarm_interval / NSEC_PER_SEC),
                                           (s64)(p->alarm_interval % NSEC_PER_SEC /
                                                 NSEC_PER_USEC)};
    }
    if (unew) {
        u64 value = (u64)new.it_value.tv_sec * NSEC_PER_SEC +
                    (u64)new.it_value.tv_usec * NSEC_PER_USEC;
        ktimer_cancel(&p->alarm);
        p->alarm_interval = (u64)new.it_interval.tv_sec * NSEC_PER_SEC +
                            (u64)new.it_interval.tv_usec * NSEC_PER_USEC;
        if (value) ktimer_start(&p->alarm, now + value);
        else p->alarm_interval = 0;
    }
    irq_restore(flags);
    /* The timer is set even when the old value cannot be stored. */
    return uold && copy_to_user(uold, &old, sizeof(old)) ? -EFAULT : 0;
}

/* --- The system ---------------------------------------------------------------------- */
SYSCALL1(uname, struct utsname __user *, uname)
{
    struct utsname *u = kzalloc(sizeof(*u));
    if (!u) return -ENOMEM;
    strlcpy(u->sysname, "MiniOS", sizeof(u->sysname));
    strlcpy(u->nodename, hostname, sizeof(u->nodename));
    strlcpy(u->release, MINIOS_VERSION, sizeof(u->release));
#ifdef CONFIG_DEBUG
    snprintf(u->version, sizeof(u->version), "%s debug", MINIOS_REVISION);
#else
    snprintf(u->version, sizeof(u->version), "%s release", MINIOS_REVISION);
#endif
    strlcpy(u->machine, ARCH_NAME, sizeof(u->machine));
    int r = copy_to_user(uname, u, sizeof(*u)) ? -EFAULT : 0;
    kfree(u);
    return r;
}

SYSCALL2(sethostname, const char __user *, uname, size_t, len)
{
    char name[HOSTNAME_MAX + 1];
    if (!capable()) return -EPERM;
    if (!len || len > HOSTNAME_MAX) return -EINVAL;
    if (copy_from_user(name, uname, len)) return -EFAULT;
    name[len] = 0;
    for (size_t i = 0; i < len; i++)
        if ((u8)name[i] <= ' ' || name[i] == 0x7f) return -EINVAL;
    memcpy(hostname, name, len + 1);
    return 0;
}

SYSCALL3(getrandom, void __user *, ubuf, size_t, len, u32, flags)
{
    u8 chunk[256];
    size_t done = 0;
    if (flags & ~(u32)GRND_KNOWN) return -EINVAL;
    len = MIN(len, (size_t)INT32_MAX);
    while (done < len) {
        size_t part = MIN(len - done, sizeof(chunk));
        random_bytes(chunk, part);
        if (copy_to_user((char __user *)ubuf + done, chunk, part)) return -EFAULT;
        done += part;
        /* Large requests give way to others and end early for a signal. */
        cond_resched();
        if (signal_pending(current)) break;
    }
    memset(chunk, 0, sizeof(chunk));
    return (long)done;
}

SYSCALL3(klog, int, op, char __user *, ubuf, size_t, len)
{
    switch (op) {
    case KLOG_SIZE:
        return (long)log_size();
    case KLOG_READ: {
        len = MIN(len, log_size());
        if (!len) return 0;
        char *buf = kmalloc(len);
        if (!buf) return -ENOMEM;
        size_t n = log_read(buf, len);
        long r = copy_to_user(ubuf, buf, n) ? -EFAULT : (long)n;
        kfree(buf);
        return r;
    }
    case KLOG_WRITE: {
        char line[KLOG_LINE_MAX];
        if (!capable()) return -EPERM;
        size_t n = MIN(len, sizeof(line) - 1);
        if (copy_from_user(line, ubuf, n)) return -EFAULT;
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) n--;
        line[n] = 0;
        /* One line of text, whatever the bytes were. */
        for (size_t i = 0; i < n; i++)
            if ((u8)line[i] < 0x20 || line[i] == 0x7f) line[i] = ' ';
        klog(LOG_INFO, current_proc->name, "%s", line);
        return (long)len;
    }
    default:
        return -EINVAL;
    }
}

/* Processes other than init and the caller end, so that their files are
 * closed before the filesystems are. */
static void stop_everything(void)
{
    struct process *p;
    for (int round = 0; round < 100; round++) {
        unsigned alive = 0;
        irqflags_t flags = irq_save();
        list_for_each(p, &process_list, all_node) {
            if (p == init_process || p == current_proc || p->zombie) continue;
            if (round == 0) signal_send_process(p, SIGKILL);
            alive++;
        }
        irq_restore(flags);
        if (!alive) return;
        msleep(20);
    }
    kwarn("some processes did not end in time");
}

/* Filesystems mounted on top of others first; what is busy is made
 * read-only, which writes out everything just the same. */
static void unmount_everything(void)
{
    enum { MOUNTS = 64 };
    char (*targets)[128] = kmalloc(MOUNTS * sizeof(*targets));
    unsigned n = 0;
    vfs_sync_all();
    if (!targets) return;
    for (struct mount *m = vfs_mount_next(NULL); m && n < MOUNTS; m = vfs_mount_next(m)) {
        struct path root = {m, m->root};
        char *s = path_to_string(&root, targets[n], sizeof(targets[n]));
        if (IS_ERR(s)) continue;
        if (s != targets[n]) memmove(targets[n], s, strlen(s) + 1);
        n++;
    }
    while (n--) {
        if (!vfs_umount(targets[n], 0)) continue;
        int r = vfs_mount(NULL, targets[n], NULL, MS_REMOUNT | MS_RDONLY, NULL);
        if (r) kwarn("%s stays mounted read-write (error %d)", targets[n], r);
    }
    kfree(targets);
    vfs_sync_all();
}

SYSCALL2(reboot, u32, magic, u32, command)
{
    if (!capable()) return -EPERM;
    if (magic != REBOOT_MAGIC ||
        (command != REBOOT_RESTART && command != REBOOT_POWEROFF && command != REBOOT_HALT))
        return -EINVAL;
    kinfo("%s requested by %s[%d]",
          command == REBOOT_RESTART ? "restart" : command == REBOOT_POWEROFF ? "power off" : "halt",
          current_proc->name, current_proc->pid);
    stop_everything();
    unmount_everything();
    if (command == REBOOT_RESTART) machine_restart();
    if (command == REBOOT_POWEROFF) machine_poweroff();
    machine_halt();
}
