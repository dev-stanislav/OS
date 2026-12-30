/* x86-64 Linux syscall ABI. User programs still run in ordinary MiniOS
 * processes. The instruction used to enter the kernel selects the ABI. */
#ifdef __x86_64__
#include "proc.h"

#include <arch/memlayout.h>
#include <kernel/linux64.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/vfs.h>
#include <minios/tty.h>

/* Same register arguments and same in-memory representation on both ABIs. */
static const syscall_fn_t direct[] = {
    [0] = sys_read,
    [1] = sys_write,
    [3] = sys_close,
    [10] = sys_mprotect,
    [11] = sys_munmap,
    [19] = sys_readv,
    [20] = sys_writev,
    [21] = sys_access,
    [24] = sys_sched_yield,
    [32] = sys_dup,
    [35] = sys_nanosleep,
    [39] = sys_getpid,
    [41] = sys_socket,
    [42] = sys_connect,
    [44] = sys_sendto,
    [45] = sys_recvfrom,
    [46] = sys_sendmsg,
    [47] = sys_recvmsg,
    [48] = sys_shutdown,
    [49] = sys_bind,
    [50] = sys_listen,
    [51] = sys_getsockname,
    [52] = sys_getpeername,
    [53] = sys_socketpair,
    [54] = sys_setsockopt,
    [55] = sys_getsockopt,
    [57] = sys_fork,
    [59] = sys_execve,
    [60] = sys_thread_exit,
    [62] = sys_kill,
    [73] = sys_flock,
    [74] = sys_fsync,
    [75] = sys_fsync,
    [79] = sys_getcwd,
    [80] = sys_chdir,
    [81] = sys_fchdir,
    [82] = sys_rename,
    [83] = sys_mkdir,
    [84] = sys_rmdir,
    [86] = sys_link,
    [87] = sys_unlink,
    [88] = sys_symlink,
    [90] = sys_chmod,
    [91] = sys_fchmod,
    [92] = sys_chown,
    [93] = sys_fchown,
    [94] = sys_lchown,
    [95] = sys_umask,
    [102] = sys_getuid,
    [104] = sys_getgid,
    [107] = sys_geteuid,
    [108] = sys_getegid,
    [109] = sys_setpgid,
    [110] = sys_getppid,
    [112] = sys_setsid,
    [115] = sys_getgroups,
    [121] = sys_getpgid,
    [124] = sys_getsid,
    [186] = sys_gettid,
    [200] = sys_tkill,
    [217] = sys_getdents,
    [218] = sys_set_tid_address,
    [229] = sys_clock_getres,
    [231] = sys_exit_group,
    [288] = sys_accept4,
    [292] = sys_dup3,
    [293] = sys_pipe2,
    [318] = sys_getrandom,
};

struct linux_stack {
    uintptr_t sp;
    int flags, pad;
    size_t size;
};

static long altstack(struct trapframe *tf, const struct linux_stack __user *next,
                     struct linux_stack __user *prev)
{
    bool active = tf->rsp - current->altstack < current->altstack_size;
    struct linux_stack old = {
        .sp = current->altstack, .flags = !current->altstack_size ? 2 : active,
        .size = current->altstack_size,
    }, new;
    if (next) {
        if (active) return -EPERM;
        if (copy_from_user(&new, next, sizeof(new))) return -EFAULT;
        if (new.flags == 2) new.sp = new.size = 0;
        else if (new.flags) return -EINVAL;
        else if (new.size < 2048) return -ENOMEM;
        else if (!access_ok((const void *)new.sp, new.size)) return -EFAULT;
    }
    if (prev && copy_to_user(prev, &old, sizeof(old))) return -EFAULT;
    if (next) {
        current->altstack = new.sp;
        current->altstack_size = new.size;
    }
    return 0;
}

static long limits(int pid, unsigned resource, uintptr_t set, uintptr_t get)
{
    if (pid && pid != current_proc->pid) return -ESRCH;
    if (set) return -EPERM;
    u64 val;
    switch (resource) {
    case 3: val = 8ul << 20; break;     /* STACK_MAX */
    case 4: val = 0; break;             /* no core dumps */
    case 7: val = FILES_MAX; break;
    case 0: case 1: case 2: case 5: case 9: val = UINT64_MAX; break;
    default: return -EINVAL;
    }
    u64 pair[] = {val, val};
    return get && copy_to_user((void *)get, pair, sizeof(pair)) ? -EFAULT : 0;
}

