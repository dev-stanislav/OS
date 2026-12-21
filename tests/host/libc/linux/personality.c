/* Linux personality: runs MiniOS programs directly on a Linux build machine.
 *
 * Defines __syscall(), the one function through which the C library enters the
 * kernel, and translates MiniOS system calls to Linux.  Linked in front of
 * libc.a (tools/linux-run.py) it replaces the real one.  For tests only: calls
 * without a Linux counterpart fail with ENOSYS.
 *
 * Paths: /System/Commands -> /bin, /Temporary -> /tmp; everything else is used
 * as it is.  MINIOS_DNS=a.b.c.d[,e.f.g.h] are reported as name servers. */
#include <minios/errno.h>
#include <minios/fs.h>
#include <minios/process.h>
#include <minios/socket.h>
#include <minios/syscall.h>
#include <minios/sysinfo.h>
#include <minios/time.h>
#include <minios/tty.h>
#include <minios/utsname.h>

long __syscall(long number, long a, long b, long c, long d, long e, long f);

#ifdef __x86_64__
static long lx6(long n, long a, long b, long c, long d, long e, long f)
{
    long r;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return r;
}
#define NR(x64, x86) (x64)
#define TIME64(x64, x86) (x64)
#else
__attribute__((naked, noinline)) static long lx6(long n, long a, long b, long c, long d, long e,
                                                 long f)
{
    __asm__("pushl %ebx; pushl %esi; pushl %edi; pushl %ebp; movl 20(%esp), %eax;"
            "movl 24(%esp), %ebx; movl 28(%esp), %ecx; movl 32(%esp), %edx;"
            "movl 36(%esp), %esi; movl 40(%esp), %edi; movl 44(%esp), %ebp;"
            "int $0x80; popl %ebp; popl %edi; popl %esi; popl %ebx; retl");
}
#define NR(x64, x86) (x86)
#define TIME64(x64, x86) (x86)
#endif
#define lx_(n, a, b, c, d, e, f, ...)                                          \
    lx6(n, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))
#define lx(...) lx_(__VA_ARGS__, 0, 0, 0, 0, 0, 0, 0)

static void copy(void *to, const void *from, unsigned long n)
{
    char *d = to;
    const char *s = from;
    while (n--) {
        *d++ = *s++;
        __asm__ volatile("" : : : "memory");    /* not a call to memcpy() */
    }
}
static void clear(void *to, unsigned long n)
{
    for (volatile char *d = to; n--;) *d++ = 0;
}
static unsigned long length(const char *s)
{
    unsigned long n = 0;
    while (s[n]) n++;
    return n;
}
static void put_string(char *to, const char *from, unsigned long size)
{
    unsigned long n = length(from);
    copy(to, from, n < size ? n + 1 : size);
    to[size - 1] = 0;
}

static const char *translate(const char *path, char buf[2048])
{
    static const char *const map[][2] = {
        { "/System/Commands", "/bin" }, { "/Temporary", "/tmp" },
    };
    if (!path) return path;
    for (unsigned i = 0; i < 2; i++) {
        unsigned long n = length(map[i][0]), k = 0, m = length(map[i][1]);
        while (k < n && path[k] == map[i][0][k]) k++;
        if (k < n || (path[n] && path[n] != '/') || length(path) > 1500) continue;
        copy(buf, map[i][1], m);
        copy(buf + m, path + n, length(path + n) + 1);
        return buf;
    }
    return path;
}

