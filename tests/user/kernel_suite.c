/* Kernel tests that run in user mode, as init: processes, exec, signals,
 * memory, threads.  Every test runs in a child of its own, so a test that
 * crashes or hangs is a failed test and not the end of the run.
 *
 *     [UTEST] PASS name / FAIL name: reason       per test
 *     [UTEST] DONE passed=N failed=M              then the machine powers off
 *
 * "utest=prefix" on the kernel command line selects tests by name. */
#include "kernel_test.h"

#ifdef __x86_64__
#define KERNEL_ADDRESS 0xFFFFFFFF80100000ul
#define TLS_WORD(out) __asm__ volatile("mov %%fs:0, %0" : "=r"(out))
#else
#define KERNEL_ADDRESS 0xC0100000ul
#define TLS_WORD(out) __asm__ volatile("mov %%gs:0, %0" : "=r"(out))
#endif
#define PAGE 4096ul

/* --- Small helpers -------------------------------------------------------------- */
static void msleep(unsigned ms)
{
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000l};
    while (SC(SYS_nanosleep, &ts, &ts) == -EINTR) {}
}
static uint64_t now_ms(void)
{
    struct timespec ts;
    SC(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
static long self(void) { return SC(SYS_getpid); }
static void *map(size_t size, int prot, int flags)
{
    return (void *)SC(SYS_mmap, 0, size, prot, flags | MAP_ANONYMOUS, -1, 0);
}
static int map_failed(void *p) { return (uintptr_t)p >= (uintptr_t)-4095; }
/* Wait for one child; -1 when that fails. */
static int wait_for(long pid)
{
    int status = -1;
    long r;
    while ((r = SC(SYS_waitpid, pid, &status, 0, 0)) == -EINTR) {}
    return r == pid ? status : -1;
}
/* Run fn in a child and return its wait status; a failed CHECK in the child
 * makes it exit with 1. */
static int in_child(void (*fn)(void))
{
    long pid = SC(SYS_fork);
    if (pid == 0) {
        kt_failures = 0;
        fn();
        kt_exit(kt_failures ? 1 : 0);
    }
    return pid < 0 ? -1 : wait_for(pid);
}
#define CHECK_KILLED(fn, sig)                                                  \
    do {                                                                       \
        int kt_s = in_child(fn);                                               \
        if (!WIFSIGNALED(kt_s) || WTERMSIG(kt_s) != (sig)) {                   \
            kt_failures++;                                                     \
            kt_log("[UTEST] CHECK %s:%d: %s should die of signal %d, status 0x%x", \
                   __FILE__, __LINE__, #fn, (int)(sig), kt_s);                 \
        }                                                                      \
    } while (0)
#define CHECK_OK(fn) CHECK_EQ(in_child(fn), 0)

static void handle(int sig, void (*fn)(int, struct siginfo_min *, void *), uint32_t flags)
{
    struct sigaction sa = {.sa_sigaction = fn, .sa_flags = flags | SA_SIGINFO,
                           .sa_restorer = kt_restorer};
    CHECK_EQ(SC(SYS_sigaction, sig, &sa, 0), 0);
}
static void disposition(int sig, sighandler_t what)
{
    struct sigaction sa = {.sa_handler = what};
    CHECK_EQ(SC(SYS_sigaction, sig, &sa, 0), 0);
}

/* Everything until all writers have closed; always terminated. */
static long read_all(int fd, char *out, size_t size)
{
    size_t n = 0;
    long r;
    while (n + 1 < size && (r = SC(SYS_read, fd, out + n, size - 1 - n)) > 0) n += (size_t)r;
    out[n] = 0;
    return (long)n;
}

/* Spawn /helper (or another program) with its output in `out`; returns the
 * wait status or a negative error. */
static long run_program(const char *path, char *const argv[], char *const envp[], char *out,
                        size_t size, const struct spawn_args *extra)
{
    int fds[2];
    if (SC(SYS_pipe2, fds, 0)) return -1;
    struct spawn_fdmap fdmap[] = {{fds[1], 1}, {2, 2}};
    struct spawn_args sa = {0};
    if (extra) sa = *extra;
    sa.path = path, sa.argv = argv, sa.envp = envp;
    sa.fdmap = fdmap, sa.nfdmap = 2;
    long pid = SC(SYS_spawn, &sa);
    SC(SYS_close, fds[1]);
    if (out && size) out[0] = 0;
    if (pid > 0 && out) read_all(fds[0], out, size);
    SC(SYS_close, fds[0]);
    return pid > 0 ? wait_for(pid) : pid;
}
static long helper(char *out, size_t size, const char *a1, const char *a2, const char *a3)
{
    char *argv[] = {"/helper", (char *)a1, (char *)a2, (char *)a3, 0};
    return run_program("/helper", argv, 0, out, size, 0);
}

static long write_file(const char *path, const void *data, size_t n, int mode)
{
    long fd = SC(SYS_open, path, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) return fd;
    long r = SC(SYS_write, fd, data, n);
    SC(SYS_close, fd);
    if (r == (long)n) r = SC(SYS_chmod, path, mode);    /* not subject to the umask */
    return r < 0 ? r : 0;
}
static long copy_file(const char *from, const char *to, int mode)
{
    static char buf[4096];
    long in = SC(SYS_open, from, O_RDONLY, 0), out = SC(SYS_open, to, O_WRONLY | O_CREAT | O_TRUNC, mode);
    long r = in < 0 ? in : out < 0 ? out : 0;
    while (!r) {
        long n = SC(SYS_read, in, buf, sizeof(buf));
        if (n <= 0) {
            r = n;
            break;
        }
        if (SC(SYS_write, out, buf, n) != n) r = -EIO;
    }
    if (in >= 0) SC(SYS_close, in);
    if (out >= 0) SC(SYS_close, out);
    if (!r) r = SC(SYS_chmod, to, mode);
    return r;
}

/* --- Threads ---------------------------------------------------------------------- */
#define THREAD_STACK (64 * 1024)
static long thread_start(void (*fn)(void *), void *arg, int *tid_ptr, uintptr_t tls)
{
    void *stack = map(THREAD_STACK, PROT_READ | PROT_WRITE, MAP_PRIVATE);
    if (map_failed(stack)) return -ENOMEM;
    struct thread_args a = {fn, arg, stack, THREAD_STACK, tls, tid_ptr};
    return SC(SYS_thread_create, &a);
}
/* The kernel clears the word and wakes us when the thread is gone. */
static void thread_join(int *tid_ptr)
{
    int tid;
    while ((tid = __atomic_load_n(tid_ptr, __ATOMIC_SEQ_CST)) != 0)
        SC(SYS_futex, tid_ptr, FUTEX_WAIT, tid, 0);
}
static void lock(int *m)
{
    while (__atomic_exchange_n(m, 1, __ATOMIC_SEQ_CST)) SC(SYS_futex, m, FUTEX_WAIT, 1, 0);
}
static void unlock(int *m)
{
    __atomic_store_n(m, 0, __ATOMIC_SEQ_CST);
    SC(SYS_futex, m, FUTEX_WAKE, 1, 0);
}

/* ====================================================================================
 * proc_: isolation
 * ==================================================================================== */
static void f_null_write(void) { *(volatile int *)8 = 1; }
static void f_null_read(void) { (void)*(volatile int *)0; }
static void f_kernel_read(void) { (void)*(volatile char *)KERNEL_ADDRESS; }
static void f_kernel_write(void) { *(volatile char *)KERNEL_ADDRESS = 0; }
static void f_kernel_jump(void) { ((void (*)(void))KERNEL_ADDRESS)(); }
static void f_text_write(void) { *(volatile char *)(uintptr_t)f_null_read = (char)0x90; }
static void f_stack_exec(void)
{
    volatile unsigned char code[16] = {0xc3};   /* ret */
    ((void (*)(void))(uintptr_t)code)();
}
static unsigned char data_code[16] = {0xc3};
static void f_data_exec(void) { ((void (*)(void))(uintptr_t)data_code)(); }
static void f_heap_exec(void)
{
    unsigned char *p = map(PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE);
    p[0] = 0xc3;
    ((void (*)(void))(uintptr_t)p)();
}
static void f_unmapped_jump(void) { ((void (*)(void))0x1000)(); }
static void f_cli(void) { __asm__ volatile("cli"); }
static void f_hlt(void) { __asm__ volatile("hlt"); }
static void f_port_in(void) { __asm__ volatile("inb $0x60, %%al" : : : "eax"); }
static void f_port_out(void) { __asm__ volatile("outb %%al, $0x64" : : "a"(0xfe)); }
#ifdef __x86_64__
static void f_read_cr0(void) { __asm__ volatile("mov %%cr0, %%rax" : : : "rax"); }
static void f_write_cr3(void) { __asm__ volatile("xor %%eax, %%eax; mov %%rax, %%cr3" : : : "rax"); }
#else
static void f_read_cr0(void) { __asm__ volatile("mov %%cr0, %%eax" : : : "eax"); }
static void f_write_cr3(void) { __asm__ volatile("xor %%eax, %%eax; mov %%eax, %%cr3" : : : "eax"); }
#endif
static void f_lidt(void)
{
    static const char zero[16];
    __asm__ volatile("lidt %0" : : "m"(zero));
}
static void f_wrmsr(void) { __asm__ volatile("wrmsr" : : "a"(0), "d"(0), "c"(0xC0000080)); }
static void f_kernel_segment(void) { __asm__ volatile("mov %0, %%ds" : : "r"((unsigned short)0x10)); }
static void f_int_other(void) { __asm__ volatile("int $0x81"); }
static void f_int_irq(void) { __asm__ volatile("int $0x20"); }      /* the timer's vector */
static void f_int_fault(void) { __asm__ volatile("int $14"); }      /* a faked page fault */
static void f_iopl(void)
{
    /* Asking for I/O privilege through the flags must change nothing. */
#ifdef __x86_64__
    __asm__ volatile("pushfq; orq $0x3000, (%%rsp); popfq; cli" : : : "cc", "memory");
#else
    __asm__ volatile("pushfl; orl $0x3000, (%%esp); popfl; cli" : : : "cc", "memory");
#endif
}
static void f_breakpoint(void) { __asm__ volatile("int3"); }
static void f_illegal(void) { __asm__ volatile("ud2"); }
static void f_divide(void)
{
    volatile int number = 100, zero = 0;
    volatile int r = number / zero;
    (void)r;
}
static void f_sigreturn(void) { SC(SYS_sigreturn); }
static int deep(volatile int n)
{
    volatile char pad[2048];
    pad[0] = (char)n;
    if (n < 0) return 0;                        /* never: the stack ends first */
    return deep(n + 1) + pad[0];
}
static void f_stack_overflow(void) { deep(0); }
#ifdef __x86_64__
static void f_noncanonical_read(void) { (void)*(volatile char *)0x0000800000000000ul; }
static void f_noncanonical_jump(void) { ((void (*)(void))0x0000800000000000ul)(); }
#endif

static void t_isolation_memory(void)
{
    CHECK_KILLED(f_null_write, SIGSEGV);
    CHECK_KILLED(f_null_read, SIGSEGV);
    CHECK_KILLED(f_kernel_read, SIGSEGV);
    CHECK_KILLED(f_kernel_write, SIGSEGV);
    CHECK_KILLED(f_kernel_jump, SIGSEGV);
    CHECK_KILLED(f_text_write, SIGSEGV);
    CHECK_KILLED(f_stack_exec, SIGSEGV);
    CHECK_KILLED(f_data_exec, SIGSEGV);
    CHECK_KILLED(f_heap_exec, SIGSEGV);
    CHECK_KILLED(f_unmapped_jump, SIGSEGV);
    CHECK_KILLED(f_stack_overflow, SIGSEGV);
    CHECK_KILLED(f_sigreturn, SIGSEGV);
#ifdef __x86_64__
    CHECK_KILLED(f_noncanonical_read, SIGSEGV);
    CHECK_KILLED(f_noncanonical_jump, SIGSEGV);
#endif
    /* And the system goes on as if nothing had happened. */
    CHECK_EQ(SC(SYS_ping), (long)SYS_PING_MAGIC);
}
static void t_isolation_instructions(void)
{
    CHECK_KILLED(f_cli, SIGSEGV);
    CHECK_KILLED(f_hlt, SIGSEGV);
    CHECK_KILLED(f_port_in, SIGSEGV);
    CHECK_KILLED(f_port_out, SIGSEGV);
    CHECK_KILLED(f_read_cr0, SIGSEGV);
    CHECK_KILLED(f_write_cr3, SIGSEGV);
    CHECK_KILLED(f_lidt, SIGSEGV);
    CHECK_KILLED(f_wrmsr, SIGSEGV);
    CHECK_KILLED(f_kernel_segment, SIGSEGV);
    CHECK_KILLED(f_int_other, SIGSEGV);
    CHECK_KILLED(f_int_irq, SIGSEGV);
    CHECK_KILLED(f_int_fault, SIGSEGV);
    CHECK_KILLED(f_iopl, SIGSEGV);
    CHECK_KILLED(f_breakpoint, SIGTRAP);
    CHECK_KILLED(f_illegal, SIGILL);
    CHECK_KILLED(f_divide, SIGFPE);
}

/* --- fork ---------------------------------------------------------------------------- */
enum { COW_BYTES = 300 * 1024 };
static unsigned char cow_static[COW_BYTES];
static int filled(const unsigned char *p, unsigned char v)
{
    for (size_t i = 0; i < COW_BYTES; i++)
        if (p[i] != (unsigned char)(v + i)) return 0;
    return 1;
}
static void fill(unsigned char *p, unsigned char v)
{
    for (size_t i = 0; i < COW_BYTES; i++) p[i] = (unsigned char)(v + i);
}
static void t_fork_cow(void)
{
    unsigned char *heap = map(COW_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE);
    volatile int on_stack = 111;
    int to_child[2], to_parent[2];
    char byte = 0;
    CHECK(!map_failed(heap));
    CHECK_EQ(SC(SYS_pipe2, to_child, 0), 0);
    CHECK_EQ(SC(SYS_pipe2, to_parent, 0), 0);
    fill(heap, 1);
    fill(cow_static, 2);
    long pid = SC(SYS_fork);
    CHECK(pid >= 0);
    if (pid == 0) {
        /* The child sees the parent's data, and its changes are its own. */
        int bad = !filled(heap, 1) || !filled(cow_static, 2) || on_stack != 111;
        fill(heap, 50);
        fill(cow_static, 60);
        on_stack = 222;
        SC(SYS_write, to_parent[1], &byte, 1);
        SC(SYS_read, to_child[0], &byte, 1);            /* the parent wrote meanwhile */
        bad |= !filled(heap, 50) || !filled(cow_static, 60) || on_stack != 222;
        kt_exit(bad);
    }
    CHECK_EQ(SC(SYS_read, to_parent[0], &byte, 1), 1);
    CHECK(filled(heap, 1) && filled(cow_static, 2) && on_stack == 111);
    fill(heap, 90);
    fill(cow_static, 100);
    on_stack = 333;
    CHECK_EQ(SC(SYS_write, to_child[1], &byte, 1), 1);
    CHECK_EQ(wait_for(pid), 0);
    CHECK(filled(heap, 90) && filled(cow_static, 100) && on_stack == 333);

    /* A chain of forks: every generation keeps its own copy. */
    volatile int generation = 0;
    int level = 0;
    for (; level < 6; level++) {
        pid = SC(SYS_fork);
        if (pid < 0) kt_exit(1);
        if (pid != 0) break;                    /* this level waits for the next */
        generation++;
    }
    if (level == 6) kt_exit(generation == 6 ? 0 : 1);
    int status = wait_for(pid);
    if (level > 0) kt_exit(status == 0 && generation == level ? 0 : 1);
    CHECK_EQ(status, 0);
    CHECK_EQ(generation, 0);
}

static void t_fork_inherits(void)
{
    /* Identity, descriptors and signal state come along; pending signals
     * and the pid do not. */
    sigset_t block = 1ull << (SIGUSR1 - 1), mask = 0;
    int fds[2];
    long me = SC(SYS_getpid);
    CHECK_EQ(SC(SYS_pipe2, fds, 0), 0);
    CHECK_EQ(SC(SYS_sigprocmask, SIG_BLOCK, &block, 0), 0);
    CHECK_EQ(SC(SYS_kill, me, SIGUSR1), 0);             /* stays pending here */
    CHECK_EQ(SC(SYS_umask, 027), 022);
    long pid = SC(SYS_fork);
    if (pid == 0) {
        sigset_t pending = ~0ull;
        int bad = SC(SYS_getpid) == me || SC(SYS_getppid) != me || SC(SYS_gettid) != SC(SYS_getpid);
        SC(SYS_sigprocmask, SIG_BLOCK, 0, &mask);
        SC(SYS_sigpending, &pending);
        bad |= mask != block || pending != 0;
        bad |= SC(SYS_umask, 0) != 027;
        bad |= SC(SYS_write, fds[1], "x", 1) != 1;
        kt_exit(bad);
    }
    char c = 0;
    CHECK(pid > 0 && pid != me);
    CHECK_EQ(wait_for(pid), 0);
    CHECK_EQ(SC(SYS_read, fds[0], &c, 1), 1);
    CHECK_EQ(c, 'x');
}

/* --- wait ------------------------------------------------------------------------------ */
static void t_wait(void)
{
    int status = 0;
    struct rusage ru;
    CHECK_EQ(SC(SYS_waitpid, -1, &status, 0, 0), -ECHILD);
    CHECK_EQ(SC(SYS_waitpid, -1, &status, WNOHANG, 0), -ECHILD);
    CHECK_EQ(SC(SYS_waitpid, -1, &status, 0x40, 0), -EINVAL);

    /* Every exit status arrives as it was given. */
    for (int code = 0; code < 256; code += 51) {
        long pid = SC(SYS_fork);
        if (pid == 0) kt_exit(code);
        status = wait_for(pid);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == code);
    }
    /* WNOHANG does not wait; a specific pid ignores the others. */
    long slow = SC(SYS_fork);
    if (slow == 0) {
        msleep(150);
        kt_exit(7);
    }
    long quick = SC(SYS_fork);
    if (quick == 0) kt_exit(8);
    CHECK_EQ(SC(SYS_waitpid, slow, &status, WNOHANG, 0), 0);
    CHECK_EQ(SC(SYS_waitpid, slow + 1000, &status, 0, 0), -ECHILD);
    CHECK_EQ(SC(SYS_waitpid, -1, &status, 0, &ru), quick);
    CHECK_EQ(WEXITSTATUS(status), 8);
    CHECK_EQ(SC(SYS_waitpid, slow, &status, 0, 0), slow);
    CHECK_EQ(WEXITSTATUS(status), 7);
    CHECK_EQ(SC(SYS_waitpid, slow, &status, 0, 0), -ECHILD);    /* only once */
    CHECK_EQ(SC(SYS_waitpid, -1, (int *)8, WNOHANG, 0), -ECHILD);

    /* By process group. */
    long a = SC(SYS_fork);
    if (a == 0) {
        SC(SYS_setpgid, 0, 0);
        msleep(60);
        kt_exit(1);
    }
    CHECK_EQ(SC(SYS_setpgid, a, a), 0);                 /* both sides set it: no race */
    long b = SC(SYS_fork);
    if (b == 0) {
        msleep(20);
        kt_exit(2);
    }
    CHECK_EQ(SC(SYS_waitpid, -a, &status, 0, 0), a);
    CHECK_EQ(SC(SYS_waitpid, 0, &status, 0, 0), b);     /* our own group */

    /* The times of a child that worked are reported and add up. */
    long worker = SC(SYS_fork);
    if (worker == 0) {
        uint64_t end = now_ms() + 60;
        while (now_ms() < end) {}
        kt_exit(0);
    }
    CHECK_EQ(SC(SYS_waitpid, worker, &status, 0, &ru), worker);
    int64_t used = (ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) * 1000000 + ru.ru_utime.tv_usec +
                   ru.ru_stime.tv_usec;
    CHECK(used >= 30000 && used < 5000000);
    CHECK(ru.ru_maxrss > 0 && ru.ru_minflt > 0);
    CHECK_EQ(SC(SYS_getrusage, RUSAGE_CHILDREN, &ru), 0);
    CHECK(ru.ru_utime.tv_sec * 1000000 + ru.ru_utime.tv_usec + ru.ru_stime.tv_usec >= 30000);
    CHECK_EQ(SC(SYS_getrusage, RUSAGE_SELF, &ru), 0);
    CHECK(ru.ru_maxrss > 0);
    CHECK_EQ(SC(SYS_getrusage, 5, &ru), -EINVAL);
    CHECK_EQ(SC(SYS_getrusage, RUSAGE_SELF, 8), -EFAULT);
}

static void t_orphans(void)
{
    /* A grandchild whose parent died belongs to init, which reaps it: the
     * runner (pid 1) collects everything it does not know. */
    int fds[2];
    CHECK_EQ(SC(SYS_pipe2, fds, 0), 0);
    long pid = SC(SYS_fork);
    if (pid == 0) {
        if (SC(SYS_fork) == 0) {
            msleep(80);                         /* the parent is long gone */
            int ppid = (int)SC(SYS_getppid);
            SC(SYS_write, fds[1], &ppid, sizeof(ppid));
            kt_exit(0);
        }
        kt_exit(0);
    }
    int ppid = 0;
    CHECK_EQ(wait_for(pid), 0);
    CHECK_EQ(SC(SYS_read, fds[0], &ppid, sizeof(ppid)), (long)sizeof(ppid));
    CHECK_EQ(ppid, 1);
}

/* --- Sessions, groups, identities --------------------------------------------------------- */
static void t_groups_sessions(void)
{
    long me = SC(SYS_getpid), group = SC(SYS_getpgid, 0), session = SC(SYS_getsid, 0);
    CHECK(group > 0 && session > 0);
    CHECK_EQ(SC(SYS_getpgid, me), group);
    CHECK_EQ(SC(SYS_getpgid, 999999), -ESRCH);
    CHECK_EQ(SC(SYS_getsid, 999999), -ESRCH);
    CHECK_EQ(SC(SYS_setpgid, 0, -1), -EINVAL);
    CHECK_EQ(SC(SYS_setpgid, 1, 0), -ESRCH);            /* not our child */
    CHECK_EQ(SC(SYS_setpgid, 0, 999999), -EPERM);       /* no such group here */
    CHECK_EQ(SC(SYS_setpgid, 0, 0), 0);                 /* a group of our own */
    CHECK_EQ(SC(SYS_getpgid, 0), me);
    CHECK_EQ(SC(SYS_setsid), -EPERM);                   /* group leaders cannot */
    long pid = SC(SYS_fork);
    if (pid == 0) {
        long self = SC(SYS_getpid);
        int bad = SC(SYS_getpgid, 0) != me || SC(SYS_getsid, 0) != session;
        bad |= SC(SYS_setsid) != self || SC(SYS_getsid, 0) != self || SC(SYS_getpgid, 0) != self;
        bad |= SC(SYS_setpgid, 0, me) != -EPERM;        /* session leader stays put */
        kt_exit(bad);
    }
    CHECK_EQ(wait_for(pid), 0);
    /* A child may be moved until it has executed a program. */
    pid = SC(SYS_fork);
    if (pid == 0) {
        char *argv[] = {"/helper", "sleep", "5", 0};
        msleep(40);
        SC(SYS_execve, "/helper", argv, 0);
        kt_exit(1);
    }
    CHECK_EQ(SC(SYS_setpgid, pid, pid), 0);
    CHECK_EQ(SC(SYS_getpgid, pid), pid);
    msleep(150);
    CHECK_EQ(SC(SYS_setpgid, pid, me), -EACCES);
    CHECK_EQ(SC(SYS_kill, -pid, SIGKILL), 0);           /* by group */
    CHECK_EQ(WTERMSIG(wait_for(pid)), SIGKILL);
    CHECK_EQ(SC(SYS_kill, -pid, SIGKILL), -ESRCH);
}

static void t_credentials(void)
{
    uint32_t groups[4] = {10, 20, 30, 0}, got[20];
    CHECK_EQ(SC(SYS_getuid), 0);
    CHECK_EQ(SC(SYS_geteuid), 0);
    CHECK_EQ(SC(SYS_setgroups, 3, groups), 0);
    CHECK_EQ(SC(SYS_getgroups, 0, 0), 3);
    CHECK_EQ(SC(SYS_getgroups, 2, got), -EINVAL);
    CHECK_EQ(SC(SYS_getgroups, 20, got), 3);
    CHECK(got[0] == 10 && got[2] == 30);
    CHECK_EQ(SC(SYS_setgroups, 17, groups), -EINVAL);
    CHECK_EQ(SC(SYS_setgroups, 3, 8), -EFAULT);
    CHECK_EQ(SC(SYS_setgid, 600), 0);
    CHECK_EQ(SC(SYS_setuid, 500), 0);                   /* root: gone for good */
    CHECK_EQ(SC(SYS_getuid), 500);
    CHECK_EQ(SC(SYS_geteuid), 500);
    CHECK_EQ(SC(SYS_getgid), 600);
    CHECK_EQ(SC(SYS_setuid, 0), -EPERM);
    CHECK_EQ(SC(SYS_setgid, 0), -EPERM);
    CHECK_EQ(SC(SYS_setuid, 500), 0);
    CHECK_EQ(SC(SYS_setgroups, 0, 0), -EPERM);
    /* What only root may do. */
    struct timespec ts = {1000, 0};
    CHECK_EQ(SC(SYS_clock_settime, CLOCK_REALTIME, &ts), -EPERM);
    CHECK_EQ(SC(SYS_sethostname, "x", 1), -EPERM);
    CHECK_EQ(SC(SYS_reboot, REBOOT_MAGIC, REBOOT_HALT), -EPERM);
    CHECK_EQ(SC(SYS_klog, KLOG_WRITE, "x", 1), -EPERM);
    CHECK_EQ(SC(SYS_setpriority, PRIO_PROCESS, 0, -5), -EACCES);
    CHECK_EQ(SC(SYS_kill, 1, SIGTERM), -EPERM);
    CHECK_EQ(SC(SYS_kill, 1, 0), -EPERM);
    struct spawn_args sa = {.path = "/helper", .flags = SPAWN_SETCRED};
    CHECK_EQ(SC(SYS_spawn, &sa), -EPERM);
    /* Not ours to execute, nor to read. */
    char *argv[] = {"/root-only", 0};
    CHECK_EQ(SC(SYS_execve, "/root-only", argv, 0), -EACCES);
    kt_exit(kt_failures ? 1 : 0);                       /* cannot log any more */
}

/* --- exec ----------------------------------------------------------------------------------- */
static long exec_status(const char *path, char *const argv[], char *const envp[])
{
    long pid = SC(SYS_fork);
    if (pid == 0) {
        long r = SC(SYS_execve, path, argv, envp);
        kt_exit(100 + (int)-r);                         /* 100 + errno */
    }
    return wait_for(pid);
}
#define EXEC_FAILS(path, argv, error) CHECK_EQ(WEXITSTATUS(exec_status(path, argv, 0)), 100 + (error))

static void t_exec_arguments(void)
{
    char *argv[] = {"/helper", "args", "one", "two words", "", "last", 0};
    char *envp[] = {"A=1", "B=two", 0};
    CHECK_EQ(WEXITSTATUS(exec_status("/helper", argv, envp)), 42);
    char *auxv[] = {"/helper", "auxv", 0};
    CHECK_EQ(exec_status("/helper", auxv, envp), 0);
    char *memory[] = {"/helper", "memory", 0};
    CHECK_EQ(exec_status("/helper", memory, 0), 0);
    /* No arguments at all is allowed. */
    char *none[] = {0};
    CHECK_EQ(WEXITSTATUS(exec_status("/helper", none, 0)), 99);
    CHECK_EQ(WEXITSTATUS(exec_status("/helper", 0, 0)), 99);

    /* Many arguments, and one as large as the limit allows. */
    enum { MANY = 2000, BIG = 200 * 1024 };
    char **many = map((MANY + 4) * sizeof(char *), PROT_READ | PROT_WRITE, MAP_PRIVATE);
    char *big = map(BIG + PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE);
    CHECK(!map_failed(many) && !map_failed(big));
    many[0] = "/helper", many[1] = "argc", many[2] = "2000";
    for (int i = 3; i < MANY; i++) many[i] = "x";
    many[MANY] = 0;
    CHECK_EQ(exec_status("/helper", many, 0), 0);
    kt_memset(big, 'a', BIG);
    char *large[] = {"/helper", "arglen", big, "204800", 0};
    CHECK_EQ(exec_status("/helper", large, 0), 0);
    /* Beyond 256 KiB in total: refused, and the caller lives on. */
    char *too_large[] = {"/helper", "arglen", big, big, 0};
    EXEC_FAILS("/helper", too_large, E2BIG);
    for (int i = 3; i < MANY; i++) many[i] = big + BIG - 200;
    EXEC_FAILS("/helper", many, E2BIG);
}

static void t_exec_errors(void)
{
    char *argv[] = {"x", 0};
    static const char text[] = "just some text\n";
    static const unsigned char half_elf[] = {0x7f, 'E', 'L', 'F', 1, 1, 1, 0};
    EXEC_FAILS("/no/such/file", argv, ENOENT);
    EXEC_FAILS("", argv, ENOENT);
    EXEC_FAILS("/not-executable", argv, EACCES);
    EXEC_FAILS("/", argv, EACCES);
    EXEC_FAILS("/dev/null", argv, EACCES);
    EXEC_FAILS("/helper/x", argv, ENOTDIR);
    CHECK_EQ(write_file("/t/text", text, sizeof(text) - 1, 0755), 0);
    EXEC_FAILS("/t/text", argv, ENOEXEC);
    CHECK_EQ(write_file("/t/half", half_elf, sizeof(half_elf), 0755), 0);
    EXEC_FAILS("/t/half", argv, ENOEXEC);
    CHECK_EQ(write_file("/t/empty", "", 0, 0755), 0);
    EXEC_FAILS("/t/empty", argv, ENOEXEC);
    /* Pointers that lead nowhere. */
    EXEC_FAILS((char *)8, argv, EFAULT);
    EXEC_FAILS((char *)KERNEL_ADDRESS, argv, EFAULT);
    EXEC_FAILS("/helper", (char **)8, EFAULT);
    char *bad_string[] = {"/helper", (char *)KERNEL_ADDRESS, 0};
    EXEC_FAILS("/helper", bad_string, EFAULT);
    CHECK_EQ(WEXITSTATUS(exec_status("/helper", argv, (char **)KERNEL_ADDRESS)), 100 + EFAULT);
    /* An argument vector that runs off the end of a mapping. */
    char **edge = map(PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE);
    for (size_t i = 0; i < PAGE / sizeof(char *); i++) edge[i] = "y";
    SC(SYS_munmap, (char *)edge + PAGE, PAGE);
    EXEC_FAILS("/helper", edge, EFAULT);
    static char long_path[2000];
    kt_memset(long_path, 'p', sizeof(long_path) - 1);
    long_path[0] = '/';
    EXEC_FAILS(long_path, argv, ENAMETOOLONG);
    /* The process that failed to exec is intact (it reported all this). */
    CHECK_EQ(SC(SYS_ping), (long)SYS_PING_MAGIC);
}

static void t_exec_scripts(void)
{
    char out[256];
    char *argv[] = {"ignored", "x", "y z", 0};
    static const char script[] = "#!/helper echo\nrest of the file\n";
    static const char spaces[] = "#! \t/helper   echo  \n";
    static const char nested[] = "#!/t/script\n";
    static const char missing[] = "#!/no/such/interpreter\n";
    static const char empty[] = "#!\n";
    static const char no_newline[] = "#!/helper echo";
    CHECK_EQ(write_file("/t/script", script, sizeof(script) - 1, 0755), 0);
    CHECK_EQ(run_program("/t/script", argv, 0, out, sizeof(out), 0), 0);
    CHECK(!kt_strcmp(out, "/helper|echo|/t/script|x|y z"));
    CHECK_EQ(write_file("/t/spaces", spaces, sizeof(spaces) - 1, 0755), 0);
    CHECK_EQ(run_program("/t/spaces", argv, 0, out, sizeof(out), 0), 0);
    CHECK(!kt_strcmp(out, "/helper|echo|/t/spaces|x|y z"));
    CHECK_EQ(write_file("/t/noeol", no_newline, sizeof(no_newline) - 1, 0755), 0);
    CHECK_EQ(run_program("/t/noeol", 0, 0, out, sizeof(out), 0), 0);
    CHECK(!kt_strcmp(out, "/helper|echo|/t/noeol"));
    /* One level only; an interpreter must exist and be executable. */
    CHECK_EQ(write_file("/t/nested", nested, sizeof(nested) - 1, 0755), 0);
    EXEC_FAILS("/t/nested", argv, ENOEXEC);
    CHECK_EQ(write_file("/t/missing", missing, sizeof(missing) - 1, 0755), 0);
    EXEC_FAILS("/t/missing", argv, ENOENT);
    CHECK_EQ(write_file("/t/emptyline", empty, sizeof(empty) - 1, 0755), 0);
    EXEC_FAILS("/t/emptyline", argv, ENOEXEC);
    CHECK_EQ(SC(SYS_chmod, "/t/script", 0644), 0);
    EXEC_FAILS("/t/script", argv, EACCES);
}

static void exec_state_child(void)
{
    /* Handlers go, ignored signals and the mask stay; close-on-exec closes. */
    char *argv[] = {"/helper", "sigs", 0};
    sigset_t block = 1ull << (SIGTERM - 1);
    handle(SIGUSR1, (void (*)(int, struct siginfo_min *, void *))(uintptr_t)f_null_read, 0);
    disposition(SIGUSR2, SIG_IGN);
    SC(SYS_sigprocmask, SIG_BLOCK, &block, 0);
    SC(SYS_execve, "/helper", argv, 0);
}
static void t_exec_state(void)
{
    char out[64];
    int fds[2];
    CHECK_EQ(SC(SYS_pipe2, fds, 0), 0);
    long pid = SC(SYS_fork);
    if (pid == 0) {
        SC(SYS_dup3, fds[1], 1, 0);
        exec_state_child();
        kt_exit(1);
    }
    SC(SYS_close, fds[1]);
    read_all(fds[0], out, sizeof(out));
    CHECK_EQ(wait_for(pid), 0);
    CHECK(!kt_strcmp(out, "dfl ign 1"));
    SC(SYS_close, fds[0]);

    CHECK_EQ(SC(SYS_pipe2, fds, 0), 0);
    pid = SC(SYS_fork);
    if (pid == 0) {
        char *argv[] = {"/helper", "fds", 0};
        SC(SYS_dup3, fds[1], 1, 0);
        SC(SYS_dup3, 1, 7, 0);
        SC(SYS_dup3, 1, 9, O_CLOEXEC);
        SC(SYS_fcntl, fds[1], F_SETFD, FD_CLOEXEC);
        SC(SYS_fcntl, fds[0], F_SETFD, FD_CLOEXEC);
        SC(SYS_execve, "/helper", argv, 0);
        kt_exit(1);
    }
    SC(SYS_close, fds[1]);
    long n = read_all(fds[0], out, sizeof(out));
    CHECK_EQ(wait_for(pid), 0);
    CHECK(n == 16 && out[1] == 'o' && out[7] == 'o' && out[9] == '-' && out[fds[1]] == '-' &&
          out[fds[0]] == '-');
}

static void t_exec_setuid(void)
{
    char out[64];
    CHECK_EQ(copy_file("/helper", "/t/suid", 0755), 0);
    CHECK_EQ(SC(SYS_chown, "/t/suid", 1000, 2000), 0);
    CHECK_EQ(SC(SYS_chmod, "/t/suid", 06755), 0);
    int fds[2];
    CHECK_EQ(SC(SYS_pipe2, fds, 0), 0);
    long pid = SC(SYS_fork);
    if (pid == 0) {
        char *argv[] = {"/t/suid", "ids", 0};
        SC(SYS_dup3, fds[1], 1, 0);
        SC(SYS_setgid, 600);
        SC(SYS_setuid, 500);
        SC(SYS_execve, "/t/suid", argv, 0);
        kt_exit(1);
    }
    SC(SYS_close, fds[1]);
    read_all(fds[0], out, sizeof(out));
    CHECK_EQ(wait_for(pid), 0);
    CHECK(!kt_strcmp(out, "500 1000 600 2000 1"));      /* uid euid gid egid secure */
    /* Without the bits the identity stays, and nothing is "secure". */
    CHECK_EQ(helper(out, sizeof(out), "ids", 0, 0), 0);
    CHECK(!kt_strcmp(out, "0 0 0 0 0"));
}

static void t_exec_layout(void)
{
    /* The position independent build runs, relocates itself and lands
     * somewhere else each time; so does every stack. */
    char *memory[] = {"/helper-pie", "memory", 0}, *auxv[] = {"/helper-pie", "auxv", 0};
    char *code[] = {"/helper-pie", "where-code", 0}, *stack[] = {"/helper", "where-stack", 0};
    CHECK_EQ(exec_status("/helper-pie", memory, 0), 0);
    CHECK_EQ(exec_status("/helper-pie", auxv, 0), 0);
    int code_first = -1, stack_first = -1, code_varies = 0, stack_varies = 0;
    for (int i = 0; i < 12; i++) {
        int c = WEXITSTATUS(exec_status("/helper-pie", code, 0));
        int s = WEXITSTATUS(exec_status("/helper", stack, 0));
        if (i == 0) code_first = c, stack_first = s;
        code_varies |= c != code_first;
        stack_varies |= s != stack_first;
    }
    CHECK(code_varies);
    CHECK(stack_varies);
}

static void exec_from_thread(void *arg)
{
    char *argv[] = {"/helper", "pid", 0};
    (void)arg;
    msleep(20);
    SC(SYS_execve, "/helper", argv, 0);
    kt_exit(1);
}
static void spin_thread(void *arg)
{
    (void)arg;
    for (;;) {}
}
static void t_exec_threads(void)
{
    /* exec from a thread that is not the first: the others end, and the
     * program continues under the pid of the process. */
    char out[64], expect[64];
    int fds[2];
    CHECK_EQ(SC(SYS_pipe2, fds, 0), 0);
    long pid = SC(SYS_fork);
    if (pid == 0) {
        static int tids[3];
        SC(SYS_dup3, fds[1], 1, 0);
        thread_start(spin_thread, 0, &tids[0], 0);
        thread_start(spin_thread, 0, &tids[1], 0);
        thread_start(exec_from_thread, 0, &tids[2], 0);
        struct timespec ts = {10, 0};
        SC(SYS_nanosleep, &ts, 0);              /* blocked when the exec comes */
        kt_exit(1);
    }
    SC(SYS_close, fds[1]);
    read_all(fds[0], out, sizeof(out));
    CHECK_EQ(wait_for(pid), 0);
    kt_format(expect, sizeof(expect), "%d %d ", (int)pid, (int)pid);
    CHECK(!kt_memcmp(out, expect, kt_strlen(expect)));
}

/* --- spawn ----------------------------------------------------------------------------------- */
static void t_spawn(void)
{
    char out[256];
    int status = 0;
    char *args[] = {"/helper", "args", "one", "two words", "", "last", 0};
    char *envp[] = {"A=1", "B=two", 0};
    CHECK_EQ(WEXITSTATUS(run_program("/helper", args, envp, 0, 0, 0)), 42);
    CHECK_EQ(helper(out, sizeof(out), "echo", "hello", "world"), 0);
    CHECK(!kt_strcmp(out, "/helper|echo|hello|world"));

    /* A program that cannot be started leaves no child behind. */
    struct spawn_args sa = {.path = "/no/such", .argv = args};
    CHECK_EQ(SC(SYS_spawn, &sa), -ENOENT);
    sa.path = "/not-executable";
    CHECK_EQ(SC(SYS_spawn, &sa), -EACCES);
    sa.path = "/t/text";
    CHECK_EQ(write_file("/t/text", "text", 4, 0755), 0);
    CHECK_EQ(SC(SYS_spawn, &sa), -ENOEXEC);
    CHECK_EQ(SC(SYS_waitpid, -1, &status, WNOHANG, 0), -ECHILD);
    sa.path = "/helper";
    sa.flags = 0x1000;
    CHECK_EQ(SC(SYS_spawn, &sa), -EINVAL);
    sa.flags = SPAWN_SETPGID | SPAWN_SETSID;
    CHECK_EQ(SC(SYS_spawn, &sa), -EINVAL);
    sa.flags = SPAWN_SETNICE, sa.nice = 40;
    CHECK_EQ(SC(SYS_spawn, &sa), -EINVAL);
    sa.flags = SPAWN_SETPGID, sa.pgid = 999999;
    CHECK_EQ(SC(SYS_spawn, &sa), -EPERM);
    sa.flags = 0, sa.cwd = "/no/such/dir";
    CHECK_EQ(SC(SYS_spawn, &sa), -ENOENT);
    sa.cwd = "/helper";
    CHECK_EQ(SC(SYS_spawn, &sa), -ENOTDIR);
    sa.cwd = 0;
    struct spawn_fdmap bad_fd[] = {{55, 1}}, bad_target[] = {{1, 5000}};
    sa.fdmap = bad_fd, sa.nfdmap = 1;
    CHECK_EQ(SC(SYS_spawn, &sa), -EBADF);
    sa.fdmap = bad_target;
    CHECK_EQ(SC(SYS_spawn, &sa), -EBADF);
    sa.fdmap = (void *)8;
    CHECK_EQ(SC(SYS_spawn, &sa), -EFAULT);
    sa.nfdmap = 100000;
    CHECK_EQ(SC(SYS_spawn, &sa), -EINVAL);
    CHECK_EQ(SC(SYS_spawn, 8), -EFAULT);
    CHECK_EQ(SC(SYS_spawn, KERNEL_ADDRESS), -EFAULT);
    sa = (struct spawn_args){.path = (char *)8};
    CHECK_EQ(SC(SYS_spawn, &sa), -EFAULT);
    CHECK_EQ(SC(SYS_waitpid, -1, &status, WNOHANG, 0), -ECHILD);

    /* Working directory, group, session, identity, priority. */
    char *cwd[] = {"/helper", "cwd", 0}, *pid_args[] = {"/helper", "pid", 0};
    char *ids[] = {"/helper", "ids", 0}, *fds[] = {"/helper", "fds", 0};
    struct spawn_args extra = {.cwd = "/t"};
    CHECK_EQ(run_program("/helper", cwd, 0, out, sizeof(out), &extra), 0);
    CHECK(!kt_strcmp(out, "/t"));
    /* A relative program name is looked up in the child's directory. */
    CHECK_EQ(copy_file("/helper", "/t/local", 0755), 0);
    extra = (struct spawn_args){.cwd = "/t"};
    CHECK_EQ(run_program("local", cwd, 0, out, sizeof(out), &extra), 0);
    CHECK(!kt_strcmp(out, "/t"));

    extra = (struct spawn_args){.flags = SPAWN_SETPGID};
    CHECK_EQ(run_program("/helper", pid_args, 0, out, sizeof(out), &extra), 0);
    int pid = 0, tid = 0, pgid = 0, sid = 0, *fields[] = {&pid, &tid, &pgid, &sid};
    const char *p = out;
    for (int i = 0; i < 4; i++) {
        while (*p >= '0' && *p <= '9') *fields[i] = *fields[i] * 10 + (*p++ - '0');
        p++;
    }
    CHECK(pid > 1 && tid == pid && pgid == pid && sid == SC(SYS_getsid, 0));
    extra = (struct spawn_args){.flags = SPAWN_SETSID};
    CHECK_EQ(run_program("/helper", pid_args, 0, out, sizeof(out), &extra), 0);
    pid = tid = pgid = sid = 0;
    p = out;
    for (int i = 0; i < 4; i++) {
        while (*p >= '0' && *p <= '9') *fields[i] = *fields[i] * 10 + (*p++ - '0');
        p++;
    }
    CHECK(pid > 1 && pgid == pid && sid == pid);
    extra = (struct spawn_args){.flags = SPAWN_SETCRED | SPAWN_SETNICE, .uid = 1234, .gid = 77,
                                .nice = 5};
    CHECK_EQ(run_program("/helper", ids, 0, out, sizeof(out), &extra), 0);
    CHECK(!kt_strcmp(out, "1234 1234 77 77 0"));
    extra = (struct spawn_args){.flags = SPAWN_SETCTTY};        /* descriptor 0 is no terminal */
    CHECK(run_program("/helper", ids, 0, out, sizeof(out), &extra) < 0);

    /* The descriptor map gives the child exactly what is listed. */
    CHECK_EQ(run_program("/helper", fds, 0, out, sizeof(out), 0), 0);
    CHECK(!kt_memcmp(out, "-oo-------------", 16));
    /* Without a map everything but close-on-exec descriptors is inherited. */
    int pipefd[2];
    CHECK_EQ(SC(SYS_pipe2, pipefd, 0), 0);
    long keep = SC(SYS_fcntl, pipefd[1], F_DUPFD, 10);
    long drop = SC(SYS_fcntl, pipefd[1], F_DUPFD_CLOEXEC, 12);
    CHECK(keep == 10 && drop == 12);
    long child = SC(SYS_fork);
    if (child == 0) {
        struct spawn_args plain = {.path = "/helper", .argv = fds};
        SC(SYS_dup3, pipefd[1], 1, 0);
        long spawned = SC(SYS_spawn, &plain);
        kt_exit(spawned > 0 && wait_for(spawned) == 0 ? 0 : 1);
    }
    SC(SYS_close, pipefd[1]);
    SC(SYS_close, (int)keep);
    SC(SYS_close, (int)drop);
    long n = read_all(pipefd[0], out, sizeof(out));
    CHECK_EQ(wait_for(child), 0);
    CHECK(n == 16 && out[10] == 'o' && out[12] == '-' && out[1] == 'o');
}

/* --- Scheduling ------------------------------------------------------------------------------- */
static void t_preemption(void)
{
    /* Programs that never enter the kernel do not stop anybody else, and
     * can be ended. */
    long pids[3];
    for (int i = 0; i < 3; i++) {
        pids[i] = SC(SYS_fork);
        if (pids[i] == 0)
            for (;;) {}
    }
    uint64_t start = now_ms();
    msleep(100);
    uint64_t elapsed = now_ms() - start;
    CHECK(elapsed >= 100 && elapsed < 1500);
    /* They all got the CPU. */
    struct si_proc procs[64];
    long bytes = SC(SYS_sysinfo, SYSINFO_PROCS, procs, sizeof(procs), 0);
    CHECK(bytes > 0);
    for (int i = 0; i < 3; i++) {
        int found = 0;
        for (size_t j = 0; j < (size_t)bytes / sizeof(procs[0]) && j < 64; j++)
            if (procs[j].pid == pids[i]) {
                found = 1;
                CHECK(procs[j].user_ns > 5000000);
                CHECK(procs[j].state == 'R');
            }
        CHECK(found);
    }
    for (int i = 0; i < 3; i++) {
        CHECK_EQ(SC(SYS_kill, pids[i], SIGKILL), 0);
        CHECK_EQ(WTERMSIG(wait_for(pids[i])), SIGKILL);
    }
}

static void t_priority(void)
{
    CHECK_EQ(SC(SYS_getpriority, PRIO_PROCESS, 0), 20);
    CHECK_EQ(SC(SYS_setpriority, PRIO_PROCESS, 0, 5), 0);
    CHECK_EQ(SC(SYS_getpriority, PRIO_PROCESS, 0), 15);
    CHECK_EQ(SC(SYS_setpriority, PRIO_PROCESS, 0, 100), 0);     /* clamped */
    CHECK_EQ(SC(SYS_getpriority, PRIO_PROCESS, 0), 1);
    CHECK_EQ(SC(SYS_setpriority, PRIO_PROCESS, 0, -100), 0);
    CHECK_EQ(SC(SYS_getpriority, PRIO_PROCESS, 0), 40);
    CHECK_EQ(SC(SYS_setpriority, 7, 0, 0), -EINVAL);
    CHECK_EQ(SC(SYS_getpriority, 7, 0), -EINVAL);
    CHECK_EQ(SC(SYS_setpriority, PRIO_PROCESS, 999999, 0), -ESRCH);
    CHECK_EQ(SC(SYS_getpriority, PRIO_PROCESS, 999999), -ESRCH);
    CHECK_EQ(SC(SYS_setpriority, PRIO_PROCESS, 0, 0), 0);
    CHECK_EQ(SC(SYS_sched_yield), 0);

    /* Equal work, different niceness: the nicer one gets less of the CPU. */
    long pids[2];
    for (int i = 0; i < 2; i++) {
        pids[i] = SC(SYS_fork);
        if (pids[i] == 0) {
            SC(SYS_setpriority, PRIO_PROCESS, 0, i ? 10 : 0);
            for (;;) {}
        }
    }
    msleep(400);
    struct si_proc procs[64];
    long bytes = SC(SYS_sysinfo, SYSINFO_PROCS, procs, sizeof(procs), 0);
    uint64_t used[2] = {0, 0};
    for (size_t j = 0; bytes > 0 && j < (size_t)bytes / sizeof(procs[0]) && j < 64; j++)
        for (int i = 0; i < 2; i++)
            if (procs[j].pid == pids[i]) used[i] = procs[j].user_ns;
    CHECK(used[0] > used[1] * 2);
    CHECK(used[1] > 0);
    for (int i = 0; i < 2; i++) {
        SC(SYS_kill, pids[i], SIGKILL);
        wait_for(pids[i]);
    }
}

/* --- Time and system ---------------------------------------------------------------------------- */
static void t_time(void)
{
    struct timespec a, b, res, bad = {1, 1000000000};
    CHECK_EQ(SC(SYS_clock_gettime, CLOCK_MONOTONIC, &a), 0);
    msleep(30);
    CHECK_EQ(SC(SYS_clock_gettime, CLOCK_MONOTONIC, &b), 0);
    int64_t ms = (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
    CHECK(ms >= 30 && ms < 1000);
    CHECK_EQ(SC(SYS_clock_gettime, CLOCK_REALTIME, &a), 0);
    CHECK(a.tv_sec > 1600000000);                       /* the RTC is set */
    CHECK_EQ(SC(SYS_clock_gettime, CLOCK_PROCESS_CPUTIME_ID, &a), 0);
    uint64_t end = now_ms() + 30;
    while (now_ms() < end) {}
    CHECK_EQ(SC(SYS_clock_gettime, CLOCK_PROCESS_CPUTIME_ID, &b), 0);
    ms = (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
    CHECK(ms >= 15 && ms < 500);
    CHECK_EQ(SC(SYS_clock_gettime, CLOCK_THREAD_CPUTIME_ID, &b), 0);
    CHECK_EQ(SC(SYS_clock_gettime, 99, &a), -EINVAL);
    CHECK_EQ(SC(SYS_clock_gettime, CLOCK_MONOTONIC, 8), -EFAULT);
    CHECK_EQ(SC(SYS_clock_getres, CLOCK_MONOTONIC, &res), 0);
    CHECK(res.tv_sec == 0 && res.tv_nsec > 0 && res.tv_nsec <= 4000000);
    CHECK_EQ(SC(SYS_clock_getres, CLOCK_REALTIME, 0), 0);
    CHECK_EQ(SC(SYS_clock_getres, 99, &res), -EINVAL);
    CHECK_EQ(SC(SYS_nanosleep, &bad, 0), -EINVAL);
    bad = (struct timespec){-1, 0};
    CHECK_EQ(SC(SYS_nanosleep, &bad, 0), -EINVAL);
    CHECK_EQ(SC(SYS_nanosleep, 8, 0), -EFAULT);
    CHECK_EQ(SC(SYS_clock_settime, CLOCK_MONOTONIC, &a), -EINVAL);
    CHECK_EQ(SC(SYS_clock_settime, CLOCK_REALTIME, &bad), -EINVAL);
    /* Set the clock and put it back. */
    CHECK_EQ(SC(SYS_clock_gettime, CLOCK_REALTIME, &a), 0);
    struct timespec then = {1000000000, 0};
    CHECK_EQ(SC(SYS_clock_settime, CLOCK_REALTIME, &then), 0);
    CHECK_EQ(SC(SYS_clock_gettime, CLOCK_REALTIME, &b), 0);
    CHECK(b.tv_sec >= 1000000000 && b.tv_sec < 1000000010);
    CHECK_EQ(SC(SYS_clock_settime, CLOCK_REALTIME, &a), 0);
}

static void t_system(void)
{
    static struct utsname u;
    static char log[8192];
    unsigned char r1[64], r2[64];
    CHECK_EQ(SC(SYS_uname, &u), 0);
    CHECK(!kt_strcmp(u.sysname, "MiniOS") && u.release[0] && u.version[0]);
    CHECK(!kt_strcmp(u.machine, sizeof(void *) == 8 ? "x86_64" : "i686"));
    CHECK(!kt_strcmp(u.nodename, "minios"));
    CHECK_EQ(SC(SYS_uname, 8), -EFAULT);
    CHECK_EQ(SC(SYS_sethostname, "testbox", 7), 0);
    CHECK_EQ(SC(SYS_uname, &u), 0);
    CHECK(!kt_strcmp(u.nodename, "testbox"));
    static struct si_system si;
    CHECK_EQ(SC(SYS_sysinfo, SYSINFO_SYSTEM, &si, sizeof(si), 0), (long)sizeof(si));
    CHECK(!kt_strcmp(si.hostname, "testbox"));
    CHECK_EQ(SC(SYS_sethostname, "bad name", 8), -EINVAL);
    CHECK_EQ(SC(SYS_sethostname, "x", 0), -EINVAL);
    CHECK_EQ(SC(SYS_sethostname, "x", 500), -EINVAL);
    CHECK_EQ(SC(SYS_sethostname, 8, 4), -EFAULT);
    CHECK_EQ(SC(SYS_sethostname, "minios", 6), 0);

    CHECK_EQ(SC(SYS_getrandom, r1, sizeof(r1), 0), (long)sizeof(r1));
    CHECK_EQ(SC(SYS_getrandom, r2, sizeof(r2), 1), (long)sizeof(r2));
    CHECK(kt_memcmp(r1, r2, sizeof(r1)) != 0);
    CHECK_EQ(SC(SYS_getrandom, r1, 0, 0), 0);
    CHECK_EQ(SC(SYS_getrandom, r1, 8, 0x100), -EINVAL);
    CHECK_EQ(SC(SYS_getrandom, 8, 8, 0), -EFAULT);

    kt_log("[UTEST] a line through klog");
    long size = SC(SYS_klog, KLOG_SIZE, 0, 0);
    CHECK(size > 100);
    CHECK_EQ(SC(SYS_klog, KLOG_READ, log, 0), 0);
    long n = SC(SYS_klog, KLOG_READ, log, 64);
    CHECK_EQ(n, 64);
    CHECK_EQ(SC(SYS_klog, 77, log, 64), -EINVAL);
    CHECK_EQ(SC(SYS_klog, KLOG_READ, 8, 64), -EFAULT);
    CHECK_EQ(SC(SYS_klog, KLOG_WRITE, 8, 64), -EFAULT);
    /* The whole log ends with the line written above. */
    char *all = map((size_t)size + PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE);
    n = SC(SYS_klog, KLOG_READ, all, size + PAGE - 1);
    CHECK(n >= size);
    all[n > 0 ? n : 0] = 0;
    CHECK(kt_strstr(all, "[UTEST] a line through klog") != 0);
    CHECK(kt_strstr(all, "MiniOS") != 0);

    CHECK_EQ(SC(SYS_reboot, 0x12345678, REBOOT_POWEROFF), -EINVAL);
    CHECK_EQ(SC(SYS_reboot, REBOOT_MAGIC, 99), -EINVAL);
    CHECK_EQ(SC(SYS_set_name, "renamed-thread-with-a-very-long-name-indeed"), 0);
    CHECK_EQ(SC(SYS_set_name, 8), -EFAULT);
    CHECK_EQ(SC(SYS_set_tid_address, 0), SC(SYS_gettid));
    CHECK_EQ(SC(SYS_set_tls, KERNEL_ADDRESS), -EINVAL);
    CHECK_EQ(SC(SYS_ping), (long)SYS_PING_MAGIC);
    CHECK_EQ(SC(159), -ENOSYS);
    CHECK_EQ(SC(5000), -ENOSYS);
    CHECK_EQ(SC(-1), -ENOSYS);
}

static void t_sysinfo(void)
{
    static struct si_proc procs[64];
    static struct si_thread threads[128];
    long me = SC(SYS_getpid);
    long need = SC(SYS_sysinfo, SYSINFO_PROCS, 0, 0, 0);
    CHECK(need >= 3 * (long)sizeof(procs[0]) && need % sizeof(procs[0]) == 0);
    long bytes = SC(SYS_sysinfo, SYSINFO_PROCS, procs, sizeof(procs), 0);
    CHECK_EQ(bytes, need);
    int self = 0, init = 0, kernel = 0;
    for (size_t i = 0; i < (size_t)bytes / sizeof(procs[0]) && i < 64; i++) {
        struct si_proc *p = &procs[i];
        if (p->pid == 0) kernel = !kt_strcmp(p->name, "kernel") && p->threads >= 3;
        if (p->pid == 1) init = !kt_strcmp(p->name, "suite") && p->ppid == 0 && p->state != 'Z';
        if (p->pid == me)
            self = p->ppid == 1 && p->state == 'R' && p->threads == 1 && p->fds >= 3 &&
                   p->rss >= 4 * 4096 && p->vsize >= p->rss && p->page_faults > 0 &&
                   p->user_ns + p->system_ns > 0 && p->uid == 0 && p->start_ns > 0;
    }
    CHECK(kernel && init && self);
    /* A buffer for one record gets one record and the size of all. */
    CHECK_EQ(SC(SYS_sysinfo, SYSINFO_PROCS, procs, sizeof(procs[0]) + 3, 0), need);
    CHECK_EQ(SC(SYS_sysinfo, SYSINFO_PROCS, 8, sizeof(procs), 0), -EFAULT);

    bytes = SC(SYS_sysinfo, SYSINFO_THREADS, threads, sizeof(threads), me);
    CHECK_EQ(bytes, (long)sizeof(threads[0]));
    CHECK(threads[0].tid == me && threads[0].pid == me && threads[0].state == 'R');
    bytes = SC(SYS_sysinfo, SYSINFO_THREADS, threads, sizeof(threads), 0);
    CHECK(bytes >= 4 * (long)sizeof(threads[0]));
    int idle = 0;
    for (size_t i = 0; i < (size_t)bytes / sizeof(threads[0]) && i < 128; i++)
        idle |= threads[i].pid == 0 && !kt_strcmp(threads[i].name, "idle");
    CHECK(idle);
    CHECK_EQ(SC(SYS_sysinfo, SYSINFO_THREADS, threads, sizeof(threads), 999999), 0);
}

/* Thousands of processes come and go without the system losing memory. */
static uint64_t free_memory(uint64_t *heap)
{
    struct si_memory m;
    SC(SYS_sysinfo, SYSINFO_MEMORY, &m, sizeof(m), 0);
    if (heap) *heap = m.kernel_heap;
    return m.free;
}
static void idle_thread(void *arg)
{
    (void)arg;
    SC(SYS_thread_exit, 0);
}
static void churn(int forks, int execs, int spawns, int threads)
{
    char *argv[] = {"/helper", "exit", "0", 0};
    for (int i = 0; i < forks; i++) {
        long pid = SC(SYS_fork);
        if (pid == 0) kt_exit(i & 0x7f);
        CHECK_EQ(WEXITSTATUS(wait_for(pid)), i & 0x7f);
    }
    for (int i = 0; i < execs; i++) CHECK_EQ(exec_status("/helper", argv, 0), 0);
    for (int i = 0; i < spawns; i++) {
        struct spawn_args sa = {.path = "/helper", .argv = argv};
        long pid = SC(SYS_spawn, &sa);
        CHECK(pid > 0);
        CHECK_EQ(wait_for(pid), 0);
    }
    static int tid;
    void *stack = map(THREAD_STACK, PROT_READ | PROT_WRITE, MAP_PRIVATE);
    for (int i = 0; i < threads; i++) {
        struct thread_args a = {idle_thread, 0, stack, THREAD_STACK, 0, &tid};
        CHECK(SC(SYS_thread_create, &a) > 0);
        thread_join(&tid);
    }
    SC(SYS_munmap, stack, THREAD_STACK);
}
static void t_no_leaks(void)
{
    uint64_t heap0, heap1;
    churn(40, 10, 10, 20);                      /* caches reach their size */
    msleep(100);
    uint64_t free0 = free_memory(&heap0);
    churn(1500, 250, 250, 500);
    msleep(100);                                /* dead threads are freed lazily */
    uint64_t free1 = free_memory(&heap1);
    long long lost = (long long)free0 - (long long)free1, grown = (long long)heap1 - (long long)heap0;
    kt_log("[UTEST] 2500 processes later: %lld KiB less free, heap %lld KiB larger", lost / 1024,
           grown / 1024);
    CHECK(lost < 512 * 1024);
    CHECK(grown < 256 * 1024);
}

/* ====================================================================================
 * sig_: signals
 * ==================================================================================== */
static volatile int sig_count, sig_last, sig_sender, sig_code, sig_tid;
static volatile uintptr_t sig_address;
static void on_signal(int sig, struct siginfo_min *info, void *context)
{
    (void)context;
    sig_count++;
    sig_last = sig;
    sig_sender = info->si_pid;
    sig_code = info->si_code;
    sig_address = info->si_addr;
    sig_tid = (int)SC(SYS_gettid);
}

static void t_sig_basics(void)
{
    long me = SC(SYS_getpid);
    struct sigaction old, sa = {.sa_handler = SIG_IGN};
    sigset_t set = 1ull << (SIGUSR1 - 1), got = 0;
    /* Arguments. */
    CHECK_EQ(SC(SYS_sigaction, 0, &sa, 0), -EINVAL);
    CHECK_EQ(SC(SYS_sigaction, NSIG + 1, &sa, 0), -EINVAL);
    CHECK_EQ(SC(SYS_sigaction, SIGKILL, &sa, 0), -EINVAL);
    CHECK_EQ(SC(SYS_sigaction, SIGSTOP, &sa, 0), -EINVAL);
    CHECK_EQ(SC(SYS_sigaction, SIGKILL, 0, &old), 0);   /* asking is allowed */
    CHECK_EQ(SC(SYS_sigaction, SIGUSR1, 8, 0), -EFAULT);
    CHECK_EQ(SC(SYS_sigaction, SIGUSR1, 0, 8), -EFAULT);
    CHECK_EQ(SC(SYS_sigprocmask, 9, &set, 0), -EINVAL);
    CHECK_EQ(SC(SYS_sigprocmask, SIG_BLOCK, 8, 0), -EFAULT);
    CHECK_EQ(SC(SYS_sigpending, 8), -EFAULT);
    CHECK_EQ(SC(SYS_sigsuspend, 8), -EFAULT);
    CHECK_EQ(SC(SYS_kill, me, NSIG + 1), -EINVAL);
    CHECK_EQ(SC(SYS_kill, me, -1), -EINVAL);
    CHECK_EQ(SC(SYS_kill, 999999, SIGTERM), -ESRCH);
    CHECK_EQ(SC(SYS_kill, me, 0), 0);                   /* only a probe */
    CHECK_EQ(SC(SYS_tkill, 999999, SIGTERM), -ESRCH);
    CHECK_EQ(SC(SYS_tkill, 0, SIGTERM), -EINVAL);

    /* A handler runs with the signal's number, sender and returns. */
    handle(SIGUSR1, on_signal, 0);
    CHECK_EQ(SC(SYS_sigaction, SIGUSR1, 0, &old), 0);
    CHECK(old.sa_sigaction == on_signal && (old.sa_flags & SA_SIGINFO));
    CHECK_EQ(SC(SYS_kill, me, SIGUSR1), 0);
    CHECK(sig_count == 1 && sig_last == SIGUSR1 && sig_sender == me && sig_tid == me);
    CHECK_EQ(SC(SYS_tkill, me, SIGUSR1), 0);
    CHECK_EQ(sig_count, 2);

    /* Blocked signals wait, and one instance at most. */
    CHECK_EQ(SC(SYS_sigprocmask, SIG_BLOCK, &set, &got), 0);
    CHECK_EQ(got, 0);
    CHECK_EQ(SC(SYS_kill, me, SIGUSR1), 0);
    CHECK_EQ(SC(SYS_kill, me, SIGUSR1), 0);
    CHECK_EQ(sig_count, 2);
    CHECK_EQ(SC(SYS_sigpending, &got), 0);
    CHECK_EQ(got, set);
    CHECK_EQ(SC(SYS_sigprocmask, SIG_UNBLOCK, &set, &got), 0);
    CHECK_EQ(got, set);
    CHECK_EQ(sig_count, 3);
    CHECK_EQ(SC(SYS_sigpending, &got), 0);
    CHECK_EQ(got, 0);
    /* SIGKILL and SIGSTOP cannot be blocked. */
    sigset_t all = ~0ull;
    CHECK_EQ(SC(SYS_sigprocmask, SIG_SETMASK, &all, 0), 0);
    CHECK_EQ(SC(SYS_sigprocmask, SIG_SETMASK, &got, &all), 0);
    CHECK_EQ(all, ~((1ull << (SIGKILL - 1)) | (1ull << (SIGSTOP - 1))));

    /* Ignoring discards, also what is already pending. */
    CHECK_EQ(SC(SYS_sigprocmask, SIG_BLOCK, &set, 0), 0);
    CHECK_EQ(SC(SYS_kill, me, SIGUSR1), 0);
    disposition(SIGUSR1, SIG_IGN);
    CHECK_EQ(SC(SYS_sigpending, &got), 0);
    CHECK_EQ(got, 0);
    CHECK_EQ(SC(SYS_sigprocmask, SIG_UNBLOCK, &set, 0), 0);
    CHECK_EQ(SC(SYS_kill, me, SIGUSR1), 0);
    CHECK_EQ(sig_count, 3);
    /* Signals whose default is to be ignored do nothing. */
    CHECK_EQ(SC(SYS_kill, me, SIGCHLD), 0);
    CHECK_EQ(SC(SYS_kill, me, SIGWINCH), 0);
    CHECK_EQ(SC(SYS_kill, me, SIGCONT), 0);
}

static void die_of_term(void) { SC(SYS_kill, self(), SIGTERM); }
static void die_of_abort(void) { SC(SYS_tkill, self(), SIGABRT); }
static void die_of_usr2(void) { SC(SYS_kill, self(), SIGUSR2); }
static void die_of_unknown(void) { SC(SYS_kill, self(), 40); }
static void die_of_alarm(void)
{
    struct itimerval tv = {{0, 0}, {0, 20000}};
    SC(SYS_setitimer, ITIMER_REAL, &tv, 0);
    msleep(2000);
}
static void t_sig_defaults(void)
{
    CHECK_KILLED(die_of_term, SIGTERM);
    CHECK_KILLED(die_of_abort, SIGABRT);
    CHECK_KILLED(die_of_usr2, SIGUSR2);
    CHECK_KILLED(die_of_unknown, 40);
    CHECK_KILLED(die_of_alarm, SIGALRM);
}

static void t_sig_flags(void)
{
    long me = SC(SYS_getpid);
    struct sigaction now;
    /* SA_RESETHAND: the handler is good for one delivery. */
    sig_count = 0;
    handle(SIGUSR1, on_signal, SA_RESETHAND);
    CHECK_EQ(SC(SYS_kill, me, SIGUSR1), 0);
    CHECK_EQ(sig_count, 1);
    CHECK_EQ(SC(SYS_sigaction, SIGUSR1, 0, &now), 0);
    CHECK(now.sa_handler == SIG_DFL);
    CHECK_KILLED(die_of_usr2, SIGUSR2);
}

/* Handlers that send the signal to themselves: with SA_NODEFER they nest,
 * without it the second one waits until the first has returned. */
static volatile int nest_depth, nest_max, nest_calls;
static void on_nested(int sig, struct siginfo_min *info, void *context)
{
    (void)info, (void)context;
    nest_depth++;
    if (nest_depth > nest_max) nest_max = nest_depth;
    if (++nest_calls < 3) SC(SYS_kill, self(), sig);
    nest_depth--;
}
static void t_sig_nesting(void)
{
    long me = SC(SYS_getpid);
    handle(SIGUSR1, on_nested, SA_NODEFER);
    CHECK_EQ(SC(SYS_kill, me, SIGUSR1), 0);
    CHECK(nest_calls == 3 && nest_max == 3);
    nest_calls = nest_max = 0;
    handle(SIGUSR1, on_nested, 0);
    CHECK_EQ(SC(SYS_kill, me, SIGUSR1), 0);
    CHECK(nest_calls == 3 && nest_max == 1);
    /* Afterwards the mask is what it was before. */
    sigset_t mask = ~0ull;
    CHECK_EQ(SC(SYS_sigprocmask, SIG_BLOCK, 0, &mask), 0);
    CHECK_EQ(mask, 0);
}

static void on_fixable(int sig, struct siginfo_min *info, void *context)
{
    on_signal(sig, info, context);
    SC(SYS_mprotect, info->si_addr & ~(PAGE - 1), PAGE, PROT_READ | PROT_WRITE);
}
static void t_sig_faults(void)
{
    /* A handler sees the faulting address, repairs the mapping, and the
     * instruction runs again. */
    static volatile char *page;
    page = map(2 * PAGE, PROT_READ, MAP_PRIVATE);
    CHECK(!map_failed((void *)page));
    CHECK_EQ(page[123], 0);                             /* now it is there, read-only */
    handle(SIGSEGV, on_fixable, 0);
    sig_count = 0;
    page[123] = 77;
    CHECK(sig_count == 1 && sig_last == SIGSEGV && page[123] == 77);
    CHECK_EQ(sig_address, (uintptr_t)page + 123);
    CHECK_EQ(sig_code, 2);                              /* mapped, but not for writing */
    CHECK_EQ(SC(SYS_mprotect, page + PAGE, PAGE, PROT_NONE), 0);
    page[PAGE + 5] = 66;                                /* nothing accessible there */
    CHECK(sig_count == 2 && page[PAGE + 5] == 66);
    CHECK_EQ(sig_address, (uintptr_t)page + PAGE + 5);
    CHECK_EQ(sig_code, 1);
    /* Blocked or ignored, a fault still ends the program. */
    disposition(SIGSEGV, SIG_IGN);
    CHECK_KILLED(f_null_write, SIGSEGV);
    handle(SIGSEGV, on_signal, 0);
    sigset_t block = 1ull << (SIGSEGV - 1);
    SC(SYS_sigprocmask, SIG_BLOCK, &block, 0);
    CHECK_KILLED(f_null_write, SIGSEGV);
    SC(SYS_sigprocmask, SIG_UNBLOCK, &block, 0);
    /* A handler that returns without a cure meets the same fault again. */
    handle(SIGFPE, on_signal, SA_RESETHAND);
    CHECK_KILLED(f_divide, SIGFPE);
    /* A handler whose stack is gone cannot run: the process ends. */
    handle(SIGSEGV, on_signal, SA_NODEFER);
    CHECK_KILLED(f_stack_overflow, SIGSEGV);
}
static void t_sig_interrupt(void)
{
    /* A handler without SA_RESTART makes a blocked read fail with EINTR;
     * with it, the read continues and gets the data. */
    long me = SC(SYS_getpid);
    int fds[2];
    char c = 0;
    CHECK_EQ(SC(SYS_pipe2, fds, 0), 0);
    for (int restart = 0; restart < 2; restart++) {
        sig_count = 0;
        handle(SIGUSR1, on_signal, restart ? SA_RESTART : 0);
        long pid = SC(SYS_fork);
        if (pid == 0) {
            msleep(40);
            SC(SYS_kill, me, SIGUSR1);
            msleep(40);
            SC(SYS_write, fds[1], "d", 1);
            kt_exit(0);
        }
        long r = SC(SYS_read, fds[0], &c, 1);
        if (restart) {
            CHECK_EQ(r, 1);
            CHECK_EQ(c, 'd');
        } else {
            CHECK_EQ(r, -EINTR);
            CHECK_EQ(SC(SYS_read, fds[0], &c, 1), 1);
        }
        CHECK_EQ(sig_count, 1);
        CHECK_EQ(wait_for(pid), 0);
    }
    /* waitpid restarts as well, or reports the interruption. */
    for (int restart = 0; restart < 2; restart++) {
        int status = 0;
        sig_count = 0;
        handle(SIGUSR1, on_signal, restart ? SA_RESTART : 0);
        long sleeper = SC(SYS_fork);
        if (sleeper == 0) {
            msleep(120);
            kt_exit(3);
        }
        long killer = SC(SYS_fork);
        if (killer == 0) {
            msleep(30);
            SC(SYS_kill, me, SIGUSR1);
            kt_exit(0);
        }
        long r = SC(SYS_waitpid, sleeper, &status, 0, 0);
        CHECK_EQ(r, restart ? sleeper : -EINTR);
        if (!restart) CHECK_EQ(wait_for(sleeper), 3 << 8);
        CHECK_EQ(sig_count, 1);
        CHECK_EQ(wait_for(killer), 0);
    }
    /* nanosleep reports what is left. */
    handle(SIGUSR1, on_signal, SA_RESTART);
    long pid = SC(SYS_fork);
    if (pid == 0) {
        msleep(50);
        SC(SYS_kill, me, SIGUSR1);
        kt_exit(0);
    }
    struct timespec ts = {0, 400000000}, rem = {9, 9};
    uint64_t start = now_ms();
    CHECK_EQ(SC(SYS_nanosleep, &ts, &rem), -EINTR);
    uint64_t slept = now_ms() - start;
    CHECK(slept >= 50 && slept < 350);
    CHECK(rem.tv_sec == 0 && rem.tv_nsec > 50000000 && rem.tv_nsec <= 350000000);
    CHECK_EQ(wait_for(pid), 0);
}

static void t_sig_suspend(void)
{
    long me = SC(SYS_getpid);
    sigset_t block = 1ull << (SIGUSR1 - 1), none = 0, now = 0;
    sig_count = 0;
    handle(SIGUSR1, on_signal, 0);
    CHECK_EQ(SC(SYS_sigprocmask, SIG_BLOCK, &block, 0), 0);
    long pid = SC(SYS_fork);
    if (pid == 0) {
        msleep(40);
        SC(SYS_kill, me, SIGUSR1);
        kt_exit(0);
    }
    /* Atomically unblock and wait: returns after the handler, mask restored. */
    CHECK_EQ(SC(SYS_sigsuspend, &none), -EINTR);
    CHECK_EQ(sig_count, 1);
    CHECK_EQ(SC(SYS_sigprocmask, SIG_BLOCK, 0, &now), 0);
    CHECK_EQ(now, block);
    CHECK_EQ(wait_for(pid), 0);
    /* Already pending: no waiting at all. */
    CHECK_EQ(SC(SYS_kill, me, SIGUSR1), 0);
    CHECK_EQ(sig_count, 1);
    CHECK_EQ(SC(SYS_sigsuspend, &none), -EINTR);
    CHECK_EQ(sig_count, 2);
}

/* SIGKILL reaches a process whatever it is doing. */
static int kill_pipe[2];
static void block_everything(void)
{
    sigset_t all = ~0ull;
    SC(SYS_sigprocmask, SIG_SETMASK, &all, 0);
    for (int sig = 1; sig <= NSIG; sig++) {
        struct sigaction sa = {.sa_handler = SIG_IGN};
        SC(SYS_sigaction, sig, &sa, 0);
    }
}
static void victim_read(void)
{
    char c;
    block_everything();
    SC(SYS_read, kill_pipe[0], &c, 1);
}
static void victim_sleep(void)
{
    struct timespec ts = {100, 0};
    block_everything();
    SC(SYS_nanosleep, &ts, 0);
}
static void victim_futex(void)
{
    static int word;
    block_everything();
    SC(SYS_futex, &word, FUTEX_WAIT, 0, 0);
}
static void victim_suspend(void)
{
    sigset_t all = ~0ull;
    block_everything();
    SC(SYS_sigsuspend, &all);
}
static void victim_wait(void)
{
    block_everything();
    if (SC(SYS_fork) == 0) victim_sleep();
    SC(SYS_waitpid, -1, 0, 0, 0);
}
static void victim_spin(void)
{
    block_everything();
    for (;;) {}
}
static void victim_stopped(void)
{
    SC(SYS_kill, self(), SIGSTOP);
    for (;;) {}
}
static void t_sig_kill(void)
{
    static void (*const victims[])(void) = {victim_read, victim_sleep, victim_futex,
                                            victim_suspend, victim_wait, victim_spin,
                                            victim_stopped};
    CHECK_EQ(SC(SYS_pipe2, kill_pipe, 0), 0);
    for (unsigned i = 0; i < sizeof(victims) / sizeof(victims[0]); i++) {
        long pid = SC(SYS_fork);
        if (pid == 0) {
            SC(SYS_setpgid, 0, 0);              /* with whatever it starts */
            victims[i]();
            kt_exit(0);
        }
        msleep(40);                             /* let it get there */
        CHECK_EQ(SC(SYS_kill, pid, SIGTERM), 0);        /* ignored or blocked */
        msleep(10);
        CHECK_EQ(SC(SYS_waitpid, pid, 0, WNOHANG, 0), 0);
        uint64_t start = now_ms();
        CHECK_EQ(SC(SYS_kill, pid, SIGKILL), 0);
        int status = wait_for(pid);
        CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
        CHECK(now_ms() - start < 500);
        SC(SYS_kill, -pid, SIGKILL);
    }
    /* Init cannot be killed or stopped by accident. */
    CHECK_EQ(SC(SYS_kill, 1, SIGKILL), 0);
    CHECK_EQ(SC(SYS_kill, 1, SIGSTOP), 0);
    CHECK_EQ(SC(SYS_kill, 1, SIGTERM), 0);
    msleep(20);
    CHECK_EQ(SC(SYS_kill, 1, 0), 0);
}

static void t_sig_stop_continue(void)
{
    int status = 0;
    long pid = SC(SYS_fork);
    if (pid == 0) {
        /* Counts in shared memory would be nicer; exit after being told. */
        handle(SIGUSR1, on_signal, 0);
        while (!sig_count) msleep(5);
        kt_exit(21);
    }
    msleep(30);
    CHECK_EQ(SC(SYS_waitpid, pid, &status, WNOHANG | WUNTRACED | WCONTINUED, 0), 0);
    CHECK_EQ(SC(SYS_kill, pid, SIGSTOP), 0);
    CHECK_EQ(SC(SYS_waitpid, pid, &status, WUNTRACED, 0), pid);
    CHECK(WIFSTOPPED(status) && WSTOPSIG(status) == SIGSTOP);
    CHECK_EQ(SC(SYS_waitpid, pid, &status, WNOHANG | WUNTRACED, 0), 0);        /* reported once */
    /* Signals wait while it is stopped. */
    CHECK_EQ(SC(SYS_kill, pid, SIGUSR1), 0);
    msleep(50);
    CHECK_EQ(SC(SYS_waitpid, pid, &status, WNOHANG, 0), 0);
    static struct si_proc procs[64];
    long bytes = SC(SYS_sysinfo, SYSINFO_PROCS, procs, sizeof(procs), 0);
    for (size_t i = 0; bytes > 0 && i < (size_t)bytes / sizeof(procs[0]) && i < 64; i++)
        if (procs[i].pid == pid) CHECK_EQ(procs[i].state, 'T');
    CHECK_EQ(SC(SYS_kill, pid, SIGCONT), 0);
    CHECK_EQ(SC(SYS_waitpid, pid, &status, WCONTINUED, 0), pid);
    CHECK(WIFCONTINUED(status));
    CHECK_EQ(SC(SYS_waitpid, pid, &status, 0, 0), pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 21);

    /* SIGTSTP by default stops too; a sleeping process continues to sleep
     * afterwards instead of failing with EINTR. */
    pid = SC(SYS_fork);
    if (pid == 0) {
        struct timespec ts = {0, 200000000}, rem;
        uint64_t start = now_ms();
        SC(SYS_setpgid, 0, 0);                  /* a job of its own, not an orphan */
        long r = SC(SYS_nanosleep, &ts, &rem);
        kt_exit(r == 0 && now_ms() - start >= 200 ? 0 : 1);
    }
    msleep(40);
    CHECK_EQ(SC(SYS_kill, pid, SIGTSTP), 0);
    CHECK_EQ(SC(SYS_waitpid, pid, &status, WUNTRACED, 0), pid);
    CHECK(WIFSTOPPED(status) && WSTOPSIG(status) == SIGTSTP);
    msleep(40);
    CHECK_EQ(SC(SYS_kill, pid, SIGCONT), 0);
    CHECK_EQ(wait_for(pid), 0);
}

static void t_sig_child(void)
{
    /* SIGCHLD announces the end of a child... */
    sig_count = 0;
    handle(SIGCHLD, on_signal, SA_RESTART);
    long pid = SC(SYS_fork);
    if (pid == 0) kt_exit(0);
    CHECK_EQ(wait_for(pid), 0);
    CHECK(sig_count >= 1 && sig_last == SIGCHLD && sig_sender == pid);
    /* ...and when it is ignored, children need no waiting for. */
    disposition(SIGCHLD, SIG_IGN);
    pid = SC(SYS_fork);
    if (pid == 0) {
        msleep(30);
        kt_exit(0);
    }
    int status;
    CHECK_EQ(SC(SYS_waitpid, pid, &status, 0, 0), -ECHILD);
    CHECK_EQ(SC(SYS_kill, pid, 0), -ESRCH);
}

static void t_sig_timer(void)
{
    struct itimerval tv = {{0, 20000}, {0, 20000}}, old = {{9, 9}, {9, 9}}, off = {{0, 0}, {0, 0}};
    sig_count = 0;
    handle(SIGALRM, on_signal, SA_RESTART);
    CHECK_EQ(SC(SYS_setitimer, 3, &tv, 0), -EINVAL);
    CHECK_EQ(SC(SYS_setitimer, ITIMER_REAL, 8, 0), -EFAULT);
    tv.it_value.tv_usec = 1000000;
    CHECK_EQ(SC(SYS_setitimer, ITIMER_REAL, &tv, 0), -EINVAL);
    tv.it_value.tv_usec = 20000;
    CHECK_EQ(SC(SYS_setitimer, ITIMER_REAL, &tv, &old), 0);
    CHECK(old.it_value.tv_sec == 0 && old.it_value.tv_usec == 0);
    uint64_t start = now_ms();
    while (sig_count < 5 && now_ms() - start < 2000) {}
    uint64_t took = now_ms() - start;
    CHECK(sig_count >= 5);
    CHECK(took >= 80 && took < 600);
    CHECK_EQ(SC(SYS_setitimer, ITIMER_REAL, &off, &old), 0);
    CHECK(old.it_interval.tv_usec == 20000 && old.it_value.tv_usec > 0 && old.it_value.tv_usec <= 20000);
    int count = sig_count;
    msleep(80);
    CHECK_EQ(sig_count, count);
    /* One shot. */
    tv = (struct itimerval){{0, 0}, {0, 30000}};
    CHECK_EQ(SC(SYS_setitimer, ITIMER_REAL, &tv, 0), 0);
    msleep(120);
    CHECK_EQ(sig_count, count + 1);
    CHECK_EQ(SC(SYS_setitimer, ITIMER_REAL, 0, &old), 0);
    CHECK(old.it_value.tv_sec == 0 && old.it_value.tv_usec == 0);
}

/* The interrupted program must not notice a handler: registers, flags and
 * floating point state are restored exactly. */
static void on_clobber(int sig, struct siginfo_min *info, void *context)
{
    volatile double x = 3.5;
    (void)sig, (void)info, (void)context;
    for (int i = 0; i < 20; i++) x = x * 1.25 + (double)i;
    sig_count++;
}
static void t_sig_state(void)
{
    struct itimerval tv = {{0, 4000}, {0, 4000}}, off = {{0, 0}, {0, 0}};
    sig_count = 0;
    handle(SIGALRM, on_clobber, SA_RESTART);
    CHECK_EQ(SC(SYS_setitimer, ITIMER_REAL, &tv, 0), 0);
    uint64_t start = now_ms();
    int rounds = 0, bad = 0;
    while (now_ms() - start < 300) {
        double sum = 0.0;
        uint64_t h = 1469598103934665603ull;
        for (int i = 1; i <= 20000; i++) {
            sum += (double)i * 0.5;
            h = (h ^ (uint64_t)i) * 1099511628211ull;
        }
        static uint64_t first;
        if (!rounds) first = h;
        bad |= sum != 100005000.0 || h != first;
        rounds++;
    }
    CHECK_EQ(SC(SYS_setitimer, ITIMER_REAL, &off, 0), 0);
    CHECK(sig_count > 20);
    CHECK(rounds > 3);
    CHECK_EQ(bad, 0);
#ifdef __x86_64__
    /* The 128 bytes below the stack pointer belong to the program. */
    long me = SC(SYS_getpid);
    uint64_t kept = 0;
    handle(SIGUSR1, on_clobber, 0);
    __asm__ volatile("movq $0x1122334455667788, %%rax\n"
                     "movq %%rax, -8(%%rsp)\n"
                     "movq %%rax, -120(%%rsp)\n"
                     "movq $7, %%rax\n"                 /* SYS_kill(me, SIGUSR1) */
                     "int $0x80\n"
                     "movq -8(%%rsp), %%rax\n"
                     "xorq -120(%%rsp), %%rax\n"
                     : "=a"(kept) : "D"(me), "S"((long)SIGUSR1) : "memory", "cc");
    CHECK_EQ(kept, 0);
#endif
}

static void t_sig_permissions(void)
{
    /* An ordinary user signals only its own processes. */
    long root_child = SC(SYS_fork);
    if (root_child == 0) {
        msleep(2000);
        kt_exit(0);
    }
    long pid = SC(SYS_fork);
    if (pid == 0) {
        SC(SYS_setuid, 700);
        long own = SC(SYS_fork);
        if (own == 0) {
            msleep(2000);
            kt_exit(0);
        }
        int bad = SC(SYS_kill, root_child, SIGKILL) != -EPERM;
        bad |= SC(SYS_kill, root_child, 0) != -EPERM;
        bad |= SC(SYS_tkill, root_child, SIGKILL) != -EPERM;
        bad |= SC(SYS_kill, own, SIGKILL) != 0;
        bad |= WTERMSIG(wait_for(own)) != SIGKILL;
        /* "Everybody" means everybody it may signal: nobody is left. */
        bad |= SC(SYS_kill, -1, SIGKILL) != -EPERM;
        kt_exit(bad);
    }
    CHECK_EQ(wait_for(pid), 0);
    CHECK_EQ(SC(SYS_kill, root_child, SIGKILL), 0);
    CHECK_EQ(WTERMSIG(wait_for(root_child)), SIGKILL);
}

/* ====================================================================================
 * mem_: memory, threads, futexes
 * ==================================================================================== */
static volatile char *probe;
/* An address at which nothing is mapped (until the next mmap). */
static void *hole(void)
{
    void *p = map(PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE);
    SC(SYS_munmap, p, PAGE);
    return p;
}
static void touch_read(void) { (void)probe[0]; }
static void touch_write(void) { probe[0] = 1; }

static void t_mem_mmap(void)
{
    const int rw = PROT_READ | PROT_WRITE;
    /* Fresh memory is zero, private and where it says it is. */
    unsigned char *p = map(8 * PAGE, rw, MAP_PRIVATE);
    CHECK(!map_failed(p) && ((uintptr_t)p & (PAGE - 1)) == 0);
    int zero = 1;
    for (size_t i = 0; i < 8 * PAGE; i += 97) zero &= p[i] == 0;
    CHECK(zero);
    p[0] = 1, p[8 * PAGE - 1] = 2;
    /* Lengths are rounded up to pages. */
    unsigned char *one = map(1, rw, MAP_PRIVATE);
    one[PAGE - 1] = 5;
    CHECK_EQ(SC(SYS_munmap, one, 1), 0);
    probe = (char *)one;
    CHECK_KILLED(touch_read, SIGSEGV);

    /* A hole in the middle; the rest stays. */
    CHECK_EQ(SC(SYS_munmap, p + 2 * PAGE, 3 * PAGE), 0);
    CHECK(p[0] == 1 && p[8 * PAGE - 1] == 2);
    probe = (char *)p + 3 * PAGE;
    CHECK_KILLED(touch_read, SIGSEGV);
    /* MAP_FIXED puts new memory exactly there, replacing what was. */
    p[5 * PAGE] = 9;
    unsigned char *q = (unsigned char *)SC(SYS_mmap, p + 2 * PAGE, 4 * PAGE, rw,
                                           MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS, -1, 0);
    CHECK(q == p + 2 * PAGE);
    CHECK_EQ(p[5 * PAGE], 0);
    /* A hint that is taken is not used; the kernel finds another place. */
    unsigned char *r = (unsigned char *)SC(SYS_mmap, p, PAGE, rw, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(!map_failed(r) && r != p);

    /* Protection. */
    CHECK_EQ(SC(SYS_mprotect, p, PAGE, PROT_READ), 0);
    CHECK_EQ(p[0], 1);
    probe = (char *)p;
    CHECK_KILLED(touch_write, SIGSEGV);
    CHECK_OK(touch_read);
    CHECK_EQ(SC(SYS_mprotect, p, PAGE, PROT_NONE), 0);
    CHECK_KILLED(touch_read, SIGSEGV);
    CHECK_EQ(SC(SYS_mprotect, p, PAGE, rw), 0);
    CHECK_EQ(p[0], 1);                          /* the contents survived */
    CHECK_EQ(SC(SYS_mprotect, p, 0, PROT_READ), 0);
    CHECK_EQ(SC(SYS_mprotect, hole(), PAGE, PROT_READ), -ENOMEM);
    CHECK_EQ(SC(SYS_mprotect, p + 1, PAGE, PROT_READ), -EINVAL);
    CHECK_EQ(SC(SYS_mprotect, p, PAGE, 8), -EINVAL);
    CHECK_EQ(SC(SYS_mprotect, KERNEL_ADDRESS, PAGE, rw), -EINVAL);

    /* Never writable and executable at once; one after the other works. */
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, rw | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), -EACCES);
    CHECK_EQ(SC(SYS_mprotect, p, PAGE, rw | PROT_EXEC), -EACCES);
    unsigned char *code = map(PAGE, rw, MAP_PRIVATE);
    code[0] = 0xb8, code[1] = 42, code[2] = code[3] = code[4] = 0, code[5] = 0xc3;      /* mov eax, 42; ret */
    CHECK_EQ(SC(SYS_mprotect, code, PAGE, PROT_READ | PROT_EXEC), 0);
    CHECK_EQ(((int (*)(void))(uintptr_t)code)(), 42);
    probe = (char *)code;
    CHECK_KILLED(touch_write, SIGSEGV);

    /* Arguments. */
    CHECK_EQ(SC(SYS_mmap, 0, 0, rw, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), -EINVAL);
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, rw, MAP_ANONYMOUS, -1, 0), -EINVAL);
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, rw, MAP_PRIVATE | MAP_SHARED | MAP_ANONYMOUS, -1, 0), -EINVAL);
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, rw, MAP_PRIVATE | MAP_ANONYMOUS | 0x400000, -1, 0), -EINVAL);
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, 0x10, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), -EINVAL);
    CHECK_EQ(SC(SYS_mmap, 123, PAGE, rw, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0), -EINVAL);
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, rw, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0), -EINVAL);
    CHECK_EQ(SC(SYS_mmap, KERNEL_ADDRESS, PAGE, rw, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0), -EINVAL);
    CHECK_EQ(SC(SYS_mmap, 0, ~0ul, rw, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), -EINVAL);
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, rw, MAP_PRIVATE, 99, 0), -EBADF);
    CHECK_EQ(SC(SYS_munmap, p + 1, PAGE), -EINVAL);
    CHECK_EQ(SC(SYS_munmap, p, 0), -EINVAL);
    CHECK_EQ(SC(SYS_munmap, KERNEL_ADDRESS, PAGE), -EINVAL);
    CHECK_EQ(SC(SYS_munmap, 0, PAGE), -EINVAL);
    CHECK_EQ(SC(SYS_munmap, hole(), PAGE), 0);          /* nothing there: fine */
    CHECK_EQ(SC(SYS_msync, p, PAGE, MS_SYNC), 0);
    CHECK_EQ(SC(SYS_msync, p, PAGE, MS_ASYNC), 0);
    CHECK_EQ(SC(SYS_msync, p, PAGE, MS_SYNC | MS_ASYNC), -EINVAL);
    CHECK_EQ(SC(SYS_msync, p, PAGE, 0), -EINVAL);
    CHECK_EQ(SC(SYS_msync, hole(), PAGE, MS_SYNC), -ENOMEM);
    CHECK_EQ(SC(SYS_msync, p + 1, PAGE, MS_SYNC), -EINVAL);

    /* A lot of address space costs nothing until it is touched. */
    uint64_t before = free_memory(0);
    unsigned char *huge = map(512ul << 20, rw, MAP_PRIVATE);
    CHECK(!map_failed(huge));
    huge[0] = 1, huge[(512ul << 20) - 1] = 2;
    CHECK(before - free_memory(0) < (4ul << 20));
    CHECK_EQ(SC(SYS_munmap, huge, 512ul << 20), 0);
}

