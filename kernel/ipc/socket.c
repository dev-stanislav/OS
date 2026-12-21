/* The family independent half of sockets: descriptors, user memory, control
 * messages and options.  Protocols see only kernel buffers.
 *
 * Contract towards struct proto_ops, beyond <kernel/socket.h>:
 *  - create() has run on the `child` given to accept(), which may replace its
 *    protocol state;
 *  - a non-blocking call has both MSG_DONTWAIT and O_NONBLOCK set in `flags`;
 *  - sendmsg() that takes over msg->files sets msg->nfiles to 0, everything
 *    left there is released by this layer;
 *  - -EPIPE from sendmsg() raises SIGPIPE here (unless MSG_NOSIGNAL). */
#include "../fs/internal.h"

#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/socket.h>
#include <kernel/string.h>
#include <kernel/syscall.h>
#include <kernel/sysinfo.h>
#include <minios/tty.h>

#define BACKLOG_MAX 128
#define CONTROL_MAX 1024        /* far more than SCM_MAX_FD descriptors need */
#define NONBLOCK_FLAGS (MSG_DONTWAIT | O_NONBLOCK)

struct socket_int {
    struct socket s;            /* first: file->priv is the public part */
    struct list_node node;
    int pid;
    u64 ino;
};
static struct proto_ops *protocols;
static list_t sockets = LIST_INIT(sockets);
static const struct file_ops socket_ops;

int proto_register(struct proto_ops *ops)
{
    for (struct proto_ops *p = protocols; p; p = p->next)
        if (p->family == ops->family && p->type == ops->type) return -EEXIST;
    ops->next = protocols;
    protocols = ops;
    return 0;
}
struct socket *socket_from_file(struct file *f)
{
    return f && f->ops == &socket_ops ? f->priv : NULL;
}
bool socket_is_message(struct file *f)
{
    struct socket *s = socket_from_file(f);
    return s && s->type != SOCK_STREAM;
}
u64 socket_ino(struct file *f)
{
    struct socket *s = socket_from_file(f);
    return s ? container_of(s, struct socket_int, s)->ino : 0;
}

/* An open file around a new socket, or ERR_PTR. */
static struct file *socket_new(const struct proto_ops *ops, int protocol, u32 flags)
{
    struct socket_int *si = kzalloc(sizeof(*si));
    if (!si) return ERR_PTR(-ENOMEM);
    struct socket *s = &si->s;
    s->family = ops->family;
    s->type = ops->type;
    s->protocol = protocol;
    s->ops = ops;
    s->rcv_timeout = s->snd_timeout = WAIT_FOREVER;
    waitq_init(&s->wait);
    si->pid = current_proc->pid;
    si->ino = anon_ino_next();
    struct file *f = file_alloc(&socket_ops, s, O_RDWR | (flags & O_NONBLOCK));
    int err = IS_ERR(f) ? (int)PTR_ERR(f) : ops->create ? ops->create(s, protocol) : 0;
    if (err) {
        if (!IS_ERR(f)) kfree(f);
        kfree(si);
        return ERR_PTR(err);
    }
    s->file = f;
    list_push_back(&sockets, &si->node);
    return f;
}
static void socket_release(struct file *f)
{
    struct socket *s = f->priv;
    list_remove(&container_of(s, struct socket_int, s)->node);
    if (s->ops->release) s->ops->release(s);
    kfree(container_of(s, struct socket_int, s));
}
/* What socket(2) does, without a descriptor. */
struct file *socket_open(int family, int type, int protocol)
{
    int err = -EAFNOSUPPORT;
    u32 flags = (u32)type & (SOCK_NONBLOCK | SOCK_CLOEXEC);
    type &= ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
    for (struct proto_ops *p = protocols; p; p = p->next) {
        if (p->family != family) continue;
        err = -EPROTONOSUPPORT;
        if (p->type == type) return socket_new(p, protocol, flags);
    }
    return ERR_PTR(err);
}