/* --- Structures ---------------------------------------------------------- */
struct lx_statx {
    unsigned mask, blksize;
    unsigned long long attributes;
    unsigned nlink, uid, gid;
    unsigned short mode, pad;
    unsigned long long ino, size, blocks, attributes_mask;
    struct { long long sec; unsigned nsec; int pad; } atime, btime, ctime, mtime;
    unsigned rdev_major, rdev_minor, dev_major, dev_minor;
    unsigned long long spare[14];
};
static long do_stat(int fd, const char *path, int flags, struct stat *st)
{
    struct lx_statx x;
    if (!st) return -EFAULT;
    long r = lx(NR(332, 383), fd, path, flags, 0xfff, &x);
    if (r < 0) return r;
    clear(st, sizeof(*st));
    st->st_dev = (unsigned long long)x.dev_major << 20 | x.dev_minor;
    st->st_ino = x.ino;
    st->st_mode = x.mode;
    st->st_nlink = x.nlink;
    st->st_uid = x.uid;
    st->st_gid = x.gid;
    st->st_rdev = (unsigned long long)x.rdev_major << 20 | x.rdev_minor;
    st->st_size = (int64_t)x.size;
    st->st_blocks = (int64_t)x.blocks;
    st->st_blksize = x.blksize;
    st->st_atim = (struct timespec){ x.atime.sec, x.atime.nsec };
    st->st_mtim = (struct timespec){ x.mtime.sec, x.mtime.nsec };
    st->st_ctim = (struct timespec){ x.ctime.sec, x.ctime.nsec };
    st->st_birthtim = (struct timespec){ x.btime.sec, x.btime.nsec };
    return 0;
}

struct lx_rusage { struct { long sec, usec; } utime, stime; long v[14]; };
static long convert_rusage(long r, const struct lx_rusage *in, struct rusage *out)
{
    if (r < 0 || !out) return r;
    out->ru_utime = (struct timeval){ in->utime.sec, in->utime.usec };
    out->ru_stime = (struct timeval){ in->stime.sec, in->stime.usec };
    out->ru_maxrss = in->v[0];
    out->ru_minflt = in->v[4];
    out->ru_majflt = in->v[5];
    out->ru_inblock = in->v[7];
    out->ru_oublock = in->v[8];
    out->ru_nvcsw = in->v[12];
    out->ru_nivcsw = in->v[13];
    return r;
}

struct lx_termios { unsigned flags[4]; unsigned char line, cc[19]; };
static long do_ioctl(int fd, unsigned long cmd, long arg)
{
    struct lx_termios t;
    struct termios *u = (struct termios *)arg;
    if (cmd == TCGETS) {
        long r = lx(NR(16, 54), fd, 0x5401, &t);
        if (r < 0) return r;
        clear(u, sizeof(*u));
        copy(u, t.flags, 16);
        copy(u->c_cc, t.cc, 19);
        u->c_ispeed = u->c_ospeed = 38400;
        return 0;
    }
    if (cmd >= TCSETS && cmd <= TCSETSF) {
        lx(NR(16, 54), fd, 0x5401, &t);
        copy(t.flags, u, 16);
        copy(t.cc, u->c_cc, 19);
        return lx(NR(16, 54), fd, cmd, &t);
    }
    if (cmd == NETIF_GET || cmd == NETIF_SET) return -EOPNOTSUPP;
    return lx(NR(16, 54), fd, cmd, arg);
}

/* --- Signals ------------------------------------------------------------- */
struct lx_sigaction {
    void *handler;
    unsigned long flags;
    void (*restorer)(void);
    unsigned mask[2];
};
static struct sigaction actions[65];

/* Same names as in arch/<arch>/entry.asm, so that object stays out. */
void __sigreturn_trampoline(void);
_Noreturn void __thread_entry(void *arg);
_Noreturn void __thread_main(void *arg);

_Noreturn void __thread_entry(void *arg) { __thread_main(arg); }
__attribute__((naked)) void __sigreturn_trampoline(void)
{
#ifdef __x86_64__
    __asm__("movl $15, %eax; syscall");
#else
    __asm__("movl $173, %eax; int $0x80");
#endif
}
static void deliver(int sig, int *info, void *context)
{
    struct sigaction *act = &actions[sig];
    struct siginfo_min min = { .si_signo = sig, .si_code = info[2] };
    const int *fields = info + (sizeof(long) == 8 ? 4 : 3);
    if (sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE || sig == SIGTRAP) {
        copy(&min.si_addr, fields, sizeof(min.si_addr));
    } else {
        min.si_pid = fields[0];
        min.si_uid = (unsigned)fields[1];
    }
    if (act->sa_flags & SA_SIGINFO) act->sa_sigaction(sig, &min, context);
    else act->sa_handler(sig);
}
static long do_sigaction(int sig, const struct sigaction *act, struct sigaction *old)
{
    struct lx_sigaction k, was;
    if (sig < 1 || sig > 64) return -EINVAL;
    struct sigaction saved = actions[sig];
    if (act) {
        if (act->sa_handler != SIG_DFL && act->sa_handler != SIG_IGN) k.handler = (void *)deliver;
        else k.handler = (void *)act->sa_handler;
        k.flags = act->sa_flags | 0x04000000 | SA_SIGINFO;
        k.restorer = __sigreturn_trampoline;
        copy(k.mask, &act->sa_mask, 8);
    }
    long r = lx(NR(13, 174), sig, act ? &k : 0, &was, 8);
    if (r < 0) return r;
    if (act) actions[sig] = *act;
    if (old) {
        *old = saved;
        if (was.handler != (void *)deliver) {
            clear(old, sizeof(*old));
            old->sa_handler = (sighandler_t)was.handler;
        }
    }
    return 0;
}