static void t_mem_files(void)
{
    static char data[3 * 4096 + 100];
    for (size_t i = 0; i < sizeof(data); i++) data[i] = (char)('a' + i % 23);
    CHECK_EQ(write_file("/t/mapped", data, sizeof(data), 0644), 0);
    long fd = SC(SYS_open, "/t/mapped", O_RDONLY, 0);
    CHECK(fd >= 0);
    /* A private mapping shows the file, zero behind its end, and keeps
     * changes to itself. */
    char *p = (char *)SC(SYS_mmap, 0, 4 * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    CHECK(!map_failed(p));
    CHECK(!kt_memcmp(p, data, sizeof(data)));
    CHECK(p[sizeof(data)] == 0 && p[4 * PAGE - 1] == 0);
    p[10] = '!';
    char back[16];
    CHECK_EQ(SC(SYS_pread, fd, back, sizeof(back), 0, 0), (long)sizeof(back));
    CHECK_EQ(back[10], data[10]);
    /* At a page offset. */
    char *second = (char *)SC(SYS_mmap, 0, PAGE, PROT_READ, MAP_PRIVATE, fd, 2);
    CHECK(!map_failed(second));
    CHECK(!kt_memcmp(second, data + 2 * PAGE, PAGE));
    /* The mapping outlives the descriptor, and is shared read-only. */
    char *shared = (char *)SC(SYS_mmap, 0, PAGE, PROT_READ, MAP_SHARED, fd, 0);
    CHECK(!map_failed(shared));
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0), -EACCES);
    CHECK_EQ(SC(SYS_close, fd), 0);
    CHECK(!kt_memcmp(shared, data, PAGE) && second[5] == data[2 * PAGE + 5]);
    CHECK_EQ(SC(SYS_mprotect, shared, PAGE, PROT_READ | PROT_WRITE), -EACCES);
    /* Descriptors that cannot be mapped. */
    fd = SC(SYS_open, "/t/mapped", O_WRONLY, 0);
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, PROT_READ, MAP_PRIVATE, fd, 0), -EACCES);
    SC(SYS_close, fd);
    fd = SC(SYS_open, "/dev/null", O_RDWR, 0);
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, PROT_READ, MAP_PRIVATE, fd, 0), -ENODEV);
    SC(SYS_close, fd);
    fd = SC(SYS_open, "/t", O_RDONLY, 0);
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, PROT_READ, MAP_PRIVATE, fd, 0), -ENODEV);
    SC(SYS_close, fd);
}

