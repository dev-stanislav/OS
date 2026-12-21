/* Descriptors: reading, writing, positioning, control. */
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/uio.h>
#include <unistd.h>
#include "libc.h"

int open(const char *path, int flags, ...)
{
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    return SCE(SYS_open, path, flags, mode);
}
int __open_cloexec(const char *path, int flags) { return SCE(SYS_open, path, flags | O_CLOEXEC); }
int creat(const char *path, mode_t mode)
{
    return SCE(SYS_open, path, O_WRONLY | O_CREAT | O_TRUNC, mode);
}
int close(int fd)
{
    long r = SC(SYS_close, fd);
    return r == -EINTR ? 0 : __ret(r);  /* the descriptor is gone either way */
}
ssize_t read(int fd, void *buf, size_t n) { return SCE(SYS_read, fd, buf, n); }
ssize_t write(int fd, const void *buf, size_t n) { return SCE(SYS_write, fd, buf, n); }
ssize_t pread(int fd, void *buf, size_t n, off_t off)
{
    return SCE(SYS_pread, fd, buf, n, LOHI(off));
}
ssize_t pwrite(int fd, const void *buf, size_t n, off_t off)
{
    return SCE(SYS_pwrite, fd, buf, n, LOHI(off));
}
ssize_t readv(int fd, const struct iovec *iov, int n) { return SCE(SYS_readv, fd, iov, n); }
ssize_t writev(int fd, const struct iovec *iov, int n) { return SCE(SYS_writev, fd, iov, n); }
off_t lseek(int fd, off_t off, int whence)
{
    int64_t result = -1;
    return SCE(SYS_lseek, fd, LOHI(off), whence, &result) < 0 ? -1 : result;
}
int fsync(int fd) { return SCE(SYS_fsync, fd); }
int fdatasync(int fd) { return SCE(SYS_fsync, fd); }
void sync(void) { SC(SYS_sync); }
int ftruncate(int fd, off_t len) { return SCE(SYS_ftruncate, fd, LOHI(len)); }
int flock(int fd, int op) { return SCE(SYS_flock, fd, op); }

int posix_fallocate(int fd, off_t offset, off_t len)
{
    struct stat st;
    if (offset < 0 || len <= 0) return EINVAL;
    if (offset > INT64_MAX - len) return EFBIG;
    long r = SC(SYS_fstat, fd, &st);
    if (is_error(r)) return (int)-r;
    if (st.st_size >= offset + len) return 0;
    return (int)-SC(SYS_ftruncate, fd, LOHI(offset + len));
}

int dup(int fd) { return SCE(SYS_dup, fd); }
int dup2(int fd, int newfd)
{
    if (fd == newfd) return SCE(SYS_fcntl, fd, F_GETFD) < 0 ? -1 : fd;
    return SCE(SYS_dup3, fd, newfd, 0);
}
int dup3(int fd, int newfd, int flags)
{
    if (fd == newfd) {
        errno = EINVAL;
        return -1;
    }
    return SCE(SYS_dup3, fd, newfd, flags);
}
int pipe2(int fds[2], int flags) { return SCE(SYS_pipe2, fds, flags); }
int pipe(int fds[2]) { return SCE(SYS_pipe2, fds, 0); }

int fcntl(int fd, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    long arg = va_arg(ap, long);
    va_end(ap);
    return SCE(SYS_fcntl, fd, cmd, arg);
}
int ioctl(int fd, unsigned long request, ...)
{
    va_list ap;
    va_start(ap, request);
    long arg = va_arg(ap, long);
    va_end(ap);
    return SCE(SYS_ioctl, fd, request, arg);
}

int poll(struct pollfd *fds, nfds_t n, int ms)
{
    struct timespec ts = { ms / 1000, ms % 1000 * 1000000 };
    return SCE(SYS_poll, fds, n, ms < 0 ? 0 : &ts);
}
int ppoll(struct pollfd *fds, nfds_t n, const struct timespec *timeout, const sigset_t *mask)
{
    sigset_t old;
    if (mask && sigprocmask(SIG_SETMASK, mask, &old) < 0) return -1;
    long r = SC(SYS_poll, fds, n, timeout);
    if (mask) sigprocmask(SIG_SETMASK, &old, 0);
    return __ret(r);
}

int pselect(int n, fd_set *restrict r, fd_set *restrict w, fd_set *restrict e,
            const struct timespec *restrict timeout, const sigset_t *restrict mask)
{
    struct pollfd fds[FD_SETSIZE];
    unsigned count = 0;
    if (n < 0 || n > FD_SETSIZE) {
        errno = EINVAL;
        return -1;
    }
    for (int fd = 0; fd < n; fd++) {
        short want = 0;
        if (r && FD_ISSET(fd, r)) want |= POLLIN;
        if (w && FD_ISSET(fd, w)) want |= POLLOUT;
        if (e && FD_ISSET(fd, e)) want |= POLLPRI;
        if (want) fds[count++] = (struct pollfd){ fd, want, 0 };
    }
    int ready = ppoll(fds, count, timeout, mask), bits = 0;
    if (ready < 0) return -1;
    for (unsigned i = 0; i < count; i++)
        if (fds[i].revents & POLLNVAL) {
            errno = EBADF;
            return -1;
        }
    if (r) FD_ZERO(r);
    if (w) FD_ZERO(w);
    if (e) FD_ZERO(e);
    for (unsigned i = 0; i < count; i++) {
        short got = fds[i].revents, want = fds[i].events;
        int fd = fds[i].fd;
        if ((want & POLLIN) && (got & (POLLIN | POLLHUP | POLLERR))) FD_SET(fd, r), bits++;
        if ((want & POLLOUT) && (got & (POLLOUT | POLLERR | POLLHUP))) FD_SET(fd, w), bits++;
        if ((want & POLLPRI) && (got & POLLPRI)) FD_SET(fd, e), bits++;
    }
    return bits;
}
int select(int n, fd_set *restrict r, fd_set *restrict w, fd_set *restrict e,
           struct timeval *restrict tv)
{
    struct timespec ts;
    if (tv) ts = (struct timespec){ tv->tv_sec + tv->tv_usec / 1000000, tv->tv_usec % 1000000 * 1000 };
    return pselect(n, r, w, e, tv ? &ts : 0, 0);
}

/* Whole small configuration files; NUL-terminated.  free() the result. */
char *__read_small_file(const char *path, size_t max, size_t *len)
{
    int fd = __open_cloexec(path, O_RDONLY);
    if (fd < 0) return 0;
    size_t used = 0, cap = 1024;
    char *buf = malloc(cap + 1);
    while (buf) {
        ssize_t n = SC(SYS_read, fd, buf + used, cap - used);
        if (n == -EINTR) continue;
        if (n <= 0) break;
        used += (size_t)n;
        if (used < cap) continue;
        if (cap >= max) break;
        char *bigger = realloc(buf, 2 * cap + 1);
        if (!bigger) {
            free(buf);
            buf = 0;
            break;
        }
        buf = bigger;
        cap *= 2;
    }
    close(fd);
    if (buf) buf[used] = 0;
    if (len) *len = used;
    return buf;
}
