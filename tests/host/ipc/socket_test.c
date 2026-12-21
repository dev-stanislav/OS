/* AF_UNIX sockets through the system calls. */
#include "../vfs/shim_vfs.h"
#include "../../../kernel/fs/internal.h"

#include <kernel/string.h>
#include <minios/socket.h>
#include <minios/sysinfo.h>
#include <minios/tty.h>

static u32 fds(void) { return files_count(current_proc->files); }
static void close_all(void)
{
    for (int i = 0; i < 300; i++) SYS(close, i);
}
/* "@name" stands for an abstract name. */
static struct sockaddr_un addr;
static socklen_t name(const char *text)
{
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    size_t n = strlen(text);
    memcpy(addr.sun_path, text, n);
    if (text[0] == '@') addr.sun_path[0] = 0;
    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + n + (text[0] != '@'));
}
static int unix_socket(int type) { return (int)SYS(socket, AF_UNIX, type, 0); }
static int server(int type, const char *text, int backlog)
{
    int fd = unix_socket(type);
    socklen_t len = name(text);
    int err = (int)SYS(bind, fd, &addr, len);
    if (!err && type != SOCK_DGRAM) err = (int)SYS(listen, fd, backlog);
    return err ? err : fd;
}
static int client(int type, const char *text, int flags)
{
    int fd = unix_socket(type | flags);
    socklen_t len = name(text);
    int err = (int)SYS(connect, fd, &addr, len);
    if (err) SYS(close, fd);
    return err ? err : fd;
}
static u32 poll_fd(int fd)
{
    struct timespec zero = {0, 0};
    struct pollfd p = {fd, POLLIN | POLLOUT, 0};
    return SYS(poll, &p, 1, &zero) < 0 ? ~0u : (u32)p.revents;
}
/* One message with descriptors; `iov` bytes of text. */
static char control[CMSG_SPACE(sizeof(int) * 20)] __aligned(8);
static ssize_t send_fds(int fd, const char *text, const int *list, unsigned n, u32 flags)
{
    struct iovec iov = {(void *)text, strlen(text)};
    struct msghdr m = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = control,
                       .msg_controllen = CMSG_SPACE(n * sizeof(int))};
    struct cmsghdr *c = (struct cmsghdr *)control;
    *c = (struct cmsghdr){CMSG_LEN(n * sizeof(int)), SOL_SOCKET, SCM_RIGHTS};
    memcpy(CMSG_DATA(c), list, n * sizeof(int));
    return SYS(sendmsg, fd, &m, flags);
}
static struct msghdr got;
static ssize_t recv_fds(int fd, char *text, size_t size, int *list, unsigned n, u32 flags)
{
    struct iovec iov = {text, size};
    got = (struct msghdr){.msg_iov = &iov, .msg_iovlen = 1, .msg_control = control,
                          .msg_controllen = CMSG_LEN(n * sizeof(int))};
    ssize_t r = SYS(recvmsg, fd, &got, flags);
    struct cmsghdr *c = CMSG_FIRSTHDR(&got);
    for (unsigned i = 0; i < n; i++) list[i] = -1;
    if (r >= 0 && c) memcpy(list, CMSG_DATA(c), c->cmsg_len - CMSG_LEN(0));
    return r;
}

