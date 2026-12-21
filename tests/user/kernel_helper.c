/* The program the kernel tests execute: it reports what a freshly started
 * program sees.  The first argument selects what to do; results travel as
 * the exit status or as text on descriptor 1. */
#include "kernel_test.h"

char big_bss[1 << 20];                  /* not static: the compiler must keep them */
int data_words[3000] = {[0] = 0x11111111, [1500] = 0x22222222, [2999] = 0x33333333};
const char *table[] = {"relocated", "pointers"};

static void out(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = kt_vformat(line, sizeof(line), fmt, ap);
    va_end(ap);
    SC(SYS_write, 1, line, n);
}

static long number(const char *s)
{
    long v = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return v;
}

static int ends_with(const char *s, const char *tail)
{
    size_t n = kt_strlen(s), m = kt_strlen(tail);
    return n >= m && !kt_strcmp(s + n - m, tail);
}

/* 0 when the auxiliary vector describes this very program. */
static int check_auxv(int argc, char **argv)
{
    int found;
    if (kt_auxv(argv, argc, 6 /* AT_PAGESZ */, &found) != 4096 || !found) return 1;
    const uint8_t *random = (const uint8_t *)kt_auxv(argv, argc, 25 /* AT_RANDOM */, &found);
    if (!found || !random) return 2;
    int nonzero = 0;
    for (int i = 0; i < 16; i++) nonzero |= random[i];
    if (!nonzero) return 3;
    const char *execfn = (const char *)kt_auxv(argv, argc, 31 /* AT_EXECFN */, &found);
    if (!found || !kt_strstr(execfn, "helper") || execfn[0] != '/') return 4;
    if (kt_auxv(argv, argc, 11, &found) != (uintptr_t)SC(SYS_getuid) || !found) return 5;
    if (kt_auxv(argv, argc, 12, &found) != (uintptr_t)SC(SYS_geteuid) || !found) return 6;
    if (kt_auxv(argv, argc, 13, &found) != (uintptr_t)SC(SYS_getgid) || !found) return 7;
    if (kt_auxv(argv, argc, 14, &found) != (uintptr_t)SC(SYS_getegid) || !found) return 8;
    /* The program headers in memory: the right count, and the first is a
     * header type we know (PT_PHDR or PT_LOAD). */
    const uint32_t *phdr = (const uint32_t *)kt_auxv(argv, argc, 3 /* AT_PHDR */, &found);
    uintptr_t phnum = kt_auxv(argv, argc, 5, 0), phent = kt_auxv(argv, argc, 4, 0);
    if (!found || !phdr || phnum < 2 || phnum > 32) return 9;
    if (phent != (sizeof(void *) == 8 ? 56 : 32)) return 10;
    if (phdr[0] != 6 && phdr[0] != 1) return 11;
#ifdef KT_STANDALONE
    extern void _start(void);
    if (kt_auxv(argv, argc, 9 /* AT_ENTRY */, &found) != (uintptr_t)_start || !found) return 12;
    if (kt_entry_sp & 15) return 13;            /* the ABI wants 16 bytes */
#endif
    return 0;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    /* As init: end at once, so that the kernel has to deal with it. */
    if (argc == 1 && ends_with(argv[0], "init-exits")) return 3;
    if (argc == 1 && ends_with(argv[0], "init-crashes")) *(volatile int *)8 = 1;

    if (!kt_strcmp(mode, "exit")) return (int)number(argv[2]);
    if (!kt_strcmp(mode, "args")) {
        /* args one "two words" "" last, environment A=1 B=two */
        char **envp = argv + argc + 1;
        if (argc != 6) return 1;
        if (kt_strcmp(argv[2], "one") || kt_strcmp(argv[3], "two words") || argv[4][0] ||
            kt_strcmp(argv[5], "last") || argv[6])
            return 2;
        if (!envp[0] || kt_strcmp(envp[0], "A=1") || !envp[1] || kt_strcmp(envp[1], "B=two") ||
            envp[2])
            return 3;
        return 42;
    }
    if (!kt_strcmp(mode, "arglen")) return kt_strlen(argv[2]) == (size_t)number(argv[3]) ? 0 : 1;
    if (!kt_strcmp(mode, "argc")) return argc == number(argv[2]) ? 0 : 1;
    if (!kt_strcmp(mode, "auxv")) return check_auxv(argc, argv);
    if (!kt_strcmp(mode, "echo")) {
        for (int i = 0; i < argc; i++) out(i ? "|%s" : "%s", argv[i]);
        return 0;
    }
    if (!kt_strcmp(mode, "ids")) {
        out("%d %d %d %d %d", (int)SC(SYS_getuid), (int)SC(SYS_geteuid), (int)SC(SYS_getgid),
            (int)SC(SYS_getegid), (int)kt_auxv(argv, argc, 23 /* AT_SECURE */, 0));
        return 0;
    }
    if (!kt_strcmp(mode, "pid")) {
        out("%d %d %d %d", (int)SC(SYS_getpid), (int)SC(SYS_gettid), (int)SC(SYS_getpgid, 0),
            (int)SC(SYS_getsid, 0));
        return 0;
    }
    if (!kt_strcmp(mode, "cwd")) {
        char buf[128];
        long n = SC(SYS_getcwd, buf, sizeof(buf));
        if (n < 0) return 1;
        out("%s", buf);
        return 0;
    }
    if (!kt_strcmp(mode, "fds")) {              /* which of 0..15 are open */
        for (int fd = 0; fd < 16; fd++) out("%c", SC(SYS_fcntl, fd, F_GETFD, 0) >= 0 ? 'o' : '-');
        return 0;
    }
    if (!kt_strcmp(mode, "sigs")) {             /* dispositions and mask after exec */
        struct sigaction a, b;
        sigset_t mask = 0;
        SC(SYS_sigaction, SIGUSR1, 0, &a);
        SC(SYS_sigaction, SIGUSR2, 0, &b);
        SC(SYS_sigprocmask, SIG_BLOCK, 0, &mask);
        out("%s %s %d", a.sa_handler == SIG_DFL ? "dfl" : a.sa_handler == SIG_IGN ? "ign" : "fn",
            b.sa_handler == SIG_DFL ? "dfl" : b.sa_handler == SIG_IGN ? "ign" : "fn",
            (int)(mask >> (SIGTERM - 1) & 1));
        return 0;
    }
    if (!kt_strcmp(mode, "memory")) {
        /* Zero-filled bss, initialised data on several pages, a pointer
         * table (relocations in the position-independent build). */
        for (size_t i = 0; i < sizeof(big_bss); i += 1024)
            if (big_bss[i]) return 1;
        if (data_words[0] != 0x11111111 || data_words[1500] != 0x22222222 ||
            data_words[2999] != 0x33333333 || data_words[1])
            return 2;
        if (kt_strcmp(table[0], "relocated") || kt_strcmp(table[1], "pointers")) return 3;
        big_bss[sizeof(big_bss) - 1] = 1;
        data_words[1] = 7;
        return big_bss[sizeof(big_bss) - 1] + data_words[1] == 8 ? 0 : 4;
    }
    /* Where the kernel put things, to see that it varies: 7 bits each. */
    if (!kt_strcmp(mode, "where-code")) return (int)(((uintptr_t)main >> 12) & 0x7f);
    if (!kt_strcmp(mode, "where-stack")) return (int)(((uintptr_t)&argc >> 12) & 0x7f);
    if (!kt_strcmp(mode, "spin")) for (;;) {}
    if (!kt_strcmp(mode, "sleep")) {
        struct timespec ts = {number(argv[2]), 0};
        SC(SYS_nanosleep, &ts, 0);
        return 0;
    }
    return 99;
}