static void t_mem_shared(void)
{
    const int rw = PROT_READ | PROT_WRITE;
    /* Shared anonymous memory stays shared across fork; private does not. */
    int *shared = map(PAGE, rw, MAP_SHARED), *private = map(PAGE, rw, MAP_PRIVATE);
    CHECK(!map_failed(shared) && !map_failed(private));
    long pid = SC(SYS_fork);
    if (pid == 0) {
        shared[0] = 1234;
        private[0] = 5678;
        kt_exit(0);
    }
    CHECK_EQ(wait_for(pid), 0);
    CHECK_EQ(shared[0], 1234);
    CHECK_EQ(private[0], 0);

    /* A shared memory object: two mappings of one descriptor, and a child. */
    long fd = SC(SYS_shm_create, "test", 2 * PAGE, 0);
    CHECK(fd >= 0);
    int *a = (int *)SC(SYS_mmap, 0, 2 * PAGE, rw, MAP_SHARED, fd, 0);
    int *b = (int *)SC(SYS_mmap, 0, PAGE, rw, MAP_SHARED, fd, 1);
    CHECK(!map_failed(a) && !map_failed(b) && a != b);
    a[1024] = 99;                               /* first word of the second page */
    CHECK_EQ(b[0], 99);
    pid = SC(SYS_fork);
    if (pid == 0) {
        b[1] = 77;
        kt_exit(a[1024] == 99 ? 0 : 1);
    }
    CHECK_EQ(wait_for(pid), 0);
    CHECK_EQ(a[1025], 77);
    CHECK_EQ(SC(SYS_mmap, 0, PAGE, rw, MAP_PRIVATE, fd, 0), -EINVAL);
    CHECK_EQ(SC(SYS_mmap, 0, 8 * PAGE, rw, MAP_SHARED, fd, 0), -EINVAL);

    /* A futex in shared memory is the same futex in both processes... */
    shared[1] = 0;
    pid = SC(SYS_fork);
    if (pid == 0) {
        msleep(40);
        shared[1] = 1;
        kt_exit(SC(SYS_futex, &shared[1], FUTEX_WAKE, 10, 0) == 1 ? 0 : 1);
    }
    CHECK_EQ(SC(SYS_futex, &shared[1], FUTEX_WAIT, 0, 0), 0);
    CHECK_EQ(shared[1], 1);
    CHECK_EQ(wait_for(pid), 0);
    /* ...while one in private memory is not, although the address is. */
    pid = SC(SYS_fork);
    if (pid == 0) {
        msleep(30);
        kt_exit(SC(SYS_futex, &private[1], FUTEX_WAKE, 10, 0) == 0 ? 0 : 1);
    }
    struct timespec ts = {0, 100000000};
    CHECK_EQ(SC(SYS_futex, &private[1], FUTEX_WAIT, 0, &ts), -ETIMEDOUT);
    CHECK_EQ(wait_for(pid), 0);
}