/* --- Transfer ------------------------------------------------------------------- */
static u32 io_flags(const struct file *f, u32 flags)
{
    return (f->flags & O_NONBLOCK) || (flags & MSG_DONTWAIT) ? flags | NONBLOCK_FLAGS : flags;
}
static ssize_t send_kmsg(struct file *f, struct kmsg *msg, u32 flags)
{
    struct socket *s = f->priv;
    if (!s->ops->sendmsg) return -EOPNOTSUPP;
    ssize_t r = s->ops->sendmsg(s, msg, io_flags(f, flags));
    if (r == -EPIPE && !(flags & MSG_NOSIGNAL)) signal_send_thread(current, SIGPIPE);
    return r;
}
static ssize_t socket_write(struct file *f, const void *buf, size_t n, u64 *pos)
{
    struct kmsg *msg = kzalloc(sizeof(*msg));
    if (!msg) return -ENOMEM;
    msg->buf = (void *)buf;
    msg->len = n;
    ssize_t r = send_kmsg(f, msg, 0);
    kfree(msg);
    return r;
}
static void drop_files(struct kmsg *msg)
{
    while (msg->nfiles) file_put(msg->files[--msg->nfiles]);
}
static ssize_t socket_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    struct socket *s = f->priv;
    if (!s->ops->recvmsg) return -EOPNOTSUPP;
    struct kmsg *msg = kzalloc(sizeof(*msg));
    if (!msg) return -ENOMEM;
    msg->buf = buf;
    msg->len = n;
    ssize_t r = s->ops->recvmsg(s, msg, io_flags(f, 0));
    drop_files(msg);            /* read() has nowhere to put descriptors */
    kfree(msg);
    return r > (ssize_t)n ? (ssize_t)n : r;
}
static u32 socket_poll(struct file *f, struct poll_table *pt)
{
    struct socket *s = f->priv;
    return s->ops->poll ? s->ops->poll(s, pt) : 0;
}
static long socket_ioctl(struct file *f, u32 cmd, uintptr_t arg)
{
    struct socket *s = f->priv;
    return s->ops->ioctl ? s->ops->ioctl(s, cmd, arg) : -ENOTTY;
}
static const struct file_ops socket_ops = {
    .release = socket_release,
    .read = socket_read,
    .write = socket_write,
    .ioctl = socket_ioctl,
    .poll = socket_poll,
    .nonseekable = true,
};

/* Sends everything in `u`.  Stream data goes in chunks; a message in one. */
static ssize_t send_uio(struct file *f, struct uio *u, struct kmsg *msg, u32 flags)
{
    bool stream = !socket_is_message(f);
    if (!stream && u->left > SOCK_MSG_MAX) return -EMSGSIZE;
    size_t size = MIN(u->left, (size_t)(stream ? IO_CHUNK : SOCK_MSG_MAX));
    msg->buf = kmalloc(size ? size : 1);
    if (!msg->buf) return -ENOMEM;
    ssize_t total = 0, r;
    do {
        msg->len = MIN(u->left, size);
        r = uio_read(u, msg->buf, msg->len);
        if (r) break;
        r = send_kmsg(f, msg, flags);
        if (r <= 0) break;
        total += r;
        if ((size_t)r < msg->len) break;
    } while (u->left && !signal_pending(current));
    kfree(msg->buf);
    current_proc->write_bytes += (u64)total;
    return total ? total : r;
}
static ssize_t recv_uio(struct file *f, struct uio *u, struct kmsg *msg, u32 flags)
{
    struct socket *s = f->priv;
    bool stream = !socket_is_message(f);
    size_t size = MIN(u->left, (size_t)(stream ? IO_CHUNK : SOCK_MSG_MAX));
    if (!s->ops->recvmsg) return -EOPNOTSUPP;
    msg->buf = kmalloc(size ? size : 1);
    if (!msg->buf) return -ENOMEM;
    ssize_t total = 0, r;
    do {
        msg->len = MIN(u->left, size);
        r = s->ops->recvmsg(s, msg, io_flags(f, flags));
        if (r <= 0) break;
        size_t part = MIN((size_t)r, msg->len);         /* MSG_TRUNC: real length */
        if (uio_write(u, msg->buf, part)) {
            r = -EFAULT;
            break;
        }
        total += r;
        if (part < msg->len || msg->nfiles) break;
    } while (stream && (flags & MSG_WAITALL) && !(flags & MSG_PEEK) && u->left);
    kfree(msg->buf);
    current_proc->read_bytes += (u64)total;
    return total ? total : r;
}