KTEST(unix_errors)
{
    int fd, sv[2];
    char c[4];
    KEXPECT_EQ(SYS(socket, 99, SOCK_STREAM, 0), -EAFNOSUPPORT);
    KEXPECT_EQ(SYS(socket, AF_UNIX, SOCK_RAW, 0), -EPROTONOSUPPORT);
    KEXPECT_EQ(SYS(socket, AF_UNIX, SOCK_STREAM, 5), -EPROTONOSUPPORT);
    KEXPECT_EQ(SYS(socketpair, AF_UNIX, SOCK_STREAM, 0, 8), -EFAULT);
    KEXPECT_EQ(fds(), 0);
    fd = unix_socket(SOCK_STREAM);
    KEXPECT_EQ(SYS(bind, fd, &addr, 1), -EINVAL);
    KEXPECT_EQ(SYS(bind, fd, &addr, 200), -EINVAL);
    KEXPECT_EQ(SYS(bind, fd, 8, 20), -EFAULT);
    KEXPECT_EQ(SYS(listen, fd, 5), -EINVAL);            /* no name */
    KEXPECT_EQ(SYS(accept4, fd, NULL, NULL, 0), -EINVAL);
    KEXPECT_EQ(SYS(sendto, fd, "x", 1, 0, NULL, 0), -ENOTCONN);
    KEXPECT_EQ(SYS(read, fd, c, 1), -ENOTCONN);
    KEXPECT_EQ(SYS(shutdown, fd, SHUT_WR), -ENOTCONN);
    KEXPECT_EQ(SYS(shutdown, fd, 3), -EINVAL);
    KEXPECT_EQ(SYS(getpeername, fd, &addr, sv), -ENOTCONN);
    KEXPECT_EQ(client(SOCK_STREAM, "/no-such", 0), -ENOENT);
    KEXPECT_EQ(client(SOCK_STREAM, "/", 0), -ECONNREFUSED);
    KEXPECT_EQ(client(SOCK_STREAM, "@none", 0), -ECONNREFUSED);
    int file = (int)SYS(open, "/plain", O_RDWR | O_CREAT, 0644);
    KEXPECT_EQ(SYS(listen, file, 1), -ENOTSOCK);
    KEXPECT_EQ(SYS(listen, 99, 1), -EBADF);
    KEXPECT_EQ(client(SOCK_STREAM, "/plain", 0), -ECONNREFUSED);
    KEXPECT_EQ(SYS(lseek, fd, 0, 0, SEEK_CUR, NULL), -ESPIPE);
    KEXPECT_EQ(vfs_unlink("/plain"), 0);
    close_all();
}

