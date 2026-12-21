/* Processes, credentials, limits. */
#include <fcntl.h>
#include <limits.h>
#include <minios/sysinfo.h>
#include <pwd.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/times.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include "libc.h"

long syscall(long number, ...)
{
    long a[6];
    va_list ap;
    va_start(ap, number);
    for (int i = 0; i < 6; i++) a[i] = va_arg(ap, long);
    va_end(ap);
    return __ret(__syscall(number, a[0], a[1], a[2], a[3], a[4], a[5]));
}

pid_t getpid(void) { return SC(SYS_getpid); }
pid_t getppid(void) { return SC(SYS_getppid); }
pid_t gettid(void) { return __self()->tid; }
uid_t getuid(void) { return SC(SYS_getuid); }
uid_t geteuid(void) { return SC(SYS_geteuid); }
gid_t getgid(void) { return SC(SYS_getgid); }
gid_t getegid(void) { return SC(SYS_getegid); }
int setuid(uid_t uid) { return SCE(SYS_setuid, uid); }
int setgid(gid_t gid) { return SCE(SYS_setgid, gid); }
int getgroups(int n, gid_t *groups) { return SCE(SYS_getgroups, n, groups); }
int setgroups(size_t n, const gid_t *groups) { return SCE(SYS_setgroups, n, groups); }
int setpgid(pid_t pid, pid_t pgid) { return SCE(SYS_setpgid, pid, pgid); }
pid_t getpgid(pid_t pid) { return SCE(SYS_getpgid, pid); }
pid_t getpgrp(void) { return SC(SYS_getpgid, 0); }
int setpgrp(void) { return setpgid(0, 0); }
pid_t setsid(void) { return SCE(SYS_setsid); }
pid_t getsid(pid_t pid) { return SCE(SYS_getsid, pid); }
pid_t tcgetpgrp(int fd)
{
    int pgrp;
    return ioctl(fd, TIOCGPGRP, &pgrp) < 0 ? -1 : pgrp;
}
int tcsetpgrp(int fd, pid_t pgrp) { return ioctl(fd, TIOCSPGRP, &pgrp); }
int sched_yield(void) { return SCE(SYS_sched_yield); }

pid_t fork(void)
{
    __atfork_run(0);
    __stdio_fork(0);
    __malloc_fork(0);
    long r = SC(SYS_fork);
    if (!r) {
        /* Only this thread exists in the child. */
        __self()->tid = (int)SC(SYS_gettid);
        __libc.nthreads = 1;
        __libc.generation++;
    }
    __malloc_fork(r ? 1 : 2);
    __stdio_fork(r ? 1 : 2);
    __atfork_run(r ? 1 : 2);
    return __ret(r);
}
pid_t vfork(void) { return fork(); }

pid_t wait4(pid_t pid, int *status, int options, struct rusage *usage)
{
    return SCE(SYS_waitpid, pid, status, options, usage);
}
pid_t wait3(int *status, int options, struct rusage *usage) { return wait4(-1, status, options, usage); }
pid_t waitpid(pid_t pid, int *status, int options) { return wait4(pid, status, options, 0); }
pid_t wait(int *status) { return wait4(-1, status, 0, 0); }

int getrusage(int who, struct rusage *usage) { return SCE(SYS_getrusage, who, usage); }
int getpriority(int which, id_t who)
{
    long r = SCE(SYS_getpriority, which, who);
    return r < 0 ? -1 : 20 - (int)r;    /* the kernel returns 20 - nice */
}
int setpriority(int which, id_t who, int nice) { return SCE(SYS_setpriority, which, who, nice); }
int nice(int increment)
{
    errno = 0;
    int now = getpriority(PRIO_PROCESS, 0);
    if (now == -1 && errno) return -1;
    now += increment;
    if (now < PRIO_MIN) now = PRIO_MIN;
    if (now > PRIO_MAX) now = PRIO_MAX;
    return setpriority(PRIO_PROCESS, 0, now) < 0 ? -1 : now;
}
int getrlimit(int resource, struct rlimit *limit)
{
    rlim_t v = RLIM_INFINITY;
    if (resource == RLIMIT_NOFILE) v = OPEN_MAX;
    else if (resource == RLIMIT_CORE) v = 0;
    else if (resource != RLIMIT_STACK) {
        errno = EINVAL;
        return -1;
    }
    limit->rlim_cur = limit->rlim_max = v;
    return 0;
}
clock_t times(struct tms *buf)
{
    struct rusage own, children;
    struct timespec now;
    if (getrusage(RUSAGE_SELF, &own) < 0 || getrusage(RUSAGE_CHILDREN, &children) < 0) return -1;
#define TICKS(tv) ((tv).tv_sec * 100 + (tv).tv_usec / 10000)
    *buf = (struct tms){ TICKS(own.ru_utime), TICKS(own.ru_stime), TICKS(children.ru_utime),
                         TICKS(children.ru_stime) };
    SC(SYS_clock_gettime, CLOCK_MONOTONIC, &now);
    return now.tv_sec * 100 + now.tv_nsec / 10000000;
}