static void t_mem_futex(void)
{
    static int word = 5;
    struct timespec ts = {0, 40000000}, bad = {0, -1};
    CHECK_EQ(SC(SYS_futex, &word, FUTEX_WAIT, 4, 0), -EAGAIN);         /* not the value */
    uint64_t start = now_ms();
    CHECK_EQ(SC(SYS_futex, &word, FUTEX_WAIT, 5, &ts), -ETIMEDOUT);
    uint64_t waited = now_ms() - start;
    CHECK(waited >= 36 && waited < 500);
    CHECK_EQ(SC(SYS_futex, &word, FUTEX_WAKE, 1, 0), 0);               /* nobody there */
    CHECK_EQ(SC(SYS_futex, &word, FUTEX_WAIT, 5, &bad), -EINVAL);
    CHECK_EQ(SC(SYS_futex, &word, FUTEX_WAIT, 5, 8), -EFAULT);
    CHECK_EQ(SC(SYS_futex, &word, 9, 5, 0), -EINVAL);
    CHECK_EQ(SC(SYS_futex, (char *)&word + 1, FUTEX_WAIT, 5, 0), -EINVAL);     /* unaligned */
    CHECK_EQ(SC(SYS_futex, 0, FUTEX_WAIT, 0, 0), -EFAULT);
    CHECK_EQ(SC(SYS_futex, 16, FUTEX_WAIT, 0, 0), -EFAULT);
    CHECK_EQ(SC(SYS_futex, KERNEL_ADDRESS, FUTEX_WAIT, 0, 0), -EFAULT);
    CHECK_EQ(SC(SYS_futex, KERNEL_ADDRESS, FUTEX_WAKE, 1, 0), -EFAULT);
}