KTEST(unix_stream_connection)
{
    char buf[64];
    struct sockaddr_un from;
    struct ucred cred;
    socklen_t len = sizeof(from);
    current_proc->cred.euid = 0;
    KEXPECT_EQ(vfs_mkdir("/run", 0755), 0);
    int l = server(SOCK_STREAM, "/run/sock", 2);
    KEXPECT_EQ(l, 0);
    KEXPECT_EQ(server(SOCK_STREAM, "/run/sock", 2), -EADDRINUSE);
    KEXPECT_EQ(SYS(close, 1), 0);
    KEXPECT_EQ(client(SOCK_SEQPACKET, "/run/sock", 0), -EPROTOTYPE);
    KEXPECT_EQ(poll_fd(l), 0);
    int c = client(SOCK_STREAM, "/run/sock", 0);
    KEXPECT_EQ(c, 1);
    KEXPECT_EQ(poll_fd(l), POLLIN);
    KEXPECT_EQ(SYS(connect, c, &addr, name("/run/sock")), -EISCONN);
    KEXPECT_EQ(SYS(write, c, "early", 5), 5);   /* before accept */
    int s = (int)SYS(accept4, l, &from, &len, SOCK_CLOEXEC | SOCK_NONBLOCK);
    KEXPECT_EQ(s, 2);
    KEXPECT_EQ(len, offsetof(struct sockaddr_un, sun_path));    /* unnamed client */
    KEXPECT_EQ(SYS(fcntl, s, F_GETFD), FD_CLOEXEC);
    KEXPECT_EQ(SYS(read, s, buf, 64), 5);
    KEXPECT_EQ(SYS(read, s, buf, 64), -EAGAIN);
    len = sizeof(from);
    KEXPECT_EQ(SYS(getpeername, c, &from, &len), 0);
    KEXPECT(!strcmp(from.sun_path, "/run/sock"));
    KEXPECT_EQ(len, offsetof(struct sockaddr_un, sun_path) + sizeof("/run/sock"));
    len = 4;                                    /* cut, but the length is told */
    KEXPECT_EQ(SYS(getsockname, s, &from, &len), 0);
    KEXPECT(len > 4);
    len = sizeof(cred);
    KEXPECT_EQ(SYS(getsockopt, s, SOL_SOCKET, SO_PEERCRED, &cred, &len), 0);
    KEXPECT(cred.pid == 0 && cred.uid == 0);
    /* Peek, wait for all, half close. */
    KEXPECT_EQ(SYS(sendto, s, "0123456789", 10, 0, NULL, 0), 10);
    KEXPECT_EQ(SYS(sendto, s, "abc", 3, 0, NULL, 0), 3);
    KEXPECT_EQ(SYS(recvfrom, c, buf, 64, MSG_PEEK, NULL, NULL), 13);
    KEXPECT(!memcmp(buf, "0123456789abc", 13));
    int n = 0;
    KEXPECT_EQ(SYS(ioctl, c, FIONREAD, &n), 0);
    KEXPECT_EQ(n, 13);
    KEXPECT_EQ(SYS(shutdown, s, SHUT_WR), 0);
    KEXPECT_EQ(SYS(recvfrom, c, buf, 64, MSG_WAITALL, NULL, NULL), 13);
    KEXPECT_EQ(SYS(read, c, buf, 64), 0);
    KEXPECT_EQ(poll_fd(c), POLLIN | POLLOUT);
    KEXPECT_EQ(SYS(sendto, s, "x", 1, MSG_NOSIGNAL, NULL, 0), -EPIPE);
    KEXPECT_EQ(current->sig_pending, 0);
    KEXPECT_EQ(SYS(write, c, "still", 5), 5);
    KEXPECT_EQ(SYS(read, s, buf, 64), 5);
    /* Unread data turns a close into a reset. */
    KEXPECT_EQ(SYS(write, c, "lost", 4), 4);
    KEXPECT_EQ(SYS(close, s), 0);
    KEXPECT_EQ(poll_fd(c), POLLIN | POLLOUT | POLLERR | POLLHUP);
    KEXPECT_EQ(SYS(read, c, buf, 64), -ECONNRESET);
    KEXPECT_EQ(SYS(read, c, buf, 64), 0);
    KEXPECT_EQ(SYS(write, c, "x", 1), -EPIPE);
    KEXPECT_EQ(current->sig_pending, 1ull << (SIGPIPE - 1));
    current->sig_pending = 0;
    /* Closing the listener refuses those who wait. */
    KEXPECT_EQ(SYS(close, c), 0);
    c = client(SOCK_STREAM, "/run/sock", 0);
    KEXPECT_EQ(SYS(close, l), 0);
    KEXPECT_EQ(SYS(read, c, buf, 64), 0);
    KEXPECT_EQ(client(SOCK_STREAM, "/run/sock", 0), -ECONNREFUSED);
    KEXPECT_EQ(vfs_unlink("/run/sock"), 0);
    KEXPECT_EQ(vfs_rmdir("/run"), 0);
    close_all();
}

static int accepted[3];
static void accept_three(void *arg)
{
    for (int i = 0; i < 3; i++) {
        msleep(10);
        accepted[i] = (int)SYS(accept4, (long)arg, NULL, NULL, 0);
    }
}
KTEST(unix_backlog)
{
    int l = server(SOCK_SEQPACKET, "@queue", 1);
    KEXPECT_EQ(l, 0);
    KEXPECT_EQ(client(SOCK_SEQPACKET, "@queue", 0), 1);
    KEXPECT_EQ(client(SOCK_SEQPACKET, "@queue", SOCK_NONBLOCK), -EAGAIN);
    kthread_create("accept", accept_three, (void *)(long)l);
    KEXPECT(client(SOCK_SEQPACKET, "@queue", 0) > 0);   /* waits for room */
    KEXPECT(client(SOCK_SEQPACKET, "@queue", 0) > 0);
    host_run_for(100 * NSEC_PER_MSEC);
    for (int i = 0; i < 3; i++) KEXPECT(accepted[i] > 0);
    /* Accept honours SO_RCVTIMEO. */
    struct timeval tv = {0, 20000}, out;
    socklen_t len = sizeof(out);
    KEXPECT_EQ(SYS(setsockopt, l, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), 0);
    KEXPECT_EQ(SYS(getsockopt, l, SOL_SOCKET, SO_RCVTIMEO, &out, &len), 0);
    KEXPECT(out.tv_sec == 0 && out.tv_usec == 20000);
    u64 t0 = ktime_ns();
    KEXPECT_EQ(SYS(accept4, l, NULL, NULL, 0), -EAGAIN);
    KEXPECT(ktime_ns() - t0 >= 20 * NSEC_PER_MSEC);
    tv.tv_usec = 1000000;
    KEXPECT_EQ(SYS(setsockopt, l, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), -EDOM);
    close_all();
}

