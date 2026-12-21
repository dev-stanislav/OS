#ifndef _UNISTD_H
#define _UNISTD_H

#include <getopt.h>
#include <minios/fs.h>          /* SEEK_*, R_OK... */
#include <sys/types.h>

#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

#define _POSIX_VERSION 200809L
#define _POSIX_THREADS _POSIX_VERSION
#define _POSIX_TIMERS _POSIX_VERSION
#define _POSIX_MONOTONIC_CLOCK _POSIX_VERSION
#define _POSIX_SPAWN _POSIX_VERSION

#define _SC_ARG_MAX 0
#define _SC_CHILD_MAX 1
#define _SC_CLK_TCK 2
#define _SC_NGROUPS_MAX 3
#define _SC_OPEN_MAX 4
#define _SC_PAGESIZE 5
#define _SC_PAGE_SIZE _SC_PAGESIZE
#define _SC_NPROCESSORS_CONF 6
#define _SC_NPROCESSORS_ONLN 7
#define _SC_PHYS_PAGES 8
#define _SC_AVPHYS_PAGES 9
#define _SC_HOST_NAME_MAX 10
#define _SC_LOGIN_NAME_MAX 11
#define _SC_GETPW_R_SIZE_MAX 12
#define _SC_GETGR_R_SIZE_MAX 13
#define _SC_IOV_MAX 14
#define _SC_LINE_MAX 15
#define _SC_SYMLOOP_MAX 16
#define _SC_VERSION 17
#define _SC_TTY_NAME_MAX 18
#define _PC_NAME_MAX 0
#define _PC_PATH_MAX 1
#define _PC_PIPE_BUF 2
#define _PC_LINK_MAX 3
#define _PC_NO_TRUNC 4
#define _PC_VDISABLE 5

__BEGIN_DECLS
extern char **environ;

int access(const char *path, int mode);
unsigned alarm(unsigned seconds);
int chdir(const char *path);
int fchdir(int fd);
int chown(const char *path, uid_t uid, gid_t gid);
int fchown(int fd, uid_t uid, gid_t gid);
int lchown(const char *path, uid_t uid, gid_t gid);
int close(int fd);
int dup(int fd);
int dup2(int fd, int newfd);
int dup3(int fd, int newfd, int flags);
int execl(const char *path, const char *arg0, ...) __attribute__((__sentinel__));
int execle(const char *path, const char *arg0, ...);
int execlp(const char *file, const char *arg0, ...) __attribute__((__sentinel__));
int execv(const char *path, char *const argv[]);
int execve(const char *path, char *const argv[], char *const envp[]);
int execvp(const char *file, char *const argv[]);
int execvpe(const char *file, char *const argv[], char *const envp[]);
__dead void _exit(int status);
pid_t fork(void);
pid_t vfork(void);
int fsync(int fd);
int fdatasync(int fd);
void sync(void);
int ftruncate(int fd, off_t len);
int truncate(const char *path, off_t len);
char *getcwd(char *buf, size_t size);
uid_t getuid(void);
uid_t geteuid(void);
gid_t getgid(void);
gid_t getegid(void);
int setuid(uid_t uid);
int setgid(gid_t gid);
int getgroups(int n, gid_t *groups);
int gethostname(char *buf, size_t size);
int sethostname(const char *name, size_t len);
char *getlogin(void);
int getlogin_r(char *buf, size_t size);
pid_t getpid(void);
pid_t getppid(void);
pid_t gettid(void);
pid_t getpgrp(void);
pid_t getpgid(pid_t pid);
int setpgid(pid_t pid, pid_t pgid);
int setpgrp(void);
pid_t setsid(void);
pid_t getsid(pid_t pid);
pid_t tcgetpgrp(int fd);
int tcsetpgrp(int fd, pid_t pgrp);
int isatty(int fd);
char *ttyname(int fd);
int ttyname_r(int fd, char *buf, size_t size);
int link(const char *from, const char *to);
int symlink(const char *target, const char *path);
ssize_t readlink(const char *__restrict path, char *__restrict buf, size_t size);
int unlink(const char *path);
int rmdir(const char *path);
off_t lseek(int fd, off_t offset, int whence);
int nice(int increment);
int pause(void);
int pipe(int fds[2]);
int pipe2(int fds[2], int flags);
ssize_t read(int fd, void *buf, size_t n);
ssize_t write(int fd, const void *buf, size_t n);
ssize_t pread(int fd, void *buf, size_t n, off_t offset);
ssize_t pwrite(int fd, const void *buf, size_t n, off_t offset);
unsigned sleep(unsigned seconds);
int usleep(useconds_t usec);
long sysconf(int name);
long pathconf(const char *path, int name);
long fpathconf(int fd, int name);
int getpagesize(void);
int daemon(int nochdir, int noclose);
int getentropy(void *buf, size_t len);
char *getpass(const char *prompt);
char *crypt(const char *key, const char *setting);
void swab(const void *__restrict from, void *__restrict to, ssize_t n);
__END_DECLS

#endif