/* --- Threads ------------------------------------------------------------------------------------ */
static int counter_lock, counter;
static void count_thread(void *arg)
{
    for (int i = 0; i < 2000; i++) {
        lock(&counter_lock);
        int v = counter;
        if ((i & 255) == 0) SC(SYS_sched_yield);        /* invite a race */
        counter = v + 1;
        unlock(&counter_lock);
    }
    SC(SYS_thread_exit, (long)arg);
}
static uintptr_t tls_seen[4];
static void tls_thread(void *arg)
{
    uintptr_t index = (uintptr_t)arg, word = 0;
    for (int i = 0; i < 50; i++) {
        TLS_WORD(word);
        if (word != 0x7000 + index) word = ~0ul, i = 50;
        SC(SYS_sched_yield);
    }
    tls_seen[index] = word;
    SC(SYS_thread_exit, 0);
}
static void t_mem_threads(void)
{
    enum { N = 4 };
    static int tids[N];
    static uintptr_t tls_blocks[N];
    long me = SC(SYS_getpid);
    for (uintptr_t i = 0; i < N; i++) {
        long tid = thread_start(count_thread, (void *)i, &tids[i], 0);
        CHECK(tid > 0 && tid != me);
        CHECK(tids[i] == tid || tids[i] == 0);          /* set before it runs */
    }
    for (int i = 0; i < N; i++) thread_join(&tids[i]);
    CHECK_EQ(counter, N * 2000);
    CHECK_EQ(SC(SYS_getpid), me);

    /* Each thread has the thread pointer it was created with. */
    for (uintptr_t i = 0; i < N; i++) {
        tls_blocks[i] = 0x7000 + i;
        CHECK(thread_start(tls_thread, (void *)i, &tids[i], (uintptr_t)&tls_blocks[i]) > 0);
    }
    for (int i = 0; i < N; i++) thread_join(&tids[i]);
    for (uintptr_t i = 0; i < N; i++) CHECK_EQ(tls_seen[i], 0x7000 + i);
    /* And the first thread can set its own. */
    uintptr_t mine = 0xabcd, word = 0;
    CHECK_EQ(SC(SYS_set_tls, &mine), 0);
    TLS_WORD(word);
    CHECK_EQ(word, 0xabcd);

    /* The process sees its threads. */
    static struct si_thread list[16];
    long tid = thread_start(spin_thread, 0, &tids[0], 0);
    msleep(20);
    long bytes = SC(SYS_sysinfo, SYSINFO_THREADS, list, sizeof(list), me);
    CHECK_EQ(bytes, 2 * (long)sizeof(list[0]));
    CHECK(list[0].tid == me && list[1].tid == tid && list[1].pid == me);
    CHECK_EQ(SC(SYS_tkill, tid, 0), 0);

    /* Bad arguments. */
    struct thread_args a = {spin_thread, 0, (void *)8, THREAD_STACK, 0, 0};
    CHECK_EQ(SC(SYS_thread_create, 8), -EFAULT);
    a.stack = (void *)KERNEL_ADDRESS;
    CHECK_EQ(SC(SYS_thread_create, &a), -EINVAL);
    a.stack = map(THREAD_STACK, PROT_READ | PROT_WRITE, MAP_PRIVATE);
    a.stack_size = 16;
    CHECK_EQ(SC(SYS_thread_create, &a), -EINVAL);
    a.stack_size = THREAD_STACK, a.tls = KERNEL_ADDRESS;
    CHECK_EQ(SC(SYS_thread_create, &a), -EINVAL);
    a.tls = 0, a.tid_ptr = (int *)KERNEL_ADDRESS;
    CHECK_EQ(SC(SYS_thread_create, &a), -EINVAL);
    a.tid_ptr = hole();
    CHECK_EQ(SC(SYS_thread_create, &a), -EFAULT);
    a.tid_ptr = 0, a.entry = (void (*)(void *))KERNEL_ADDRESS;
    CHECK_EQ(SC(SYS_thread_create, &a), -EINVAL);
    bytes = SC(SYS_sysinfo, SYSINFO_THREADS, list, sizeof(list), me);
    CHECK_EQ(bytes, 2 * (long)sizeof(list[0]));         /* none of them left a thread */
}