KTEST(unix_datagrams)
{
    char buf[32];
    struct sockaddr_un from;
    socklen_t len = sizeof(from), alen;
    int a = server(SOCK_DGRAM, "@a", 0), b = server(SOCK_DGRAM, "@b", 0);
    int none = unix_socket(SOCK_DGRAM);
    KEXPECT_EQ(server(SOCK_DGRAM, "@a", 0), -EADDRINUSE);
    alen = name("@b");
    KEXPECT_EQ(SYS(sendto, a, "one", 3, 0, &addr, alen), 3);
    KEXPECT_EQ(SYS(sendto, none, "", 0, 0, &addr, alen), 0);
    KEXPECT_EQ(SYS(sendto, none, "three", 5, 0, &addr, alen), 5);
    KEXPECT_EQ(SYS(recvfrom, b, buf, 32, 0, &from, &len), 3);
    KEXPECT(len == name("@a") && !memcmp(&from, &addr, len));
    len = sizeof(from);
    KEXPECT_EQ(SYS(recvfrom, b, buf, 32, 0, &from, &len), 0);   /* an empty message */
    KEXPECT_EQ(len, offsetof(struct sockaddr_un, sun_path));
    KEXPECT_EQ(SYS(recvfrom, b, buf, 2, MSG_TRUNC, NULL, NULL), 5);
    KEXPECT_EQ(SYS(recvfrom, b, buf, 2, MSG_DONTWAIT, NULL, NULL), -EAGAIN);
    /* Connected: only the peer may send. */
    KEXPECT_EQ(SYS(sendto, a, "x", 1, 0, NULL, 0), -ENOTCONN);
    KEXPECT_EQ(SYS(connect, a, &addr, name("@b")), 0);
    KEXPECT_EQ(SYS(write, a, "conn", 4), 4);
    KEXPECT_EQ(SYS(read, b, buf, 32), 4);
    KEXPECT_EQ(SYS(sendto, none, "x", 1, 0, &addr, name("@a")), -EPERM);
    KEXPECT_EQ(SYS(sendto, b, "x", 1, 0, &addr, name("@a")), 1);
    KEXPECT_EQ(SYS(read, a, buf, 32), 1);
    /* The receiver disappears. */
    KEXPECT_EQ(SYS(close, b), 0);
    KEXPECT(poll_fd(a) & POLLERR);
    KEXPECT_EQ(SYS(write, a, "x", 1), -ECONNREFUSED);
    KEXPECT_EQ(SYS(sendto, none, "x", 1, 0, &addr, name("@b")), -ECONNREFUSED);
    struct sockaddr unspec = {.sa_family = AF_UNSPEC};
    KEXPECT_EQ(SYS(connect, a, &unspec, sizeof(unspec)), 0);
    KEXPECT_EQ(SYS(write, a, "x", 1), -ENOTCONN);
    close_all();
}

