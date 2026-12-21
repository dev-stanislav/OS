/* The exec family and system(). */
#include <fcntl.h>
#include <limits.h>
#include <paths.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "libc.h"
#include "exec.h"

int execve(const char *path, char *const argv[], char *const envp[])
{
    return SCE(SYS_execve, path, argv, envp);
}
int execv(const char *path, char *const argv[]) { return execve(path, argv, environ); }

/* A script without a format the kernel knows runs in the shell. */
char **__script_argv(const char *path, char *const argv[])
{
    size_t n = 0;
    while (argv[n]) n++;
    char **sh = malloc((n + 3) * sizeof(*sh));
    if (!sh) return 0;
    size_t k = 0;
    sh[k++] = (char *)"sh";
    sh[k++] = (char *)path;
    for (size_t i = 1; i < n; i++) sh[k++] = argv[i];
    sh[k] = 0;
    return sh;
}

int __search_path(const char *file, int (*attempt)(const char *path, void *ctx), void *ctx)
{
    char path[PATH_MAX];
    int denied = 0;
    if (!*file) return ENOENT;
    if (strchr(file, '/')) return attempt(file, ctx);
    size_t len = strlen(file);
    if (len > NAME_MAX) return ENAMETOOLONG;
    const char *dirs = getenv("PATH");
    if (!dirs) dirs = _PATH_DEFPATH;
    for (;; dirs++) {
        size_t n = strcspn(dirs, ":");
        if (n + len + 2 <= sizeof(path)) {
            memcpy(path, dirs, n);
            if (n) path[n] = '/';
            memcpy(path + n + !!n, file, len + 1);
            int r = attempt(path, ctx);
            if (r == EACCES) denied = 1;
            else if (r != ENOENT && r != ENOTDIR) return r;
        }
        dirs += n;
        if (!*dirs) return denied ? EACCES : ENOENT;
    }
}

struct exec_ctx { char *const *argv, *const *envp; };
static int try_exec(const char *path, void *p)
{
    struct exec_ctx *c = p;
    execve(path, c->argv, c->envp);
    int r = errno;
    if (r != ENOEXEC) {
        struct stat st;                 /* a directory is not a denied program */
        return r == EACCES && !stat(path, &st) && S_ISDIR(st.st_mode) ? ENOENT : r;
    }
    char **sh = __script_argv(path, c->argv);
    if (!sh) return ENOMEM;
    execve(_PATH_BSHELL, sh, c->envp);
    r = errno;
    free(sh);
    return r;
}

int execvpe(const char *file, char *const argv[], char *const envp[])
{
    struct exec_ctx c = { argv, envp };
    errno = __search_path(file, try_exec, &c);
    return -1;
}
int execvp(const char *file, char *const argv[]) { return execvpe(file, argv, environ); }

static size_t count_args(va_list ap)
{
    size_t n = 1;
    while (va_arg(ap, char *)) n++;
    return n;
}
#define COLLECT(argv)                                                          \
    va_list ap;                                                                \
    va_start(ap, arg0);                                                        \
    size_t n = arg0 ? count_args(ap) : 0;                                      \
    va_end(ap);                                                                \
    char *argv[n + 1];                                                         \
    va_start(ap, arg0);                                                        \
    argv[0] = (char *)arg0;                                                    \
    for (size_t i = 1; i <= n; i++) argv[i] = va_arg(ap, char *)

int execl(const char *path, const char *arg0, ...)
{
    COLLECT(argv);
    va_end(ap);
    return execve(path, argv, environ);
}
int execlp(const char *file, const char *arg0, ...)
{
    COLLECT(argv);
    va_end(ap);
    return execvpe(file, argv, environ);
}
int execle(const char *path, const char *arg0, ...)
{
    COLLECT(argv);
    char *const *envp = va_arg(ap, char *const *);
    va_end(ap);
    return execve(path, argv, envp);
}

/* Child with exactly the descriptors fds[0..2] and default signals. */
int __spawn_shell(const char *command, const int fds[3])
{
    const char *argv[] = { "sh", "-c", command, 0 };
    struct spawn_fdmap map[3];
    uint32_t n = 0;
    for (int i = 0; i < 3; i++)
        if (fcntl(fds[i], F_GETFD) >= 0) map[n++] = (struct spawn_fdmap){ fds[i], i };
    struct spawn_args args = {
        .path = _PATH_BSHELL, .argv = (char *const *)argv, .envp = environ,
        .fdmap = map, .nfdmap = n, .flags = SPAWN_DEFSIGNALS,
    };
    return SCE(SYS_spawn, &args);
}

int system(const char *command)
{
    if (!command) return access(_PATH_BSHELL, X_OK) == 0;
    static const int std[3] = { 0, 1, 2 };
    struct sigaction ignore = { .sa_handler = SIG_IGN }, old_int, old_quit;
    sigset_t chld = (sigset_t)1 << (SIGCHLD - 1), old;
    int status = -1;
    pid_t pid = __spawn_shell(command, std);
    if (pid < 0) return errno == ENOENT ? 127 << 8 : -1;
    /* The terminal sends ^C to both: only the command should react. */
    sigaction(SIGINT, &ignore, &old_int);
    sigaction(SIGQUIT, &ignore, &old_quit);
    sigprocmask(SIG_BLOCK, &chld, &old);
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) {
            status = -1;
            break;
        }
    sigaction(SIGINT, &old_int, 0);
    sigaction(SIGQUIT, &old_quit, 0);
    sigprocmask(SIG_SETMASK, &old, 0);
    return status;
}