/* --- Processes and threads ----------------------------------------------- */
static long do_exec(const char *path, char *const *argv, char *const *envp)
{
    char buf[2048];
    return lx(NR(59, 11), translate(path, buf), argv, envp);
}

static void spawn_child(const struct spawn_args *a, int report)
{
    long r = 0;
    if (a->flags & SPAWN_SETSID) lx(NR(112, 66));
    if (a->flags & SPAWN_SETPGID) r = lx(NR(109, 57), 0, a->pgid);
    if (r >= 0 && a->flags & SPAWN_SETNICE) r = lx(NR(141, 97), 0, 0, a->nice);
    if (r >= 0 && a->flags & SPAWN_SETCRED) {
        r = lx(NR(106, 214), a->gid);
        if (r >= 0) r = lx(NR(105, 213), a->uid);
    }
    if (a->flags & SPAWN_DEFSIGNALS)
        for (int s = 1; s < 32; s++) {
            struct sigaction act;
            clear(&act, sizeof(act));
            if (s != SIGKILL && s != SIGSTOP) do_sigaction(s, &act, 0);
        }
    if (r >= 0 && a->fdmap) {
        /* First out of the way (>= 512), then to the final numbers. */
        int moved[256];
        if (a->nfdmap > 256) r = -EINVAL;
        if ((report = (int)lx(NR(72, 221), report, F_DUPFD_CLOEXEC, 900)) < 0) lx(NR(231, 252), 127);
        for (unsigned i = 0; r >= 0 && i < a->nfdmap; i++)
            r = moved[i] = (int)lx(NR(72, 221), a->fdmap[i].parent_fd, F_DUPFD_CLOEXEC, 512);
        for (int fd = 0; r >= 0 && fd < 512; fd++) lx(NR(3, 6), fd);
        for (unsigned i = 0; r >= 0 && i < a->nfdmap; i++)
            r = lx(NR(292, 330), moved[i], a->fdmap[i].child_fd, 0);
    }
    if (r >= 0 && a->flags & SPAWN_SETCTTY) r = lx(NR(16, 54), 0, TIOCSCTTY, 0);
    char buf[2048];
    if (r >= 0 && a->cwd) r = lx(NR(80, 12), translate(a->cwd, buf));
    if (r >= 0) r = do_exec(a->path, a->argv, a->envp);
    int code = (int)r;
    lx(NR(1, 4), report, &code, sizeof(code));
    lx(NR(231, 252), 127);
}
static long do_spawn(const struct spawn_args *a)
{
    int ends[2], code = 0;
    long r = lx(NR(293, 331), ends, O_CLOEXEC);
    if (r < 0) return r;
    long pid = lx(NR(57, 2));
    if (!pid) spawn_child(a, ends[1]);
    lx(NR(3, 6), ends[1]);
    if (pid > 0) {
        do r = lx(NR(0, 3), ends[0], &code, sizeof(code));
        while (r == -EINTR);
        if (r == sizeof(code)) {
            lx(NR(61, 114), pid, 0, 0, 0);
            pid = code;
        }
    }
    lx(NR(3, 6), ends[0]);
    return pid;
}