/* How a process with threads ends. */
static void exit_group_thread(void *arg)
{
    (void)arg;
    msleep(20);
    kt_exit(9);
}
static void end_by_thread_exit_group(void)
{
    static int tid;
    thread_start(exit_group_thread, 0, &tid, 0);
    struct timespec ts = {100, 0};
    SC(SYS_nanosleep, &ts, 0);
    kt_exit(1);
}
static void late_thread(void *arg)
{
    (void)arg;
    msleep(50);
    SC(SYS_thread_exit, 5);                     /* the last thread's code counts */
}
static void end_by_last_thread(void)
{
    static int tid;
    thread_start(late_thread, 0, &tid, 0);
    SC(SYS_thread_exit, 77);
}
static void crash_thread(void *arg)
{
    (void)arg;
    f_null_write();
}
static void end_by_crash(void)
{
    static int tid;
    thread_start(spin_thread, 0, &tid, 0);
    thread_start(crash_thread, 0, &tid, 0);
    msleep(5000);
}
static void end_by_bad_stack(void)
{
    /* The stack is mapped but cannot be written: the thread dies of it. */
    void *stack = map(THREAD_STACK, PROT_READ, MAP_PRIVATE);
    struct thread_args a = {spin_thread, 0, stack, THREAD_STACK, 0, 0};
    SC(SYS_thread_create, &a);
    msleep(5000);
}
static void fork_in_thread(void *arg)
{
    /* Only the calling thread exists in the child. */
    long pid = SC(SYS_fork);
    (void)arg;
    if (pid == 0) {
        static struct si_thread list[8];
        long bytes = SC(SYS_sysinfo, SYSINFO_THREADS, list, sizeof(list), self());
        kt_exit(bytes == (long)sizeof(list[0]) && SC(SYS_gettid) == SC(SYS_getpid) ? 0 : 1);
    }
    kt_exit(wait_for(pid) == 0 ? 0 : 1);
}
static void end_by_thread_fork(void)
{
    static int tid;
    thread_start(spin_thread, 0, &tid, 0);
    thread_start(fork_in_thread, 0, &tid, 0);
    msleep(5000);
}
static volatile int thread_signal_tid;
static void on_thread_signal(int sig, struct siginfo_min *info, void *context)
{
    (void)sig, (void)info, (void)context;
    thread_signal_tid = (int)SC(SYS_gettid);
}
static void signal_target(void *arg)
{
    (void)arg;
    while (!thread_signal_tid) msleep(5);
    SC(SYS_thread_exit, 0);
}
static void t_mem_thread_ends(void)
{
    int status = in_child(end_by_thread_exit_group);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 9);
    status = in_child(end_by_last_thread);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 5);
    CHECK_KILLED(end_by_crash, SIGSEGV);
    CHECK_KILLED(end_by_bad_stack, SIGSEGV);
    CHECK_OK(end_by_thread_fork);
    /* A signal for one thread is handled by that thread. */
    static int tid_word;
    handle(SIGUSR1, on_thread_signal, 0);
    long tid = thread_start(signal_target, 0, &tid_word, 0);
    msleep(20);
    CHECK_EQ(SC(SYS_tkill, tid, SIGUSR1), 0);
    thread_join(&tid_word);
    CHECK_EQ(thread_signal_tid, tid);
    CHECK_EQ(SC(SYS_tkill, tid, SIGUSR1), -ESRCH);      /* it is gone */
}

