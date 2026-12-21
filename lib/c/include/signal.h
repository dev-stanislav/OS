#ifndef _SIGNAL_H
#define _SIGNAL_H

#include <minios/process.h>
#include <minios/time.h>
#include <sys/types.h>

typedef int sig_atomic_t;
typedef struct siginfo_min siginfo_t;
typedef sighandler_t sig_t;

/* Conventional numbers MiniOS itself never sends. */
#define SIGIOT SIGABRT
#define SIGURG 23
#define SIGXCPU 24
#define SIGXFSZ 25
#define SIGVTALRM 26
#define SIGPROF 27
#define SIGIO 29
#define SIGPOLL SIGIO
#define SIGPWR 30
#define SIGSYS 31
#define _NSIG (NSIG + 1)

__BEGIN_DECLS
sighandler_t signal(int sig, sighandler_t handler);     /* BSD semantics */
int sigaction(int sig, const struct sigaction *__restrict act,
              struct sigaction *__restrict old);
int raise(int sig);
int kill(pid_t pid, int sig);
int killpg(pid_t pgrp, int sig);
int sigemptyset(sigset_t *set);
int sigfillset(sigset_t *set);
int sigaddset(sigset_t *set, int sig);
int sigdelset(sigset_t *set, int sig);
int sigismember(const sigset_t *set, int sig);
int sigprocmask(int how, const sigset_t *__restrict set, sigset_t *__restrict old);
int sigsuspend(const sigset_t *mask);
int sigpending(sigset_t *set);
int siginterrupt(int sig, int interrupt);
int pthread_kill(pthread_t thread, int sig);
int pthread_sigmask(int how, const sigset_t *__restrict set, sigset_t *__restrict old);
void psignal(int sig, const char *prefix);
char *strsignal(int sig);
const char *sigabbrev_np(int sig);              /* "TERM", NULL if unknown */
__END_DECLS

#endif