int uname(struct utsname *buf) { return SCE(SYS_uname, buf); }
int gethostname(char *buf, size_t size)
{
    struct utsname u;
    if (uname(&u) < 0) return -1;
    if (strlcpy(buf, u.nodename, size) < size) return 0;
    errno = ENAMETOOLONG;
    return -1;
}
int sethostname(const char *name, size_t len) { return SCE(SYS_sethostname, name, len); }

int getpagesize(void) { return PAGE; }
long sysconf(int name)
{
    struct si_memory mem;
    struct si_system sys;
    switch (name) {
    case _SC_ARG_MAX: return ARG_MAX;
    case _SC_CLK_TCK: return 100;
    case _SC_NGROUPS_MAX: return NGROUPS_MAX;
    case _SC_OPEN_MAX: return OPEN_MAX;
    case _SC_PAGESIZE: return PAGE;
    case _SC_NPROCESSORS_CONF:
    case _SC_NPROCESSORS_ONLN:
        return SC(SYS_sysinfo, SYSINFO_SYSTEM, &sys, sizeof(sys), 0) >= (long)sizeof(sys) &&
               sys.ncpu ? (long)sys.ncpu : 1;
    case _SC_PHYS_PAGES:
    case _SC_AVPHYS_PAGES:
        if (SCE(SYS_sysinfo, SYSINFO_MEMORY, &mem, sizeof(mem), 0) < 0) return -1;
        return (long)((name == _SC_PHYS_PAGES ? mem.total : mem.free) / PAGE);
    case _SC_HOST_NAME_MAX: return HOST_NAME_MAX;
    case _SC_LOGIN_NAME_MAX: return LOGIN_NAME_MAX;
    case _SC_TTY_NAME_MAX: return TTY_NAME_MAX;
    case _SC_GETPW_R_SIZE_MAX:
    case _SC_GETGR_R_SIZE_MAX: return 1024;
    case _SC_IOV_MAX: return IOV_MAX;
    case _SC_LINE_MAX: return LINE_MAX;
    case _SC_SYMLOOP_MAX: return SYMLOOP_MAX;
    case _SC_VERSION: return _POSIX_VERSION;
    case _SC_CHILD_MAX: return -1;      /* no fixed limit */
    }
    errno = EINVAL;
    return -1;
}
long pathconf(const char *path, int name)
{
    (void)path;
    switch (name) {
    case _PC_NAME_MAX: return NAME_MAX;
    case _PC_PATH_MAX: return PATH_MAX;
    case _PC_PIPE_BUF: return PIPE_BUF;
    case _PC_LINK_MAX: return 32000;
    case _PC_NO_TRUNC: return 1;
    case _PC_VDISABLE: return _POSIX_VDISABLE;
    }
    errno = EINVAL;
    return -1;
}
long fpathconf(int fd, int name)
{
    (void)fd;
    return pathconf("", name);
}

int daemon(int nochdir, int noclose)
{
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid) _exit(0);
    if (setsid() < 0) return -1;
    if (!nochdir) chdir("/");
    int fd = noclose ? -1 : open("/dev/null", O_RDWR);
    if (fd >= 0) {
        for (int i = 0; i < 3; i++) dup2(fd, i);
        if (fd > 2) close(fd);
    }
    return 0;
}

int getlogin_r(char *buf, size_t size)
{
    struct passwd pw, *found;
    char tmp[1024];
    int r = getpwuid_r(getuid(), &pw, tmp, sizeof(tmp), &found);
    if (r) return r;
    if (!found) return ENOENT;
    return strlcpy(buf, pw.pw_name, size) < size ? 0 : ERANGE;
}
char *getlogin(void)
{
    static char name[LOGIN_NAME_MAX];
    int r = getlogin_r(name, sizeof(name));
    if (!r) return name;
    errno = r;
    return 0;
}