static long linux_ioctl(int fd, unsigned cmd, uintptr_t arg)
{
    switch (cmd) {
    case TCGETS: case TCSETS: case TCSETSW: case TCSETSF: case TIOCSCTTY:
    case TIOCGPGRP: case TIOCSPGRP: case TIOCGWINSZ: case TIOCSWINSZ:
    case FIONREAD: case TIOCNOTTY: case TIOCGSID:
        return sys_ioctl(fd, cmd, arg, 0, 0, 0);
    case 0x80045430: return sys_ioctl(fd, TIOCGPTN, arg, 0, 0, 0);
    default: return -ENOTTY;
    }
}

static long dispatch(struct trapframe *tf)
{
    uintptr_t nr = tf->rax, a = tf->rdi, b = tf->rsi, c = tf->rdx;
    uintptr_t d = tf->r10, e = tf->r8, f = tf->r9;
    if (nr < ARRAY_SIZE(direct) && direct[nr]) return direct[nr](a, b, c, d, e, f);
    switch (nr) {
    case 2: return linux64_at(257, LINUX_AT_FDCWD, a, b, c, NULL);
    case 4: return linux64_at(262, LINUX_AT_FDCWD, a, b, 0, NULL);
    case 5: return linux64_at(262, a, 0, b, 0x1000, NULL);
    case 6: return linux64_at(262, LINUX_AT_FDCWD, a, b, AT_SYMLINK_NOFOLLOW, NULL);
    case 7: return poll_user((void *)a, b, (int)c < 0 ? WAIT_FOREVER : (u64)(u32)c * NSEC_PER_MSEC);
    case 8: return fd_seek(a, (s64)b, c);
    case 9: /* mmap offsets are bytes. Ignore DENYWRITE, EXECUTABLE, NORESERVE. */
        if (f & (PAGE_SIZE - 1)) return -EINVAL;
        return sys_mmap(a, b, c, d & ~0x3800ul, e, f >> PAGE_SHIFT);
    case 12: return (long)vm_brk(current_proc->vm, a);
    case 13: return linux64_sigaction(a, b, c, d);
    case 14: return d == sizeof(sigset_t) ? sys_sigprocmask(a, b, c, 0, 0, 0) : -EINVAL;
    case 15: return sys_sigreturn(0, 0, 0, 0, 0, 0);
    case 16: return linux_ioctl(a, b, c);
    case 17: return sys_pread(a, b, c, (u32)d, d >> 32, 0);
    case 18: return sys_pwrite(a, b, c, (u32)d, d >> 32, 0);
    case 22: return sys_pipe2(a, 0, 0, 0, 0, 0);
    case 26: return sys_msync(a, b, c, 0, 0, 0);
    case 28: return c == 4 ? vm_discard(current_proc->vm, a, b) : -EINVAL;
    case 33: /* dup2 allows a descriptor onto itself */
        if ((int)a == (int)b) return sys_fcntl(a, F_GETFD, 0, 0, 0, 0) < 0 ? -EBADF : (int)a;
        return sys_dup3(a, b, 0, 0, 0, 0);
    case 43: return sys_accept4(a, b, c, 0, 0, 0);
    case 56: return linux64_clone(a, b, (int *)c, (int *)d, e);
    case 61: return d ? -ENOTSUP : sys_waitpid(a, b, c, 0, 0, 0);
    case 63: {
        char domain[65] = {0};
        if (copy_to_user((char *)a + 5 * sizeof(domain), domain, sizeof(domain))) return -EFAULT;
        return sys_uname(a, 0, 0, 0, 0, 0);
    }
    case 72:
        if (b >= 5 && b <= 7) return linux64_record_lock(a, b, (void *)c);
        return sys_fcntl(a, b, c, 0, 0, 0);
    case 76: return sys_truncate(a, (u32)b, b >> 32, 0, 0, 0);
    case 77: return sys_ftruncate(a, (u32)b, b >> 32, 0, 0, 0);
    case 89: return linux64_at(267, LINUX_AT_FDCWD, a, b, c, PX(current_proc)->executable);
    case 96: {
        s64 now = realtime_ns();
        s64 tv[] = {now / (s64)NSEC_PER_SEC, now % (s64)NSEC_PER_SEC / 1000};
        int tz[] = {0, 0};
        if (b && copy_to_user((void *)b, tz, sizeof(tz))) return -EFAULT;
        return a && copy_to_user((void *)a, tv, sizeof(tv)) ? -EFAULT : 0;
    }
    case 97: return limits(0, a, 0, b);
    case 111: return sys_getpgid(0, 0, 0, 0, 0, 0);
    case 127: return b == sizeof(sigset_t) ? sys_sigpending(a, 0, 0, 0, 0, 0) : -EINVAL;
    case 130: return b == sizeof(sigset_t) ? sys_sigsuspend(a, 0, 0, 0, 0, 0) : -EINVAL;
    case 131: return altstack(tf, (void *)a, (void *)b);
    case 157: /* prctl */
        if (a == 15) return sys_set_name(b, 0, 0, 0, 0, 0);
        if (a == 16) {
            char name[16] = {0};
            strlcpy(name, current->name, sizeof(name));
            return copy_to_user((void *)b, name, sizeof(name)) ? -EFAULT : 0;
        }
        return -EINVAL;
    case 158: /* arch_prctl */
        if (a == 0x1002) return sys_set_tls(b, 0, 0, 0, 0, 0);
        if (a == 0x1003) return put_user(current->arch.tls_base, (uintptr_t *)b) ? -EFAULT : 0;
        return -EINVAL;
    case 201: {
        s64 sec = realtime_ns() / (s64)NSEC_PER_SEC;
        return a && copy_to_user((void *)a, &sec, sizeof(sec)) ? -EFAULT : sec;
    }
    case 202: return linux64_futex((void *)a, b, c, d, (void *)e, f);
    case 204: { /* sched_getaffinity: one online CPU */
        if (a && (int)a != current->tid && (int)a != current_proc->pid) return -ESRCH;
        u64 mask = 1;
        if (b < sizeof(mask)) return -EINVAL;
        return copy_to_user((void *)c, &mask, sizeof(mask)) ? -EFAULT : (long)sizeof(mask);
    }
    case 213: return (int)a > 0 ? linux64_epoll_create(0) : -EINVAL;
    case 228: /* No suspend time to add to monotonic, no separate raw hardware clock. */
        if (a == 4 || a == 6 || a == 7) a = CLOCK_MONOTONIC;
        else if (a == 5) a = CLOCK_REALTIME;
        return sys_clock_gettime(a, b, 0, 0, 0, 0);
    case 230: /* clock_nanosleep, relative time */
        if ((a != CLOCK_MONOTONIC && a != CLOCK_REALTIME) || b) return -ENOTSUP;
        return sys_nanosleep(c, d, 0, 0, 0, 0);
    case 234: return (int)a == current_proc->pid ? sys_tkill(b, c, 0, 0, 0, 0) : -ESRCH;
    case 232: return linux64_epoll_wait(a, (void *)b, c, d);
    case 233: return linux64_epoll_ctl(a, b, c, (void *)d);
    case 257: case 258: case 262: case 263: case 264: case 267:
        return linux64_at(nr, a, b, c, d, PX(current_proc)->executable);
    case 268: return (int)a == LINUX_AT_FDCWD ? sys_chmod(b, c, 0, 0, 0, 0) : -ENOTSUP;
    case 269: return (int)a == LINUX_AT_FDCWD ? sys_access(b, c, 0, 0, 0, 0) : -ENOTSUP;
    case 271: return d ? -ENOTSUP : sys_poll(a, b, c, 0, 0, 0);
    case 280: return (int)a == LINUX_AT_FDCWD ? sys_utimens(b, c, d, 0, 0, 0) : -ENOTSUP;
    case 281: return e ? -ENOTSUP : linux64_epoll_wait(a, (void *)b, c, d);
    case 284: return linux64_eventfd(a, 0);
    case 290: return linux64_eventfd(a, b);
    case 291: return linux64_epoll_create(a);
    case 302: return limits(a, b, c, d);
    default: return -ENOSYS;
    }
}

long linux64_syscall(struct trapframe *tf)
{
    long r = dispatch(tf);
    if (r == -ERESTARTSYS || r == -ERESTARTNOHAND || r == -ERESTART_SLEEP) r = -EINTR;
    return r;
}
#endif
