/* Fuzzers for the two widest gates into the kernel.
 *
 *   fuzz syscalls   every system call number with hostile arguments: wild
 *                   pointers, kernel addresses, buffers that end at an
 *                   unmapped page, huge sizes, structures full of such values
 *   fuzz elf        hundreds of damaged copies of a real program, executed
 *
 * Whatever happens to the children that make the calls, the kernel must
 * stay alive and sane; the exit status is 0 when it did.  The sequence is
 * deterministic, so a failure can be repeated. */
#include "kernel_test.h"

#ifdef __x86_64__
#define KERNEL_ADDRESS 0xFFFFFFFF80100000ul
#define USER_TOP 0x00007FFFFFFF0000ul
#else
#define KERNEL_ADDRESS 0xC0100000ul
#define USER_TOP 0xBFFF0000ul
#endif
#define PAGE 4096ul

static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint64_t rnd(void)
{
    rng ^= rng >> 12, rng ^= rng << 25, rng ^= rng >> 27;
    return rng * 0x2545F4914F6CDD1Dull;
}
static void msleep(unsigned ms)
{
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000l};
    SC(SYS_nanosleep, &ts, 0);
}
static uint64_t now_ms(void)
{
    struct timespec ts;
    SC(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
/* Wait for `pid` at most `ms`, then end it; returns the wait status. */
static int reap(long pid, unsigned ms, int *timed_out)
{
    uint64_t start = now_ms();
    int status = 0;
    for (;;) {
        long r = SC(SYS_waitpid, pid, &status, WNOHANG, 0);
        if (r == pid) return status;
        if (r < 0 && r != -EINTR) return -1;
        if (now_ms() - start > ms) {
            if (timed_out) (*timed_out)++;
            SC(SYS_kill, pid, SIGKILL);
            while (SC(SYS_waitpid, pid, &status, 0, 0) == -EINTR) {}
            return status;
        }
        msleep(2);
    }
}

/* --- System calls ------------------------------------------------------------------- */
static uintptr_t pool[64];
static unsigned pool_size;
static void on_alarm(int sig, struct siginfo_min *info, void *context)
{
    (void)sig, (void)info, (void)context;       /* only there to interrupt */
}

static void build_pool(void)
{
    const int rw = PROT_READ | PROT_WRITE, flags = MAP_PRIVATE | MAP_ANONYMOUS;
    /* Three pages; the middle one is a hole, the last one read-only. */
    char *area = (char *)SC(SYS_mmap, 0, 3 * PAGE, rw, flags, -1, 0);
    uintptr_t *words = (uintptr_t *)SC(SYS_mmap, 0, PAGE, rw, flags, -1, 0);
    unsigned char *noise = (unsigned char *)SC(SYS_mmap, 0, PAGE, rw, flags, -1, 0);
    static char strings[] = "/\0/t\0/t/fz\0.\0/dev/null\0devfs\0tmpfs";
    for (size_t i = 0; i < PAGE; i++) noise[i] = (unsigned char)rnd();
    kt_memset(area, 0xff, PAGE);
    SC(SYS_munmap, area + PAGE, PAGE);
    SC(SYS_mprotect, area + 2 * PAGE, PAGE, PROT_READ);

    static const uintptr_t fixed[] = {
        0, 1, 2, 3, 4, 8, 0x10, 0x7f, 0xff, 0x1000, 0xffff, 0x10000, 0x7fffffff, 0x80000000u,
        0xffffffffu, (uintptr_t)-1, (uintptr_t)-2, (uintptr_t)-4096, KERNEL_ADDRESS,
        KERNEL_ADDRESS + 0x123, USER_TOP, USER_TOP - 1, USER_TOP - PAGE, USER_TOP + PAGE,
        (uintptr_t)1 << (sizeof(long) * 8 - 1), 0x4d696e69u, 0x400000, 0x400123};
    for (unsigned i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++) pool[pool_size++] = fixed[i];
    pool[pool_size++] = (uintptr_t)area;                /* all 0xff, no terminator */
    pool[pool_size++] = (uintptr_t)area + PAGE - 1;     /* one byte, then nothing */
    pool[pool_size++] = (uintptr_t)area + PAGE - 8;
    pool[pool_size++] = (uintptr_t)area + PAGE;         /* unmapped */
    pool[pool_size++] = (uintptr_t)area + 2 * PAGE;     /* read-only zeroes */
    pool[pool_size++] = (uintptr_t)noise;
    pool[pool_size++] = (uintptr_t)noise + 2048;
    pool[pool_size++] = (uintptr_t)words;
    pool[pool_size++] = (uintptr_t)words + 512;
    pool[pool_size++] = (uintptr_t)main;                /* code */
    pool[pool_size++] = (uintptr_t)&pool_size;          /* data */
    for (unsigned i = 0, at = 0; i < 7; i++) {
        pool[pool_size++] = (uintptr_t)strings + at;
        at += (unsigned)kt_strlen(strings + at) + 1;
    }
    /* Structures whose members are all taken from the pool. */
    for (size_t i = 0; i < PAGE / sizeof(uintptr_t); i++) words[i] = pool[rnd() % pool_size];
}

static uintptr_t pick(void)
{
    unsigned r = (unsigned)(rnd() % 16);
    if (r == 0) return (uintptr_t)rnd();                /* anything */
    if (r == 1) return (uintptr_t)(rnd() % 12);         /* small: descriptors, flags */
    return pool[rnd() % pool_size];
}

static void fuzz_one_number(long nr, int privileged)
{
    struct sigaction sa = {.sa_sigaction = on_alarm, .sa_flags = SA_SIGINFO,
                           .sa_restorer = kt_restorer};
    struct itimerval tick = {{0, 8000}, {0, 8000}};
    SC(SYS_setsid);
    if (!privileged) {
        SC(SYS_setgid, 1000);
        SC(SYS_setuid, 1000);
    }
    /* Calls that would wait for ever are interrupted by the timer. */
    SC(SYS_sigaction, SIGALRM, &sa, 0);
    SC(SYS_setitimer, ITIMER_REAL, &tick, 0);
    for (int i = 0; i < 40; i++) {
        uintptr_t a = pick(), b = pick(), c = pick(), d = pick(), e = pick(), f = pick();
        if (nr == SYS_reboot && (uint32_t)a == REBOOT_MAGIC && privileged) continue;
        kt_syscall(nr, (long)a, (long)b, (long)c, (long)d, (long)e, (long)f);
    }
}

static int fuzz_syscalls(void)
{
    int children = 0, timed_out = 0, crashed = 0;
    build_pool();
    SC(SYS_mkdir, "/t", 0777);
    long fd = SC(SYS_open, "/t/fz", O_WRONLY | O_CREAT, 0666);
    if (fd >= 0) SC(SYS_close, fd);
    for (long nr = 0; nr < MINIOS_SYSCALL_MAX + 8; nr++) {
        /* These end or multiply the caller without looking at pointers. */
        if (nr == SYS_exit_group || nr == SYS_thread_exit || nr == SYS_fork) continue;
        for (int privileged = 0; privileged < 2; privileged++) {
            /* As root "everybody" includes this program and its parent. */
            if (privileged && (nr == SYS_kill || nr == SYS_tkill)) continue;
            long pid = SC(SYS_fork);
            if (pid < 0) return 1;
            if (pid == 0) {
                fuzz_one_number(nr, privileged);
                kt_exit(0);
            }
            int status = reap(pid, 400, &timed_out);
            children++;
            crashed += WIFSIGNALED(status) && WTERMSIG(status) != SIGKILL;
            rnd();                              /* the children do not advance it */
        }
    }
    /* Whatever the children left behind (spawned programs, forks) goes too:
     * everything but init, this program and the test that waits for it. */
    static struct si_proc procs[128];
    long me = SC(SYS_getpid), parent = SC(SYS_getppid);
    long listed = SC(SYS_sysinfo, SYSINFO_PROCS, procs, sizeof(procs), 0);
    for (size_t i = 0; listed > 0 && i < (size_t)listed / sizeof(procs[0]) && i < 128; i++)
        if (procs[i].pid > 1 && procs[i].pid != me && procs[i].pid != parent)
            SC(SYS_kill, procs[i].pid, SIGKILL);
    msleep(50);

    /* Is everything still in working order? */
    char *argv[] = {"/helper", "exit", "7", 0};
    struct spawn_args sa = {.path = "/helper", .argv = argv};
    long pid = SC(SYS_spawn, &sa);
    int status = pid > 0 ? reap(pid, 5000, 0) : -1;
    struct si_memory memory;
    long bytes = SC(SYS_sysinfo, SYSINFO_MEMORY, &memory, sizeof(memory), 0);
    kt_log("[UTEST] system call fuzzer: %d processes, %d ended by a signal, %d had to be stopped",
           children, crashed, timed_out);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 7) return 2;
    if (bytes != (long)sizeof(memory) || memory.free < (8ul << 20)) return 3;
    if (SC(SYS_ping) != (long)SYS_PING_MAGIC) return 4;
    return 0;
}

/* --- ELF files ------------------------------------------------------------------------ */
static unsigned char original[512 * 1024], mutant[512 * 1024];

static long store(const char *path, const unsigned char *data, size_t n)
{
    long fd = SC(SYS_open, path, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (fd < 0) return fd;
    size_t done = 0;
    while (done < n) {
        long r = SC(SYS_write, fd, data + done, n - done);
        if (r <= 0) break;
        done += (size_t)r;
    }
    SC(SYS_close, fd);
    SC(SYS_chmod, path, 0755);
    return done == n ? 0 : -EIO;
}

static int fuzz_elf(void)
{
    static const uint64_t values[] = {0, 1, 2, 3, 0x7f, 0x80, 0xff, 0x1000, 0xfff, 0x7fffffff,
                                      0x80000000u, 0xffffffffu, 0xfffff000u, KERNEL_ADDRESS,
                                      USER_TOP, ~0ull, 1ull << 63, 0x400000};
    const char *path = "/fz-elf/program";
    char *argv[] = {"program", "exit", "0", 0};
    int rejected = 0, clean = 0, died = 0, other = 0, timed_out = 0;
    long fd = SC(SYS_open, "/helper", O_RDONLY, 0);
    if (fd < 0) return 1;
    long size = 0, r;
    while ((r = SC(SYS_read, fd, original + size, sizeof(original) - (size_t)size)) > 0) size += r;
    SC(SYS_close, fd);
    if (size < 1024 || size == (long)sizeof(original)) return 2;
    SC(SYS_mkdir, "/fz-elf", 0755);
    /* The file header and the program headers are where the loader looks. */
    const size_t headers = 64 + 12 * 56;

    for (int round = 0; round < 400; round++) {
        size_t length = (size_t)size;
        kt_memcpy(mutant, original, length);
        switch (round % 5) {
        case 0:                                 /* a few bytes of the headers */
            for (int i = 1 + (int)(rnd() % 3); i > 0; i--)
                mutant[rnd() % headers] = (unsigned char)rnd();
            break;
        case 1: {                               /* a header field gets a telling value */
            uint64_t v = values[rnd() % (sizeof(values) / sizeof(values[0]))];
            size_t width = (size_t)1 << (1 + rnd() % 3), at = (rnd() % (headers / 2)) * 2;
            kt_memcpy(mutant + at, &v, width);
            break;
        }
        case 2:                                 /* cut short */
            length = (size_t)(rnd() % (round % 2 ? headers : (size_t)size));
            break;
        case 3:                                 /* damage anywhere: code, data */
            for (int i = 1 + (int)(rnd() % 8); i > 0; i--)
                mutant[rnd() % length] ^= (unsigned char)(1u << (rnd() % 8));
            break;
        default:                                /* noise over a stretch of the headers */
            for (size_t at = rnd() % headers, n = 1 + rnd() % 24; n-- && at < headers; at++)
                mutant[at] = (unsigned char)rnd();
        }
        if (store(path, mutant, length)) return 3;
        long pid;
        if (round & 1) {
            struct spawn_args sa = {.path = path, .argv = argv};
            pid = SC(SYS_spawn, &sa);
        } else {
            pid = SC(SYS_fork);
            if (pid == 0) kt_exit(SC(SYS_execve, path, argv, 0) < 0 ? 111 : 112);
        }
        if (pid < 0) {
            rejected++;
            continue;
        }
        int status = reap(pid, 300, &timed_out);
        if (WIFEXITED(status) && WEXITSTATUS(status) == 111) rejected++;
        else if (status == 0) clean++;
        else if (WIFSIGNALED(status)) died++;
        else other++;
    }
    kt_log("[UTEST] ELF fuzzer: %d refused, %d ran, %d died, %d ended otherwise (%d stopped)",
           rejected, clean, died, other, timed_out);
    /* The fuzzer did reach both the loader and running programs... */
    if (rejected < 40 || clean < 20) return 4;
    /* ...and the undamaged program still works. */
    if (store(path, original, (size_t)size)) return 5;
    argv[2] = "5";
    struct spawn_args sa = {.path = path, .argv = argv};
    long pid = SC(SYS_spawn, &sa);
    int status = pid > 0 ? reap(pid, 5000, 0) : -1;
    return WIFEXITED(status) && WEXITSTATUS(status) == 5 ? 0 : 6;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !kt_strcmp(argv[1], "syscalls")) return fuzz_syscalls();
    if (argc > 1 && !kt_strcmp(argv[1], "elf")) return fuzz_elf();
    return 99;
}