KTEST(unix_messages)
{
    static char big[SOCK_MSG_MAX + 1], back[SOCK_MSG_MAX + 1];
    int sv[2];
    char buf[4];
    KEXPECT_EQ(SYS(socketpair, AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0, sv), 0);
    KEXPECT_EQ(SYS(write, sv[0], big, sizeof(big)), -EMSGSIZE);
    KEXPECT_EQ(SYS(sendto, sv[0], big, sizeof(big), 0, NULL, 0), -EMSGSIZE);
    for (unsigned i = 0; i < sizeof(big); i++) big[i] = (char)(i * 5 >> 3);
    unsigned count = 0;
    while (poll_fd(sv[0]) & POLLOUT) {          /* poll and send agree */
        KEXPECT_EQ(SYS(write, sv[0], big, SOCK_MSG_MAX), SOCK_MSG_MAX);
        KEXPECT(++count < 10);
    }
    KEXPECT_EQ(count, 1);                       /* with its overhead only one fits */
    KEXPECT_EQ(SYS(write, sv[0], big, SOCK_MSG_MAX), -EAGAIN);
    KEXPECT_EQ(SYS(read, sv[1], back, sizeof(back)), SOCK_MSG_MAX);
    KEXPECT(!memcmp(big, back, SOCK_MSG_MAX));
    KEXPECT_EQ(SYS(write, sv[0], big, 5000), 5000);
    KEXPECT_EQ(SYS(recvfrom, sv[1], back, 100, 0, NULL, NULL), 100);    /* rest is lost */
    KEXPECT_EQ(SYS(read, sv[1], buf, 4), -EAGAIN);
    /* Boundaries, vectors and an orderly end. */
    struct iovec iov[2] = {{"ab", 2}, {"cd", 2}};
    KEXPECT_EQ(SYS(writev, sv[0], iov, 2), 4);
    KEXPECT_EQ(SYS(write, sv[0], "e", 1), 1);
    char x[3], y[3];
    struct iovec in[2] = {{x, 3}, {y, 3}};
    KEXPECT_EQ(SYS(readv, sv[1], in, 2), 4);
    KEXPECT(!memcmp(x, "abc", 3) && y[0] == 'd');
    KEXPECT_EQ(SYS(close, sv[0]), 0);
    KEXPECT_EQ(SYS(read, sv[1], buf, 4), 1);
    KEXPECT_EQ(SYS(read, sv[1], buf, 4), 0);
    close_all();
}