/* ====================================================================================
 * fuzz_: the fuzzers are programs of their own
 * ==================================================================================== */
static void t_fuzz_syscalls(void)
{
    char *argv[] = {"/fuzz", "syscalls", 0};
    CHECK_EQ(run_program("/fuzz", argv, 0, 0, 0, 0), 0);
}
static void t_fuzz_elf(void)
{
    char *argv[] = {"/fuzz", "elf", 0};
    CHECK_EQ(run_program("/fuzz", argv, 0, 0, 0, 0), 0);
}

/* ====================================================================================
 * The runner
 * ==================================================================================== */
static const struct {
    const char *name;
    void (*fn)(void);
    unsigned seconds;
} tests[] = {
    {"proc_isolation_memory", t_isolation_memory, 60},
    {"proc_isolation_instructions", t_isolation_instructions, 60},
    {"proc_fork_cow", t_fork_cow, 60},
    {"proc_fork_inherits", t_fork_inherits, 30},
    {"proc_wait", t_wait, 30},
    {"proc_orphans", t_orphans, 30},
    {"proc_groups_sessions", t_groups_sessions, 30},
    {"proc_credentials", t_credentials, 30},
    {"proc_exec_arguments", t_exec_arguments, 60},
    {"proc_exec_errors", t_exec_errors, 60},
    {"proc_exec_scripts", t_exec_scripts, 30},
    {"proc_exec_state", t_exec_state, 30},
    {"proc_exec_setuid", t_exec_setuid, 30},
    {"proc_exec_layout", t_exec_layout, 60},
    {"proc_exec_threads", t_exec_threads, 30},
    {"proc_spawn", t_spawn, 60},
    {"proc_preemption", t_preemption, 30},
    {"proc_priority", t_priority, 30},
    {"proc_time", t_time, 30},
    {"proc_system", t_system, 30},
    {"proc_sysinfo", t_sysinfo, 30},
    {"proc_no_leaks", t_no_leaks, 200},
    {"sig_basics", t_sig_basics, 30},
    {"sig_defaults", t_sig_defaults, 30},
    {"sig_flags", t_sig_flags, 30},
    {"sig_nesting", t_sig_nesting, 30},
    {"sig_faults", t_sig_faults, 60},
    {"sig_interrupt", t_sig_interrupt, 30},
    {"sig_suspend", t_sig_suspend, 30},
    {"sig_kill", t_sig_kill, 60},
    {"sig_stop_continue", t_sig_stop_continue, 30},
    {"sig_child", t_sig_child, 30},
    {"sig_timer", t_sig_timer, 30},
    {"sig_state", t_sig_state, 30},
    {"sig_permissions", t_sig_permissions, 30},
    {"mem_mmap", t_mem_mmap, 60},
    {"mem_files", t_mem_files, 30},
    {"mem_shared", t_mem_shared, 30},
    {"mem_futex", t_mem_futex, 30},
    {"mem_threads", t_mem_threads, 60},
    {"mem_thread_ends", t_mem_thread_ends, 60},
    {"fuzz_syscalls", t_fuzz_syscalls, 240},
    {"fuzz_elf", t_fuzz_elf, 240},
};

