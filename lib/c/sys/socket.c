#include <sys/socket.h>
#include "libc.h"

int socket(int domain, int type, int protocol) { return SCE(SYS_socket, domain, type, protocol); }
int socketpair(int d, int t, int p, int fds[2]) { return SCE(SYS_socketpair, d, t, p, fds); }
int bind(int fd, const struct sockaddr *a, socklen_t n) { return SCE(SYS_bind, fd, a, n); }
int listen(int fd, int backlog) { return SCE(SYS_listen, fd, backlog); }
int accept4(int fd, struct sockaddr *restrict a, socklen_t *restrict n, int flags)
{
    return SCE(SYS_accept4, fd, a, n, flags);
}
int accept(int fd, struct sockaddr *restrict a, socklen_t *restrict n)
{
    return SCE(SYS_accept4, fd, a, n, 0);
}
int connect(int fd, const struct sockaddr *a, socklen_t n) { return SCE(SYS_connect, fd, a, n); }
int shutdown(int fd, int how) { return SCE(SYS_shutdown, fd, how); }
ssize_t sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *a, socklen_t n)
{
    return SCE(SYS_sendto, fd, buf, len, flags, a, n);
}
ssize_t send(int fd, const void *buf, size_t len, int flags)
{
    return SCE(SYS_sendto, fd, buf, len, flags, 0, 0);
}
ssize_t recvfrom(int fd, void *restrict buf, size_t len, int flags, struct sockaddr *restrict a,
                 socklen_t *restrict n)
{
    return SCE(SYS_recvfrom, fd, buf, len, flags, a, n);
}
ssize_t recv(int fd, void *buf, size_t len, int flags)
{
    return SCE(SYS_recvfrom, fd, buf, len, flags, 0, 0);
}
ssize_t sendmsg(int fd, const struct msghdr *m, int flags) { return SCE(SYS_sendmsg, fd, m, flags); }
ssize_t recvmsg(int fd, struct msghdr *m, int flags) { return SCE(SYS_recvmsg, fd, m, flags); }
int getsockname(int fd, struct sockaddr *restrict a, socklen_t *restrict n)
{
    return SCE(SYS_getsockname, fd, a, n);
}
int getpeername(int fd, struct sockaddr *restrict a, socklen_t *restrict n)
{
    return SCE(SYS_getpeername, fd, a, n);
}
int setsockopt(int fd, int level, int name, const void *value, socklen_t len)
{
    return SCE(SYS_setsockopt, fd, level, name, value, len);
}
int getsockopt(int fd, int level, int name, void *restrict value, socklen_t *restrict len)
{
    return SCE(SYS_getsockopt, fd, level, name, value, len);
}