KTEST(unix_pass_descriptors)
{
    int sv[2], p[2], in[4], many[17];
    char buf[16];
    KEXPECT_EQ(SYS(socketpair, AF_UNIX, SOCK_STREAM, 0, sv), 0);
    KEXPECT_EQ(SYS(pipe2, p, 0), 0);
    int list[3] = {p[0], p[1], p[1]};
    KEXPECT_EQ(send_fds(sv[0], "fds", list, 3, 0), 3);
    KEXPECT_EQ(SYS(write, sv[0], "tail", 4), 4);
    KEXPECT_EQ(SYS(close, p[0]), 0);
    KEXPECT_EQ(SYS(close, p[1]), 0);
    /* Data after the descriptors belongs to the next read. */
    KEXPECT_EQ(recv_fds(sv[1], buf, 16, in, 4, MSG_CMSG_CLOEXEC), 3);
    KEXPECT(in[0] >= 0 && in[1] >= 0 && in[2] >= 0 && in[3] == -1 && !got.msg_flags);
    KEXPECT_EQ(SYS(fcntl, in[2], F_GETFD), FD_CLOEXEC);
    KEXPECT_EQ(SYS(write, in[1], "works", 5), 5);
    KEXPECT_EQ(SYS(read, in[0], buf, 16), 5);
    KEXPECT_EQ(recv_fds(sv[1], buf, 16, in, 4, 0), 4);
    KEXPECT(got.msg_controllen == 0 && in[0] == -1);
    for (int i = 2; i < 8; i++) SYS(close, i);
    KEXPECT_EQ(fds(), 2);
    /* Too little room: what does not fit is closed. */
    int two[2] = {sv[0], sv[0]};
    KEXPECT_EQ(SYS(pipe2, p, 0), 0);
    two[0] = p[0];
    two[1] = p[1];
    KEXPECT_EQ(send_fds(sv[0], "x", two, 2, 0), 1);
    KEXPECT_EQ(recv_fds(sv[1], buf, 16, in, 1, 0), 1);
    KEXPECT(in[0] >= 0 && got.msg_flags == MSG_CTRUNC);
    KEXPECT_EQ(fds(), 5);
    /* read() drops them. */
    KEXPECT_EQ(send_fds(sv[0], "y", two, 2, 0), 1);
    KEXPECT_EQ(SYS(read, sv[1], buf, 16), 1);
    KEXPECT_EQ(fds(), 5);
    /* Errors leave nothing behind. */
    for (int i = 0; i < 17; i++) many[i] = p[0];
    KEXPECT_EQ(send_fds(sv[0], "z", many, 16, 0), 1);
    KEXPECT_EQ(send_fds(sv[0], "z", many, 17, 0), -EINVAL);
    many[3] = 250;
    KEXPECT_EQ(send_fds(sv[0], "z", many, 4, 0), -EBADF);
    ((struct cmsghdr *)control)->cmsg_len = 3;
    struct iovec iov = {"q", 1};
    struct msghdr m = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = control, .msg_controllen = 40};
    KEXPECT_EQ(SYS(sendmsg, sv[0], &m, 0), -EINVAL);
    m.msg_controllen = 5000;
    KEXPECT_EQ(SYS(sendmsg, sv[0], &m, 0), -EMSGSIZE);
    m.msg_control = (void *)8;
    m.msg_controllen = 40;
    KEXPECT_EQ(SYS(sendmsg, sv[0], &m, 0), -EFAULT);
    KEXPECT_EQ(current_proc->files->slots[p[0]]->refcount, 18); /* 16 queued, one copy */
    close_all();                                /* undelivered files are released */
}

/* A socket inside its own queue could never be freed. */
KTEST(unix_descriptor_cycles)
{
    int a[2], b[2], fd;
    size_t base = host_live_allocations();
    KEXPECT_EQ(SYS(socketpair, AF_UNIX, SOCK_STREAM, 0, a), 0);
    KEXPECT_EQ(SYS(socketpair, AF_UNIX, SOCK_STREAM, 0, b), 0);
    KEXPECT_EQ(send_fds(a[0], "x", &a[1], 1, 0), -EINVAL);      /* the receiver itself */
    KEXPECT_EQ(send_fds(a[0], "x", &b[1], 1, 0), 1);            /* a[1] holds b[1] */
    KEXPECT_EQ(send_fds(b[0], "x", &a[1], 1, 0), -EINVAL);      /* closes the circle */
    KEXPECT_EQ(send_fds(b[0], "x", &a[0], 1, 0), 1);
    int l = server(SOCK_STREAM, "@l", 1);
    KEXPECT_EQ(send_fds(a[1], "x", &l, 1, 0), -EINVAL);
    close_all();
    KEXPECT_EQ(host_live_allocations(), base);
    /* A long chain of sockets inside sockets is taken apart iteratively. */
    KEXPECT_EQ(SYS(socketpair, AF_UNIX, SOCK_STREAM, 0, a), 0);
    for (int i = 0; i < 2000; i++) {
        KEXPECT_EQ(SYS(socketpair, AF_UNIX, SOCK_STREAM, 0, b), 0);
        /* The empty new socket goes nowhere; the full old one is refused. */
        fd = a[1];
        KEXPECT_EQ(send_fds(b[0], "x", &a[0], 1, 0), 1);
        KEXPECT_EQ(SYS(close, a[0]), 0);
        KEXPECT_EQ(SYS(close, fd), 0);
        a[0] = b[0];
        a[1] = b[1];
    }
    close_all();
    KEXPECT_EQ(host_live_allocations(), base);
}

