/* Process, thread, memory-mapping and signal definitions. */
#ifndef _MINIOS_PROCESS_H
#define _MINIOS_PROCESS_H

#include <stddef.h>
#include <stdint.h>

/* spawn(2): create a child running `path` without copying the parent.
 * fdmap == NULL inherits every descriptor that is not close-on-exec;
 * otherwise the child gets exactly the listed descriptors. */
struct spawn_fdmap {
    int32_t parent_fd;
    int32_t child_fd;
};
struct spawn_args {
    const char *path;
    char *const *argv;
    char *const *envp;
    const char *cwd;                    /* NULL: inherit */
    const struct spawn_fdmap *fdmap;
    uint32_t nfdmap;
    uint32_t flags;                     /* SPAWN_* */
    int32_t pgid;                       /* SPAWN_SETPGID; 0 = new group */
    int32_t nice;                       /* SPAWN_SETNICE */
    uint32_t uid, gid;                  /* SPAWN_SETCRED (privileged) */
};
#define SPAWN_SETPGID 0x01
#define SPAWN_SETSID 0x02
#define SPAWN_SETCTTY 0x04              /* child fd 0 becomes the ctty */
#define SPAWN_SETCRED 0x08
#define SPAWN_SETNICE 0x10
#define SPAWN_DEFSIGNALS 0x20           /* reset ignored signals */

/* waitpid(2) */
#define WNOHANG 1
#define WUNTRACED 2
#define WCONTINUED 8
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WTERMSIG(s) ((s) & 0x7f)
#define WSTOPSIG(s) WEXITSTATUS(s)
#define WIFEXITED(s) (WTERMSIG(s) == 0)
#define WIFSIGNALED(s) (((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#define WIFSTOPPED(s) (((s) & 0xff) == 0x7f)
#define WIFCONTINUED(s) ((s) == 0xffff)

/* thread_create(2): starts at entry(arg) on the given stack. */
struct thread_args {
    void (*entry)(void *);
    void *arg;
    void *stack;                        /* lowest address */
    size_t stack_size;
    uintptr_t tls;                      /* initial TLS base, 0 = none */
    int *tid_ptr;                       /* set to the tid at start, cleared
                                         * and futex-woken at thread exit */
};

/* futex(2) */
#define FUTEX_WAIT 0
#define FUTEX_WAKE 1

/* setpriority(2) */
#define PRIO_PROCESS 0
#define PRIO_MIN (-20)
#define PRIO_MAX 19

/* mmap(2) */
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_SHARED 0x01
#define MAP_PRIVATE 0x02
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON MAP_ANONYMOUS
#define MAP_STACK 0x20000
#define MAP_FAILED ((void *)-1)
#define MS_ASYNC 1
#define MS_SYNC 4

/* signals */
typedef uint64_t sigset_t;              /* bit (sig - 1) */
#define NSIG 64
#define SIGHUP 1
#define SIGINT 2
#define SIGQUIT 3
#define SIGILL 4
#define SIGTRAP 5
#define SIGABRT 6
#define SIGBUS 7
#define SIGFPE 8
#define SIGKILL 9
#define SIGUSR1 10
#define SIGSEGV 11
#define SIGUSR2 12
#define SIGPIPE 13
#define SIGALRM 14
#define SIGTERM 15
#define SIGCHLD 17
#define SIGCONT 18
#define SIGSTOP 19
#define SIGTSTP 20
#define SIGTTIN 21
#define SIGTTOU 22
#define SIGWINCH 28

typedef void (*sighandler_t)(int);
#define SIG_DFL ((sighandler_t)0)
#define SIG_IGN ((sighandler_t)1)
#define SIG_ERR ((sighandler_t)-1)

struct siginfo_min {                    /* second handler arg w/ SA_SIGINFO */
    int32_t si_signo;
    int32_t si_code;
    int32_t si_pid;
    uint32_t si_uid;
    uintptr_t si_addr;
};
struct sigaction {
    union {
        sighandler_t sa_handler;
        void (*sa_sigaction)(int, struct siginfo_min *, void *);
    };
    uint32_t sa_flags;
    sigset_t sa_mask;
    void (*sa_restorer)(void);          /* set by libc: calls sigreturn */
};
#define SA_SIGINFO 0x0004
#define SA_RESTART 0x10000000
#define SA_NODEFER 0x40000000
#define SA_RESETHAND 0x80000000u
#define SIG_BLOCK 0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2

#endif
