#include <signal.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>
#include "libc.h"

void __sigreturn_trampoline(void) hidden;

int sigaction(int sig, const struct sigaction *restrict act, struct sigaction *restrict old)
{
    struct sigaction copy;
    if (act) {
        copy = *act;
        copy.sa_restorer = __sigreturn_trampoline;
        act = &copy;
    }
    return SCE(SYS_sigaction, sig, act, old);
}

static sigset_t interrupting;           /* siginterrupt() */
sighandler_t signal(int sig, sighandler_t handler)
{
    struct sigaction act = { .sa_handler = handler, .sa_flags = SA_RESTART }, old;
    if (sig > 0 && sig <= NSIG && (interrupting >> (sig - 1) & 1)) act.sa_flags = 0;
    return sigaction(sig, &act, &old) < 0 ? SIG_ERR : old.sa_handler;
}
int siginterrupt(int sig, int interrupt)
{
    struct sigaction act;
    if (sigaction(sig, 0, &act) < 0) return -1;
    if (interrupt) act.sa_flags &= ~(uint32_t)SA_RESTART, sigaddset(&interrupting, sig);
    else act.sa_flags |= SA_RESTART, sigdelset(&interrupting, sig);
    return sigaction(sig, &act, 0);
}

int raise(int sig) { return SCE(SYS_tkill, __self()->tid, sig); }
int kill(pid_t pid, int sig) { return SCE(SYS_kill, pid, sig); }
int killpg(pid_t pgrp, int sig)
{
    if (pgrp < 0 || pgrp == 1) {
        errno = EINVAL;
        return -1;
    }
    return SCE(SYS_kill, -pgrp, sig);
}

int sigemptyset(sigset_t *set) { return *set = 0; }
int sigfillset(sigset_t *set) { return *set = ~(sigset_t)0, 0; }
static int valid(int sig)
{
    if (sig > 0 && sig <= NSIG) return 1;
    errno = EINVAL;
    return 0;
}
int sigaddset(sigset_t *set, int sig)
{
    if (!valid(sig)) return -1;
    *set |= (sigset_t)1 << (sig - 1);
    return 0;
}
int sigdelset(sigset_t *set, int sig)
{
    if (!valid(sig)) return -1;
    *set &= ~((sigset_t)1 << (sig - 1));
    return 0;
}
int sigismember(const sigset_t *set, int sig)
{
    return valid(sig) ? (int)(*set >> (sig - 1) & 1) : -1;
}
int sigprocmask(int how, const sigset_t *restrict set, sigset_t *restrict old)
{
    return SCE(SYS_sigprocmask, how, set, old);
}
int pthread_sigmask(int how, const sigset_t *restrict set, sigset_t *restrict old)
{
    return (int)-SC(SYS_sigprocmask, how, set, old);
}
int sigsuspend(const sigset_t *mask) { return SCE(SYS_sigsuspend, mask); }
int sigpending(sigset_t *set) { return SCE(SYS_sigpending, set); }
int pause(void)
{
    sigset_t mask;
    sigprocmask(SIG_BLOCK, 0, &mask);
    return sigsuspend(&mask);
}

void __sigjmp_save(sigjmp_buf env, int savemask)
{
    env->__savemask = !!savemask;
    if (savemask) sigprocmask(SIG_BLOCK, 0, &env->__mask);
}
void siglongjmp(sigjmp_buf env, int value)
{
    if (env->__savemask) sigprocmask(SIG_SETMASK, &env->__mask, 0);
    longjmp(env, value);
}

int setitimer(int which, const struct itimerval *restrict value, struct itimerval *restrict old)
{
    return SCE(SYS_setitimer, which, value, old);
}
unsigned alarm(unsigned seconds)
{
    struct itimerval it = { { 0, 0 }, { seconds, 0 } }, old = { { 0, 0 }, { 0, 0 } };
    setitimer(ITIMER_REAL, &it, &old);
    return (unsigned)old.it_value.tv_sec + (old.it_value.tv_usec > 0);
}

static const struct { const char *abbrev, *text; } signals[] = {
    [SIGHUP] = { "HUP", "Hangup" }, [SIGINT] = { "INT", "Interrupt" },
    [SIGQUIT] = { "QUIT", "Quit" }, [SIGILL] = { "ILL", "Illegal instruction" },
    [SIGTRAP] = { "TRAP", "Trace/breakpoint trap" }, [SIGABRT] = { "ABRT", "Aborted" },
    [SIGBUS] = { "BUS", "Bus error" }, [SIGFPE] = { "FPE", "Floating point exception" },
    [SIGKILL] = { "KILL", "Killed" }, [SIGUSR1] = { "USR1", "User defined signal 1" },
    [SIGSEGV] = { "SEGV", "Segmentation fault" }, [SIGUSR2] = { "USR2", "User defined signal 2" },
    [SIGPIPE] = { "PIPE", "Broken pipe" }, [SIGALRM] = { "ALRM", "Alarm clock" },
    [SIGTERM] = { "TERM", "Terminated" }, [SIGCHLD] = { "CHLD", "Child exited" },
    [SIGCONT] = { "CONT", "Continued" }, [SIGSTOP] = { "STOP", "Stopped (signal)" },
    [SIGTSTP] = { "TSTP", "Stopped" }, [SIGTTIN] = { "TTIN", "Stopped (tty input)" },
    [SIGTTOU] = { "TTOU", "Stopped (tty output)" }, [SIGURG] = { "URG", "Urgent I/O condition" },
    [SIGXCPU] = { "XCPU", "CPU time limit exceeded" },
    [SIGXFSZ] = { "XFSZ", "File size limit exceeded" },
    [SIGVTALRM] = { "VTALRM", "Virtual timer expired" },
    [SIGPROF] = { "PROF", "Profiling timer expired" }, [SIGWINCH] = { "WINCH", "Window changed" },
    [SIGIO] = { "IO", "I/O possible" }, [SIGPWR] = { "PWR", "Power failure" },
    [SIGSYS] = { "SYS", "Bad system call" },
};
const char *sigabbrev_np(int sig)
{
    return sig > 0 && sig < (int)countof(signals) ? signals[sig].abbrev : 0;
}
char *strsignal(int sig)
{
    static char unknown[32];
    if (sig > 0 && sig < (int)countof(signals) && signals[sig].text)
        return (char *)signals[sig].text;
    snprintf(unknown, sizeof(unknown), "Unknown signal %d", sig);
    return unknown;
}
void psignal(int sig, const char *prefix)
{
    fprintf(stderr, "%s%s%s\n", prefix && *prefix ? prefix : "",
            prefix && *prefix ? ": " : "", strsignal(sig));
}