#define CLONE_FLAGS 0x00010000 /* THREAD */ | 0x100 /* VM */ | 0x200 /* FS */ | 0x400 \
    /* FILES */ | 0x800 /* SIGHAND */ | 0x40000 /* SYSVSEM */ | 0x80000 /* SETTLS */  \
    | 0x100000 /* PARENT_SETTID */ | 0x200000 /* CHILD_CLEARTID */
static long do_thread(const struct thread_args *t)
{
    long r, flags = CLONE_FLAGS;
    int tid = 0, *ptr = t->tid_ptr ? t->tid_ptr : &tid;
    long *top = (long *)(((uintptr_t)t->stack + t->stack_size) & ~(uintptr_t)15);
#ifdef __x86_64__
    *--top = (long)t->arg;
    *--top = (long)t->entry;
    register long r10 __asm__("r10") = (long)ptr;
    register long r8 __asm__("r8") = (long)t->tls;
    __asm__ volatile("syscall; testq %%rax, %%rax; jnz 1f; popq %%rax; popq %%rdi; callq *%%rax; 1:"
                     : "=a"(r) : "a"(56L), "D"(flags), "S"(top), "d"(ptr), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
#else
    unsigned short gs;
    __asm__("movw %%gs, %0" : "=r"(gs));
    unsigned desc[4] = { gs >> 3, (unsigned)t->tls, 0xfffff, 0x51 };
    top -= 3;
    *--top = (long)t->arg;
    *--top = (long)t->entry;
    __asm__ volatile("pushl %%ebx; movl %2, %%ebx; int $0x80; testl %%eax, %%eax; jnz 1f;"
                     "popl %%eax; calll *%%eax; 1: popl %%ebx"
                     : "=a"(r) : "a"(120L), "r"(flags), "c"(top), "d"(ptr), "S"(desc), "D"(ptr)
                     : "memory");
#endif
    return r;
}
static long set_tls(uintptr_t base)
{
#ifdef __x86_64__
    return lx(158, 0x1002, base);
#else
    unsigned desc[4] = { ~0u, (unsigned)base, 0xfffff, 0x51 };
    long r = lx(243, desc);
    if (!r) __asm__ volatile("movw %w0, %%gs" : : "r"(desc[0] * 8 + 3));
    return r;
#endif
}

/* --- System information -------------------------------------------------- */
extern char **environ;
static int parse_dns(struct si_netif *net)      /* one interface for each server */
{
    static const char name[] = "MINIOS_DNS=";
    for (char **e = environ; e && *e; e++) {
        unsigned k = 0;
        while (name[k] && (*e)[k] == name[k]) k++;
        if (name[k]) continue;
        const char *s = *e + k;
        int count = 0;
        for (; *s && count < 2; count++, net++) {
            put_string(net->name, count ? "eth1" : "eth0", sizeof(net->name));
            net->up = net->running = 1;
            for (int i = 0; i < 4; i++) {
                unsigned v = 0;
                while (*s >= '0' && *s <= '9') v = v * 10 + (unsigned)(*s++ - '0');
                net->dns[i] = (uint8_t)v;
                if (*s == '.' || *s == ',') s++;
            }
        }
        return count;
    }
    return 0;
}
static long do_sysinfo(int what, void *buf, unsigned long size)
{
    union { struct si_system sys; struct si_memory mem; struct si_netif net[2]; } u;
    unsigned long n;
    struct { char f[6][65]; } name;
    struct timespec up;
    clear(&u, sizeof(u));
    switch (what) {
    case SYSINFO_SYSTEM:
        n = sizeof(u.sys);
        put_string(u.sys.os_name, "MiniOS", sizeof(u.sys.os_name));
        put_string(u.sys.version, "linux-test", sizeof(u.sys.version));
        lx(NR(63, 122), &name);
        put_string(u.sys.hostname, name.f[1], sizeof(u.sys.hostname));
        put_string(u.sys.arch, sizeof(long) == 8 ? "x86_64" : "i686", sizeof(u.sys.arch));
        lx(NR(228, 403), 1, &up);
        u.sys.uptime_ns = (uint64_t)up.tv_sec * 1000000000u + (uint64_t)up.tv_nsec;
        u.sys.ncpu = 1;
        u.sys.total_ram = 256u << 20;
        break;
    case SYSINFO_MEMORY:
        n = sizeof(u.mem);
        u.mem.total = 256u << 20;
        u.mem.free = 128u << 20;
        break;
    case SYSINFO_NETIFS:
        n = (unsigned long)parse_dns(u.net) * sizeof(u.net[0]);
        break;
    default:
        return -ENOSYS;
    }
    if (size >= n) copy(buf, &u, n);
    return (long)n;
}

static long do_uname(struct utsname *out)
{
    struct { char f[6][65]; } name;
    long r = lx(NR(63, 122), &name);
    if (r < 0) return r;
    copy(out, &name, sizeof(*out));
    put_string(out->sysname, "MiniOS", sizeof(out->sysname));
    return 0;
}

static long do_itimer(long which, const struct itimerval *value, struct itimerval *old)
{
    long in[4], out[4];
    if (value) {
        in[0] = (long)value->it_interval.tv_sec, in[1] = (long)value->it_interval.tv_usec;
        in[2] = (long)value->it_value.tv_sec, in[3] = (long)value->it_value.tv_usec;
    }
    long r = lx(NR(38, 104), which, value ? in : 0, out);
    if (r >= 0 && old) *old = (struct itimerval){ { out[0], out[1] }, { out[2], out[3] } };
    return r;
}

static long do_statfs(long r, const uint64_t *in64, struct statfs *out)
{
    if (r < 0) return r;
    clear(out, sizeof(*out));
#ifdef __x86_64__
    const long *v = (const long *)in64;
    out->f_bsize = (uint32_t)v[1];
    out->f_blocks = (uint64_t)v[2], out->f_bfree = (uint64_t)v[3], out->f_bavail = (uint64_t)v[4];
    out->f_files = (uint64_t)v[5], out->f_ffree = (uint64_t)v[6];
#else
    out->f_bsize = ((const uint32_t *)in64)[1];
    copy(&out->f_blocks, in64 + 1, 5 * sizeof(uint64_t));
#endif
    out->f_namelen = 255;
    put_string(out->f_fstype, "linux", sizeof(out->f_fstype));
    return 0;
}

/* --- Dispatch ------------------------------------------------------------ */
#define P(p) translate((const char *)(p), path1)
#define P2(p) translate((const char *)(p), path2)
#ifdef __x86_64__
#define OFF(lo, hi) (long)((uint32_t)(lo) | (uint64_t)(uint32_t)(hi) << 32)
#endif

long __syscall(long number, long a, long b, long c, long d, long e, long f)
{
    char path1[2048], path2[2048];
    struct lx_rusage ru;
    uint64_t block[32];
    long r;
    switch (number) {
    case SYS_ping: return SYS_PING_MAGIC;
    case SYS_exit_group: return lx(NR(231, 252), a);
    case SYS_thread_exit: return lx(NR(60, 1), a);
    case SYS_fork: return lx(NR(57, 2));
    case SYS_execve: return do_exec((const char *)a, (char *const *)b, (char *const *)c);
    case SYS_spawn: return do_spawn((const struct spawn_args *)a);
    case SYS_waitpid:
        r = lx(NR(61, 114), a, b, c, d ? &ru : 0);
        return convert_rusage(r, &ru, (struct rusage *)d);
    case SYS_kill: return lx(NR(62, 37), a, b);
    case SYS_tkill: return lx(NR(200, 238), a, b);
    case SYS_getpid: return lx(NR(39, 20));
    case SYS_getppid: return lx(NR(110, 64));
    case SYS_gettid: return lx(NR(186, 224));
    case SYS_setpgid: return lx(NR(109, 57), a, b);
    case SYS_getpgid: return lx(NR(121, 132), a);
    case SYS_setsid: return lx(NR(112, 66));
    case SYS_getsid: return lx(NR(124, 147), a);
    case SYS_sigaction: return do_sigaction((int)a, (const void *)b, (void *)c);
    case SYS_sigprocmask: return lx(NR(14, 175), a, b, c, 8);
    case SYS_sigsuspend: return lx(NR(130, 179), a, 8);
    case SYS_sigpending: return lx(NR(127, 176), a, 8);
    case SYS_thread_create: return do_thread((const struct thread_args *)a);
    case SYS_set_tls: return set_tls((uintptr_t)a);
    case SYS_set_tid_address: return lx(NR(218, 258), a);
    case SYS_futex: return lx(TIME64(202, 422), a, b, c, d);
    case SYS_sched_yield: return lx(NR(24, 158));
    case SYS_nanosleep: return lx(TIME64(230, 407), 1, 0, a, b);
    case SYS_setpriority: return lx(NR(141, 97), a, b, c);
    case SYS_getpriority: return lx(NR(140, 96), a, b);
    case SYS_getrusage:
        r = lx(NR(98, 77), a, &ru);
        return convert_rusage(r, &ru, (struct rusage *)b);
    case SYS_set_name: return lx(NR(157, 172), 15, a);
    case SYS_getuid: return lx(NR(102, 199));
    case SYS_geteuid: return lx(NR(107, 201));
    case SYS_getgid: return lx(NR(104, 200));
    case SYS_getegid: return lx(NR(108, 202));
    case SYS_setuid: return lx(NR(105, 213), a);
    case SYS_setgid: return lx(NR(106, 214), a);
    case SYS_getgroups: return lx(NR(115, 205), a, b);
    case SYS_setgroups: return lx(NR(116, 206), a, b);
    case SYS_umask: return lx(NR(95, 60), a);
    case SYS_setitimer: return do_itimer(a, (const void *)b, (void *)c);

#ifdef __x86_64__
    case SYS_mmap: return lx(9, a, b, c, d, e, (unsigned long)f << 12);
    case SYS_pread: return lx(17, a, b, c, OFF(d, e));
    case SYS_pwrite: return lx(18, a, b, c, OFF(d, e));
    case SYS_truncate: return lx(76, P(a), OFF(b, c));
    case SYS_ftruncate: return lx(77, a, OFF(b, c));
    case SYS_lseek:
        r = lx(8, a, OFF(b, c), d);
        if (r < 0) return r;
        *(int64_t *)e = r;
        return 0;
#else
    case SYS_mmap: return lx(192, a, b, c, d, e, f);
    case SYS_pread: return lx(180, a, b, c, d, e);
    case SYS_pwrite: return lx(181, a, b, c, d, e);
    case SYS_truncate: return lx(193, P(a), b, c);
    case SYS_ftruncate: return lx(194, a, b, c);
    case SYS_lseek: return lx(140, a, c, b, e, d);
#endif
    case SYS_munmap: return lx(NR(11, 91), a, b);
    case SYS_mprotect: return lx(NR(10, 125), a, b, c);
    case SYS_msync: return lx(NR(26, 144), a, b, c);
    case SYS_shm_create:
        r = lx(NR(319, 356), a ? (const char *)a : "shm", 1);
        if (r >= 0 && lx(NR(77, 93), r, b) < 0) lx(NR(3, 6), r), r = -ENOMEM;
        return r;

    case SYS_open: return lx(NR(2, 5), P(a), b | NR(0, 0x8000), c);
    case SYS_close: return lx(NR(3, 6), a);
    case SYS_read: return lx(NR(0, 3), a, b, c);
    case SYS_write: return lx(NR(1, 4), a, b, c);
    case SYS_readv: return lx(NR(19, 145), a, b, c);
    case SYS_writev: return lx(NR(20, 146), a, b, c);
    case SYS_stat: return do_stat(-100, P(a), 0, (struct stat *)b);
    case SYS_lstat: return do_stat(-100, P(a), 0x100, (struct stat *)b);
    case SYS_fstat: return do_stat((int)a, "", 0x1000, (struct stat *)b);
    case SYS_getdents: return lx(NR(217, 220), a, b, c);        /* same record layout */
    case SYS_mkdir: return lx(NR(83, 39), P(a), b);
    case SYS_rmdir: return lx(NR(84, 40), P(a));
    case SYS_unlink: return lx(NR(87, 10), P(a));
    case SYS_rename: return lx(NR(82, 38), P(a), P2(b));
    case SYS_link: return lx(NR(86, 9), P(a), P2(b));
    case SYS_symlink: return lx(NR(88, 83), a, P2(b));
    case SYS_readlink: return lx(NR(89, 85), P(a), b, c);
    case SYS_chmod: return lx(NR(90, 15), P(a), b);
    case SYS_fchmod: return lx(NR(91, 94), a, b);
    case SYS_chown: return lx(NR(92, 212), P(a), b, c);
    case SYS_lchown: return lx(NR(94, 198), P(a), b, c);
    case SYS_fchown: return lx(NR(93, 207), a, b, c);
    case SYS_utimens: return lx(TIME64(280, 412), -100, P(a), b, c);
    case SYS_access: return lx(NR(21, 33), P(a), b);
    case SYS_chdir: return lx(NR(80, 12), P(a));
    case SYS_fchdir: return lx(NR(81, 133), a);
    case SYS_getcwd: return lx(NR(79, 183), a, b);
    case SYS_dup: return lx(NR(32, 41), a);
    case SYS_dup3: return lx(NR(292, 330), a, b, c);
    case SYS_fcntl: return lx(NR(72, 221), a, b, c);
    case SYS_ioctl: return do_ioctl((int)a, (unsigned long)b, c);
    case SYS_pipe2: return lx(NR(293, 331), a, b);
    case SYS_poll:
        if (c) copy(block, (const void *)c, sizeof(struct timespec));   /* Linux updates it */
        return lx(TIME64(271, 414), a, b, c ? block : 0, 0, 8);
    case SYS_fsync: return lx(NR(74, 118), a);
    case SYS_sync: return lx(NR(162, 36));
    case SYS_statfs:
        r = NR(lx(137, P(a), block), lx(268, P(a), 84, block));
        return do_statfs(r, block, (struct statfs *)b);
    case SYS_fstatfs:
        r = NR(lx(138, a, block), lx(269, a, 84, block));
        return do_statfs(r, block, (struct statfs *)b);
    case SYS_mknod: return lx(NR(133, 14), P(a), b, c);
    case SYS_flock: return lx(NR(73, 143), a, b);

    case SYS_socket: return lx(NR(41, 359), a, b, c);
    case SYS_socketpair: return lx(NR(53, 360), a, b, c, d);
    case SYS_bind: return lx(NR(49, 361), a, b, c);
    case SYS_connect: return lx(NR(42, 362), a, b, c);
    case SYS_listen: return lx(NR(50, 363), a, b);
    case SYS_accept4: return lx(NR(288, 364), a, b, c, d);
    case SYS_getsockopt:
    case SYS_setsockopt:
        if (b == SOL_SOCKET && sizeof(long) == 4 && (c == SO_RCVTIMEO || c == SO_SNDTIMEO))
            c += 46;                    /* the variants with 64-bit time */
        return lx(number == SYS_getsockopt ? NR(55, 365) : NR(54, 366), a, b, c, d, e);
    case SYS_getsockname: return lx(NR(51, 367), a, b, c);
    case SYS_getpeername: return lx(NR(52, 368), a, b, c);
    case SYS_sendto: return lx(NR(44, 369), a, b, c, d, e, f);
    case SYS_sendmsg: return lx(NR(46, 370), a, b, c);
    case SYS_recvfrom: return lx(NR(45, 371), a, b, c, d, e, f);
    case SYS_recvmsg: return lx(NR(47, 372), a, b, c);
    case SYS_shutdown: return lx(NR(48, 373), a, b);

    case SYS_clock_gettime: return lx(TIME64(228, 403), a, b);
    case SYS_clock_settime: return -EPERM;
    case SYS_clock_getres: return lx(TIME64(229, 406), a, b);
    case SYS_uname: return do_uname((struct utsname *)a);
    case SYS_sysinfo: return do_sysinfo((int)a, (void *)b, (unsigned long)c);
    case SYS_getrandom: return lx(NR(318, 355), a, b, c);
    case SYS_klog:
    case SYS_reboot:
    case SYS_mount:
    case SYS_umount:
    case SYS_sethostname: return -EPERM;
    }
    return -ENOSYS;
}