/* --- Creating and connecting --------------------------------------------------------- */
/* Descriptor -> referenced file that is a socket. */
static struct file *sock_get(int fd)
{
    struct file *f = fd_get(fd);
    if (!f) return ERR_PTR(-EBADF);
    if (socket_from_file(f)) return f;
    file_put(f);
    return ERR_PTR(-ENOTSOCK);
}
static int name_from_user(struct sockaddr_storage *name, const void __user *addr, socklen_t len)
{
    memset(name, 0, sizeof(*name));
    if (len < sizeof(sa_family_t) || len > sizeof(*name)) return -EINVAL;
    return copy_from_user(name, addr, len);
}
/* Copies as much as fits and reports the full length, like everywhere. */
static int name_to_user(const struct sockaddr_storage *name, socklen_t len,
                        void __user *addr, socklen_t __user *ulen)
{
    socklen_t room;
    if (!addr) return 0;
    if (get_user(room, ulen)) return -EFAULT;
    if (room > INT32_MAX) return -EINVAL;
    if (copy_to_user(addr, name, MIN(room, len))) return -EFAULT;
    return put_user(len, ulen);
}
SYSCALL3(socket, int, family, int, type, int, protocol)
{
    struct file *f = socket_open(family, type, protocol);
    if (IS_ERR(f)) return PTR_ERR(f);
    int fd = fd_install(current_proc->files, f, 0, type & SOCK_CLOEXEC);
    if (fd < 0) file_put(f);
    return fd;
}
SYSCALL4(socketpair, int, family, int, type, int, protocol, int __user *, ufds)
{
    struct file *a = socket_open(family, type, protocol), *b;
    if (IS_ERR(a)) return PTR_ERR(a);
    b = socket_open(family, type, protocol);
    if (IS_ERR(b)) {
        file_put(a);
        return PTR_ERR(b);
    }
    struct socket *s = a->priv;
    int fds[2] = {-1, -1}, err = s->ops->pair ? s->ops->pair(s, b->priv) : -EOPNOTSUPP;
    if (!err) err = fds[0] = fd_install(current_proc->files, a, 0, type & SOCK_CLOEXEC);
    if (err >= 0) {
        a = NULL;
        err = fds[1] = fd_install(current_proc->files, b, 0, type & SOCK_CLOEXEC);
    }
    if (err >= 0) {
        b = NULL;
        err = copy_to_user(ufds, fds, sizeof(fds));
    }
    if (err < 0) {
        file_put(a);
        file_put(b);
        if (!a) fd_close(fds[0]);
        if (!b) fd_close(fds[1]);
    }
    return err;
}
SYSCALL3(bind, int, fd, const void __user *, addr, socklen_t, len)
{
    struct sockaddr_storage name;
    int err = name_from_user(&name, addr, len);
    if (err) return err;
    struct file *f = sock_get(fd);
    if (IS_ERR(f)) return PTR_ERR(f);
    struct socket *s = f->priv;
    err = s->ops->bind ? s->ops->bind(s, (struct sockaddr *)&name, len) : -EOPNOTSUPP;
    file_put(f);
    return err;
}
SYSCALL2(listen, int, fd, int, backlog)
{
    struct file *f = sock_get(fd);
    if (IS_ERR(f)) return PTR_ERR(f);
    struct socket *s = f->priv;
    int err = s->ops->listen ? s->ops->listen(s, CLAMP(backlog, 1, BACKLOG_MAX)) : -EOPNOTSUPP;
    if (!err) s->listening = true;
    file_put(f);
    return err;
}
SYSCALL4(accept4, int, fd, void __user *, addr, socklen_t __user *, ulen, u32, flags)
{
    if (flags & ~(u32)(SOCK_NONBLOCK | SOCK_CLOEXEC)) return -EINVAL;
    struct file *f = sock_get(fd), *c = NULL;
    if (IS_ERR(f)) return PTR_ERR(f);
    struct socket *s = f->priv;
    int r = !s->ops->accept ? -EOPNOTSUPP : !s->listening ? -EINVAL : 0;
    if (!r) {
        c = socket_new(s->ops, s->protocol, flags);
        r = IS_ERR(c) ? (int)PTR_ERR(c) : s->ops->accept(s, c->priv, io_flags(f, 0));
    }
    if (!r && addr) {
        struct sockaddr_storage name = {0};
        int len = s->ops->getname ? s->ops->getname(c->priv, &name, true) : 0;
        /* The peer may be gone already; its connection is still accepted. */
        r = name_to_user(&name, len < 0 ? 0 : (socklen_t)len, addr, ulen);
    }
    if (!r) r = fd_install(current_proc->files, c, 0, flags & SOCK_CLOEXEC);
    if (r < 0 && c && !IS_ERR(c)) file_put(c);
    file_put(f);
    return r;
}
SYSCALL3(connect, int, fd, const void __user *, addr, socklen_t, len)
{
    struct sockaddr_storage name;
    int err = name_from_user(&name, addr, len);
    if (err) return err;
    struct file *f = sock_get(fd);
    if (IS_ERR(f)) return PTR_ERR(f);
    struct socket *s = f->priv;
    err = s->ops->connect
              ? s->ops->connect(s, (struct sockaddr *)&name, len, io_flags(f, 0)) : -EOPNOTSUPP;
    file_put(f);
    return err;
}
SYSCALL2(shutdown, int, fd, int, how)
{
    if (how != SHUT_RD && how != SHUT_WR && how != SHUT_RDWR) return -EINVAL;
    struct file *f = sock_get(fd);
    if (IS_ERR(f)) return PTR_ERR(f);
    struct socket *s = f->priv;
    int err = s->ops->shutdown ? s->ops->shutdown(s, how) : -EOPNOTSUPP;
    file_put(f);
    return err;
}