KTEST(unix_queued_files_limit)
{
    int sv[2], p[2], list[16], in[16];
    char buf[4];
    KEXPECT_EQ(SYS(socketpair, AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0, sv), 0);
    KEXPECT_EQ(SYS(pipe2, p, 0), 0);
    for (int i = 0; i < 16; i++) list[i] = p[0];
    for (int i = 0; i < 16; i++) KEXPECT_EQ(send_fds(sv[0], "x", list, 16, 0), 1);
    KEXPECT_EQ(send_fds(sv[0], "x", list, 1, 0), -EAGAIN);
    KEXPECT_EQ(SYS(write, sv[0], "plain", 5), 5);
    KEXPECT_EQ(recv_fds(sv[1], buf, 4, in, 16, 0), 1);
    KEXPECT_EQ(send_fds(sv[0], "x", list, 16, 0), 1);
    close_all();
}

/* Blocking senders and receivers on all kinds of sockets. */
struct talk { int fd, type, count; bool done, failed; };
static void talker(void *arg)
{
    struct talk *t = arg;
    static char out[60000];
    for (int i = 0; i < t->count && !t->failed; i++) {
        size_t n = 1 + (size_t)i * 977 % sizeof(out);
        memset(out, i, n);
        out[0] = (char)i;
        t->failed = SYS(write, t->fd, out, n) != (long)n;
    }
    SYS(close, t->fd);
    t->done = true;
}
KTEST(unix_back_pressure)
{
    static const int types[] = {SOCK_SEQPACKET, SOCK_DGRAM};
    static char in[60000];
    for (unsigned k = 0; k < 2; k++) {
        int sv[2], small = 1;
        KEXPECT_EQ(SYS(socketpair, AF_UNIX, types[k], 0, sv), 0);
        KEXPECT_EQ(SYS(setsockopt, sv[1], SOL_SOCKET, SO_RCVBUF, &small, 4), 0);
        KEXPECT_EQ(SYS(write, sv[0], in, 5000), -EMSGSIZE);     /* never fits */
        small = 130000;
        KEXPECT_EQ(SYS(setsockopt, sv[1], SOL_SOCKET, SO_RCVBUF, &small, 4), 0);
        struct talk t = {sv[0], types[k], 300, false, false};
        kthread_create("talker", talker, &t);
        for (int i = 0; i < t.count; i++) {
            size_t n = 1 + (size_t)i * 977 % sizeof(in);
            KEXPECT_EQ(SYS(read, sv[1], in, sizeof(in)), n);
            KEXPECT(in[0] == (char)i && in[n - 1] == (char)i);
        }
        while (!t.done) schedule();
        KEXPECT(!t.failed);
        close_all();
    }
}
static void read_later(void *arg)
{
    static char in[8];
    msleep(30);
    SYS(read, (long)arg, in, 8);
}
KTEST(unix_poll_wakeups)
{
    int sv[2];
    static char fill[300000];
    KEXPECT_EQ(SYS(socketpair, AF_UNIX, SOCK_STREAM, 0, sv), 0);
    KEXPECT_EQ(SYS(fcntl, sv[0], F_SETFL, O_NONBLOCK), 0);
    KEXPECT_EQ(SYS(write, sv[0], fill, sizeof(fill)), 256 * 1024);
    KEXPECT_EQ(SYS(write, sv[0], fill, 1), -EAGAIN);
    KEXPECT_EQ(poll_fd(sv[0]), 0);
    struct pollfd p = {sv[0], POLLOUT, 0};
    struct timespec some = {0, 50000000};
    kthread_create("r", read_later, (void *)(long)sv[1]);
    KEXPECT_EQ(SYS(poll, &p, 1, &some), 0);             /* 8 bytes are not worth it */
    KEXPECT_EQ(SYS(read, sv[1], fill, 4000), 4000);
    KEXPECT_EQ(SYS(poll, &p, 1, NULL), 1);
    /* SO_SNDTIMEO */
    struct timeval tv = {0, 30000};
    KEXPECT_EQ(SYS(fcntl, sv[0], F_SETFL, 0), 0);
    KEXPECT_EQ(SYS(setsockopt, sv[0], SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)), 0);
    KEXPECT_EQ(SYS(write, sv[0], fill, 5000), 4008);
    KEXPECT_EQ(SYS(write, sv[0], fill, 1), -EAGAIN);
    close_all();
}