int main(int argc, char **argv)
{
    static char cmdline[512];
    const char *select = "";
    int passed = 0, failed = 0;
    (void)argc, (void)argv;
    if (SC(SYS_getpid) != 1) return 98;
    if (SC(SYS_sysinfo, SYSINFO_CMDLINE, cmdline, sizeof(cmdline) - 1, 0) > 0) {
        const char *option = kt_strstr(cmdline, "utest=");
        if (option) {
            select = option + 6;
            for (char *end = (char *)select; *end; end++)
                if (*end == ' ') *end = 0;
        }
    }
    for (unsigned i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        if (kt_memcmp(tests[i].name, select, kt_strlen(select))) continue;
        uint64_t start = now_ms();
        long pid = SC(SYS_fork);
        if (pid == 0) {
            tests[i].fn();
            kt_exit(kt_failures ? 1 : 0);
        }
        /* Init reaps whatever ends, known or not; a test that hangs is
         * killed together with what it started. */
        int status = -1, done = 0;
        while (!done) {
            int s = 0;
            long r = SC(SYS_waitpid, -1, &s, WNOHANG, 0);
            if (r == pid) status = s, done = 1;
            else if (r <= 0 && now_ms() - start > tests[i].seconds * 1000ull) {
                SC(SYS_kill, -1, SIGKILL);
                kt_log("[UTEST] %s ran into its time limit", tests[i].name);
                status = -2;
                while (SC(SYS_waitpid, -1, &s, 0, 0) > 0) {}
                done = 1;
            } else if (r <= 0) {
                struct timespec ts = {0, 2000000};
                SC(SYS_nanosleep, &ts, 0);
            }
        }
        while (SC(SYS_waitpid, -1, 0, WNOHANG, 0) > 0) {}
        if (status == 0) {
            passed++;
            kt_log("[UTEST] PASS %s (%d ms)", tests[i].name, (int)(now_ms() - start));
        } else {
            failed++;
            kt_log("[UTEST] FAIL %s: wait status 0x%x", tests[i].name, status);
        }
    }
    kt_log("[UTEST] DONE passed=%d failed=%d", passed, failed);
    SC(SYS_reboot, REBOOT_MAGIC, REBOOT_POWEROFF);
    return 97;
}