/* --- sendto, recvfrom ------------------------------------------------------------------ */
SYSCALL6(sendto, int, fd, const void __user *, buf, size_t, n, u32, flags,
         const void __user *, addr, socklen_t, alen)
{
    struct uio u;
    struct iovec iov = {(void *)buf, MIN(n, (size_t)0x7ffff000)};
    ssize_t r = uio_init(&u, &iov, 1);
    if (r) return r;
    struct file *f = sock_get(fd);
    if (IS_ERR(f)) return PTR_ERR(f);
    struct kmsg *msg = kzalloc(sizeof(*msg));
    if (!msg) r = -ENOMEM;
    else if (addr && !(r = name_from_user(&msg->name, addr, alen))) msg->namelen = alen;
    if (!r) r = send_uio(f, &u, msg, flags);
    kfree(msg);
    file_put(f);
    return r;
}
SYSCALL6(recvfrom, int, fd, void __user *, buf, size_t, n, u32, flags,
         void __user *, addr, socklen_t __user *, ulen)
{
    struct uio u;
    struct iovec iov = {buf, MIN(n, (size_t)0x7ffff000)};
    ssize_t r = uio_init(&u, &iov, 1);
    if (r) return r;
    struct file *f = sock_get(fd);
    if (IS_ERR(f)) return PTR_ERR(f);
    struct kmsg *msg = kzalloc(sizeof(*msg));
    r = msg ? recv_uio(f, &u, msg, flags) : -ENOMEM;
    if (r >= 0 && name_to_user(&msg->name, msg->namelen, addr, ulen)) r = -EFAULT;
    if (msg) drop_files(msg);
    kfree(msg);
    file_put(f);
    return r;
}