KTEST(unix_permissions_and_info)
{
    struct si_socket info[4];
    KEXPECT_EQ(vfs_mkdir("/run", 0777), 0);
    int l = server(SOCK_STREAM, "/run/private", 4);
    KEXPECT_EQ(SYS(chmod, "/run/private", 0600), 0);
    struct cred saved = current_proc->cred;
    current_proc->cred = (struct cred){.uid = 7, .euid = 7, .gid = 7, .egid = 7};
    KEXPECT_EQ(client(SOCK_STREAM, "/run/private", 0), -EACCES);
    current_proc->cred = saved;
    KEXPECT_EQ(client(SOCK_STREAM, "/run/private", 0), 1);
    KEXPECT_EQ(host_sysinfo(SYSINFO_SOCKETS, NULL, 0), 2 * sizeof(info[0]));
    KEXPECT_EQ(host_sysinfo(SYSINFO_SOCKETS, info, sizeof(info)), 2 * sizeof(info[0]));
    KEXPECT(info[0].family == AF_UNIX && info[0].state == 10 && info[1].state == 1);
    /* The name goes away, the open listener keeps working. */
    KEXPECT_EQ(vfs_rename("/run/private", "/run/moved"), 0);
    KEXPECT_EQ(client(SOCK_STREAM, "/run/moved", 0), 2);
    KEXPECT_EQ(vfs_unlink("/run/moved"), 0);
    KEXPECT_EQ(SYS(accept4, l, NULL, NULL, 0), 3);
    close_all();
    KEXPECT_EQ(host_sysinfo(SYSINFO_SOCKETS, NULL, 0), 0);
    KEXPECT_EQ(vfs_rmdir("/run"), 0);
}

/* --- Allocation failures ------------------------------------------------------ */
static void scenario(void)
{
    static char text[70000];
    int sv[2] = {-1, -1}, in[4], len;
    char buf[8];
    for (unsigned k = 0; k < 3; k++) {
        static const int types[] = {SOCK_STREAM, SOCK_SEQPACKET, SOCK_DGRAM};
        int l = server(types[k], k ? "@fail" : "/fail", 2);
        SYS(fcntl, l, F_SETFL, O_NONBLOCK);
        int c = client(types[k], k ? "@fail" : "/fail", SOCK_NONBLOCK);
        int s = types[k] == SOCK_DGRAM ? l : (int)SYS(accept4, l, NULL, NULL, SOCK_NONBLOCK);
        SYS(write, c, text, sizeof(text));
        SYS(recvfrom, s, text, sizeof(text), MSG_DONTWAIT, NULL, NULL);
        if (!SYS(socketpair, AF_UNIX, types[k] | SOCK_NONBLOCK, 0, sv)) {
            send_fds(sv[0], "abc", sv, 1, 0);
            send_fds(sv[0], "abc", sv, 1, 0);
            recv_fds(sv[1], buf, 8, in, 4, 0);
        }
        SYS(ioctl, c, FIONREAD, &len);
        vfs_unlink("/fail");
    }
    close_all();
}
KTEST(unix_allocation_failures)
{
    for (int i = 0; i < 3; i++) scenario();
    dcache_shrink(1000);
    vnode_reap();
    size_t base = host_live_allocations();
    for (unsigned n = 1; n <= 300; n++) {
        host_fail_alloc_after(n);
        scenario();
        host_fail_alloc_after(0);
        current->sig_pending = 0;
        dcache_shrink(1000);
        vnode_reap();
        KEXPECT_EQ(host_live_allocations(), base);
        KEXPECT_EQ(fds(), 0);
    }
}
