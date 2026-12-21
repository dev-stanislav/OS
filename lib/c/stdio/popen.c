/* popen(), tmpfile(). */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "stdio_impl.h"

FILE *popen(const char *command, const char *mode)
{
    int read_side = mode[0] == 'r', ends[2];
    if ((mode[0] != 'r' && mode[0] != 'w') || (mode[1] && mode[1] != 'e')) {
        errno = EINVAL;
        return 0;
    }
    if (pipe2(ends, O_CLOEXEC) < 0) return 0;
    int mine = ends[!read_side], theirs = ends[read_side];
    FILE *f = fdopen(mine, read_side ? "r" : "w");
    if (!f) {
        close(mine);
        close(theirs);
        return 0;
    }
    int std[3] = { read_side ? 0 : theirs, read_side ? theirs : 1, 2 };
    fflush(0);
    pid_t pid = __spawn_shell(command, std);
    int saved = errno;
    close(theirs);
    if (pid < 0) {
        fclose(f);
        errno = saved;
        return 0;
    }
    if (mode[1] != 'e') fcntl(mine, F_SETFD, 0);
    f->pid = pid;
    return f;
}

int pclose(FILE *f)
{
    pid_t pid = f->pid;
    int status;
    if (!pid) {
        errno = ECHILD;
        return -1;
    }
    fclose(f);
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return -1;
    return status;
}

FILE *tmpfile(void)
{
    char path[] = P_tmpdir "/tmpf.XXXXXX";
    int fd = mkostemps(path, 0, O_CLOEXEC);
    if (fd < 0) return 0;
    unlink(path);
    FILE *f = fdopen(fd, "w+");
    if (!f) close(fd);
    return f;
}