/* --- sendmsg, recvmsg --------------------------------------------------------------------- */
static int files_from_control(struct kmsg *msg, const char *control, size_t size)
{
    size_t at = 0;
    while (size - at >= sizeof(struct cmsghdr)) {
        struct cmsghdr c;
        memcpy(&c, control + at, sizeof(c));
        if (c.cmsg_len < CMSG_LEN(0) || c.cmsg_len > size - at) return -EINVAL;
        if (c.cmsg_level != SOL_SOCKET || c.cmsg_type != SCM_RIGHTS) return -EINVAL;
        size_t n = (c.cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (size_t i = 0; i < n; i++) {
            int fd;
            if (msg->nfiles == SCM_MAX_FD) return -EINVAL;
            memcpy(&fd, control + at + CMSG_LEN(0) + i * sizeof(int), sizeof(int));
            struct file *f = fd_get(fd);
            if (!f) return -EBADF;
            msg->files[msg->nfiles++] = f;
        }
        size_t next = CMSG_ALIGN(c.cmsg_len);
        if (next >= size - at) break;
        at += next;
    }
    return 0;
}
/* Everything of a msghdr that has to stay alive during the transfer. */
struct msg_call {
    struct msghdr h;
    struct kmsg k;
    struct uio u;
    struct iovec fast[4], *heap;
    char control[CONTROL_MAX];
};
static int msg_begin(struct msg_call *m, const struct msghdr __user *umsg)
{
    m->k.nfiles = 0;
    m->k.namelen = 0;
    m->k.out_flags = 0;
    m->heap = NULL;
    if (copy_from_user(&m->h, umsg, sizeof(m->h))) return -EFAULT;
    return uio_from_user(&m->u, m->h.msg_iov, m->h.msg_iovlen, m->fast,
                         ARRAY_SIZE(m->fast), &m->heap);
}
SYSCALL3(sendmsg, int, fd, const struct msghdr __user *, umsg, u32, flags)
{
    struct file *f = sock_get(fd);
    if (IS_ERR(f)) return PTR_ERR(f);
    struct msg_call *m = kmalloc(sizeof(*m));
    ssize_t r = m ? msg_begin(m, umsg) : -ENOMEM;
    if (!r && m->h.msg_name && !(r = name_from_user(&m->k.name, m->h.msg_name, m->h.msg_namelen)))
        m->k.namelen = m->h.msg_namelen;
    if (!r && m->h.msg_controllen) {
        size_t n = m->h.msg_controllen;
        if (((struct socket *)f->priv)->family != AF_UNIX) r = -EINVAL;
        else if (n > CONTROL_MAX) r = -EMSGSIZE;
        else if (copy_from_user(m->control, m->h.msg_control, n)) r = -EFAULT;
        else r = files_from_control(&m->k, m->control, n);
    }
    if (!r) r = send_uio(f, &m->u, &m->k, flags);
    if (m) {
        drop_files(&m->k);
        kfree(m->heap);
        kfree(m);
    }
    file_put(f);
    return r;
}

/* Installs the received files and describes them in the user's control
 * buffer.  Descriptors that do not fit are closed and MSG_CTRUNC is set. */
static int deliver_files(struct msg_call *m, u32 flags, size_t *controllen)
{
    struct kmsg *k = &m->k;
    int fds[SCM_MAX_FD];
    unsigned n = 0, room = 0;
    *controllen = 0;
    if (!k->nfiles) return 0;
    if (m->h.msg_control && m->h.msg_controllen > CMSG_LEN(0))
        room = (unsigned)MIN((m->h.msg_controllen - CMSG_LEN(0)) / sizeof(int), (size_t)SCM_MAX_FD);
    while (n < k->nfiles && n < room) {
        int fd = fd_install(current_proc->files, k->files[n], 0, flags & MSG_CMSG_CLOEXEC);
        if (fd < 0) break;
        fds[n++] = fd;
    }
    if (n < k->nfiles) k->out_flags |= MSG_CTRUNC;
    for (unsigned i = n; i < k->nfiles; i++) file_put(k->files[i]);
    k->nfiles = 0;
    if (!n) return 0;
    memset(m->control, 0, CMSG_LEN(0));
    struct cmsghdr c = {CMSG_LEN(n * sizeof(int)), SOL_SOCKET, SCM_RIGHTS};
    memcpy(m->control, &c, sizeof(c));
    memcpy(m->control + CMSG_LEN(0), fds, n * sizeof(int));
    if (copy_to_user(m->h.msg_control, m->control, c.cmsg_len)) {
        while (n) fd_close(fds[--n]);
        return -EFAULT;
    }
    *controllen = MIN((size_t)CMSG_SPACE(n * sizeof(int)), m->h.msg_controllen);
    return 0;
}
SYSCALL3(recvmsg, int, fd, struct msghdr __user *, umsg, u32, flags)
{
    struct file *f = sock_get(fd);
    if (IS_ERR(f)) return PTR_ERR(f);
    struct msg_call *m = kmalloc(sizeof(*m));
    ssize_t r = m ? msg_begin(m, umsg) : -ENOMEM;
    if (!r) r = recv_uio(f, &m->u, &m->k, flags);
    if (r >= 0) {
        size_t controllen = 0;
        int err = deliver_files(m, flags, &controllen);
        socklen_t namelen = 0;
        if (!err && m->h.msg_name) {
            namelen = m->k.namelen;
            if (m->h.msg_namelen > INT32_MAX) err = -EINVAL;
            else err = copy_to_user(m->h.msg_name, &m->k.name, MIN(namelen, m->h.msg_namelen));
        }
        if (!err) err = put_user(namelen, &umsg->msg_namelen);
        if (!err) err = put_user(controllen, &umsg->msg_controllen);
        if (!err) err = put_user((int)m->k.out_flags, &umsg->msg_flags);
        if (err) r = err;
    }
    if (m) {
        drop_files(&m->k);
        kfree(m->heap);
        kfree(m);
    }
    file_put(f);
    return r;
}

/* --- Names and options ------------------------------------------------------------------------ */
static long get_name(int fd, void __user *addr, socklen_t __user *ulen, bool peer)
{
    struct sockaddr_storage name = {0};
    struct file *f = sock_get(fd);
    if (IS_ERR(f)) return PTR_ERR(f);
    struct socket *s = f->priv;
    int len = s->ops->getname ? s->ops->getname(s, &name, peer) : -EOPNOTSUPP;
    file_put(f);
    if (len < 0) return len;
    return addr ? name_to_user(&name, (socklen_t)len, addr, ulen) : -EFAULT;
}
SYSCALL3(getsockname, int, fd, void __user *, addr, socklen_t __user *, len)
{
    return get_name(fd, addr, len, false);
}
SYSCALL3(getpeername, int, fd, void __user *, addr, socklen_t __user *, len)
{
    return get_name(fd, addr, len, true);
}

static int set_timeout(u64 *out, const void *val, size_t len)
{
    struct timeval tv;
    if (len < sizeof(tv)) return -EINVAL;
    memcpy(&tv, val, sizeof(tv));
    if (tv.tv_sec < 0 || tv.tv_usec < 0 || tv.tv_usec >= 1000000) return -EDOM;
    if (!tv.tv_sec && !tv.tv_usec) *out = WAIT_FOREVER;
    else if (tv.tv_sec > INT32_MAX) *out = WAIT_FOREVER;
    else *out = (u64)tv.tv_sec * NSEC_PER_SEC + (u64)tv.tv_usec * NSEC_PER_USEC;
    return 0;
}
SYSCALL5(setsockopt, int, fd, int, level, int, opt, const void __user *, uval, socklen_t, len)
{
    u8 val[128] = {0};
    if (len > sizeof(val)) return -EINVAL;
    if (copy_from_user(val, uval, len)) return -EFAULT;
    struct file *f = sock_get(fd);
    if (IS_ERR(f)) return PTR_ERR(f);
    struct socket *s = f->priv;
    int err;
    if (level == SOL_SOCKET && opt == SO_RCVTIMEO) err = set_timeout(&s->rcv_timeout, val, len);
    else if (level == SOL_SOCKET && opt == SO_SNDTIMEO) err = set_timeout(&s->snd_timeout, val, len);
    else err = s->ops->setsockopt ? s->ops->setsockopt(s, level, opt, val, len) : -ENOPROTOOPT;
    file_put(f);
    return err;
}
static int get_option(struct socket *s, int level, int opt, void *val, size_t *len)
{
    int number;
    if (level == SOL_SOCKET && (opt == SO_TYPE || opt == SO_ERROR)) {
        number = opt == SO_TYPE ? s->type : s->error;
        if (opt == SO_ERROR) s->error = 0;
        *len = MIN(*len, sizeof(number));
        memcpy(val, &number, *len);
        return 0;
    }
    if (level == SOL_SOCKET && (opt == SO_RCVTIMEO || opt == SO_SNDTIMEO)) {
        u64 ns = opt == SO_RCVTIMEO ? s->rcv_timeout : s->snd_timeout;
        struct timeval tv = {0};
        if (ns != WAIT_FOREVER)
            tv = (struct timeval){(s64)(ns / NSEC_PER_SEC), (s64)(ns % NSEC_PER_SEC / NSEC_PER_USEC)};
        *len = MIN(*len, sizeof(tv));
        memcpy(val, &tv, *len);
        return 0;
    }
    return s->ops->getsockopt ? s->ops->getsockopt(s, level, opt, val, len) : -ENOPROTOOPT;
}
SYSCALL5(getsockopt, int, fd, int, level, int, opt, void __user *, uval, socklen_t __user *, ulen)
{
    u8 val[128] = {0};
    socklen_t room;
    if (get_user(room, ulen)) return -EFAULT;
    if (room > INT32_MAX) return -EINVAL;
    struct file *f = sock_get(fd);
    if (IS_ERR(f)) return PTR_ERR(f);
    size_t len = MIN((size_t)room, sizeof(val));
    int err = get_option(f->priv, level, opt, val, &len);
    file_put(f);
    if (err) return err;
    len = MIN(len, MIN((size_t)room, sizeof(val)));
    if (copy_to_user(uval, val, len)) return -EFAULT;
    return put_user((socklen_t)len, ulen);
}

static ssize_t sockets_info(void *buf, size_t size, uintptr_t arg)
{
    struct si_socket *rec = buf;
    size_t need = 0;
    struct socket_int *si;
    list_for_each(si, &sockets, node) {
        need += sizeof(*rec);
        if (need > size) continue;
        memset(rec, 0, sizeof(*rec));
        if (si->s.ops->info) si->s.ops->info(&si->s, rec);
        rec->pid = si->pid;
        rec->family = (u16)si->s.family;
        rec->type = (u16)si->s.type;
        rec++;
    }
    return (ssize_t)need;
}
static int socket_init(void) { return sysinfo_register(SYSINFO_SOCKETS, sockets_info); }
INITCALL_FS(socket_init);
