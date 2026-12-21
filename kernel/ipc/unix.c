/* AF_UNIX: STREAM, SEQPACKET and DGRAM sockets between local processes.
 *
 * Every socket owns the queue of data sent TO it; a sender waits while the
 * receiver's queue is full.  `struct usock` is reference counted because it
 * outlives its descriptor: peers, blocked senders and backlogs point at it.
 *
 * Passing descriptors can build reference cycles that nobody could ever
 * close (a socket waiting inside its own queue).  A cycle needs a last link
 * whose passed socket already holds something, so it is enough to refuse
 * (-EINVAL) to send an AF_UNIX socket that has undelivered descriptors in its
 * own queue, is listening, or is itself the receiver. */
#include "../fs/internal.h"

#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/socket.h>
#include <kernel/string.h>
#include <minios/tty.h>

#define DEFAULT_BUFFER (256u * 1024)
#define MIN_BUFFER 4096u
#define MAX_BUFFER (4096u * 1024)
#define QUEUED_FILES_MAX 256u   /* undelivered descriptors per receiver */
#define STREAM_PIECE 32768u     /* largest allocation for stream data */
#define NAME_OFFSET offsetof(struct sockaddr_un, sun_path)

/* Rarely used parts of a message. */
struct extra {
    struct file *files[SCM_MAX_FD];
    unsigned nfiles;
    struct sockaddr_un name;    /* DGRAM: sender */
    socklen_t namelen;
};
struct umsg {
    struct list_node node;
    size_t off, len, room;      /* consumed, valid, allocated bytes */
    struct extra *extra;
    char data[];
};
struct usock {
    u32 refcount;
    int type;
    struct socket *sock;        /* NULL before accept and after close */
    struct waitq wait;
    struct usock *peer;         /* reference; DGRAM: default destination */
    list_t clients;             /* DGRAM: sockets connected to this one */
    struct list_node client_node;
    bool connected, listening, closed;
    bool eof;                   /* peer sends no more */
    bool shut_rd, shut_wr;
    int error;                  /* before there is a struct socket */

    list_t queue;
    size_t queued;              /* bytes, including message overhead */
    u32 queued_files;
    size_t rcvbuf, sndbuf;

    list_t backlog;             /* listener: connections to accept */
    struct list_node backlog_node;
    u32 backlog_len, backlog_max;

    struct sockaddr_un name, peer_name;
    socklen_t namelen, peer_namelen;
    struct vnode *vnode;        /* bound to a path */
    struct list_node abstract_node;
    struct ucred cred, peer_cred;
};
static list_t abstract_names = LIST_INIT(abstract_names);
static struct proto_ops unix_ops[3];

static struct usock *US(const struct socket *s) { return s->sk; }
static bool is_unix(const struct socket *s) { return s->family == AF_UNIX; }

static struct ucred my_cred(void)
{
    const struct cred *c = &current_proc->cred;
    return (struct ucred){current_proc->pid, c->euid, c->egid};
}
static struct usock *usock_new(int type)
{
    struct usock *u = kzalloc(sizeof(*u));
    if (!u) return NULL;
    u->refcount = 1;
    u->type = type;
    waitq_init(&u->wait);
    list_init(&u->clients);
    list_init(&u->client_node);
    list_init(&u->queue);
    list_init(&u->backlog);
    list_init(&u->backlog_node);
    list_init(&u->abstract_node);
    u->rcvbuf = u->sndbuf = DEFAULT_BUFFER;
    u->name.sun_family = u->peer_name.sun_family = AF_UNIX;
    u->namelen = u->peer_namelen = NAME_OFFSET;
    u->cred = my_cred();
    return u;
}
static struct usock *usock_get(struct usock *u) { u->refcount++; return u; }
static void usock_put(struct usock *u)
{
    if (!u || --u->refcount) return;
    ASSERT(list_empty(&u->queue) && list_empty(&u->backlog) && !u->peer);
    kfree(u);
}
static void set_error(struct usock *u, int error)
{
    if (u->sock) u->sock->error = error;
    else u->error = error;
}
static int take_error(struct socket *s)
{
    int error = s->error;
    s->error = 0;
    return -error;
}

/* --- Messages ------------------------------------------------------------------ */
/* Messages with descriptors are taken apart by one loop: closing a socket can
 * release another queue, and doing that recursively could be made to exhaust
 * the kernel stack. */
static list_t reap_list = LIST_INIT(reap_list);
static bool reaping;

static void msg_dealloc(struct umsg *m)
{
    if (m->room > STREAM_PIECE) vfree(m);
    else kfree(m);
}
static void msg_free(struct umsg *m)
{
    if (!m->extra || !m->extra->nfiles) {
        kfree(m->extra);
        msg_dealloc(m);
        return;
    }
    list_push_back(&reap_list, &m->node);
    if (reaping) return;
    reaping = true;
    while (!list_empty(&reap_list)) {
        m = list_entry(list_pop_front(&reap_list), struct umsg, node);
        while (m->extra->nfiles) file_put(m->extra->files[--m->extra->nfiles]);
        kfree(m->extra);
        msg_dealloc(m);
    }
    reaping = false;
}
static struct umsg *msg_new(size_t room, bool extra)
{
    /* Big messages need not be physically contiguous. */
    size_t size = sizeof(struct umsg) + room;
    struct umsg *m = room > STREAM_PIECE ? vmalloc(size) : kmalloc(size);
    if (!m) return NULL;
    *m = (struct umsg){.room = room};
    list_init(&m->node);
    if (extra && !(m->extra = kzalloc(sizeof(*m->extra)))) {
        msg_dealloc(m);
        return NULL;
    }
    return m;
}
/* Tiny messages must not make the queue's real memory use unbounded. */
static size_t msg_cost(const struct usock *u, size_t len)
{
    return u->type == SOCK_STREAM ? len : len + sizeof(struct umsg);
}
static void enqueue(struct usock *to, struct umsg *m)
{
    list_push_back(&to->queue, &m->node);
    to->queued += msg_cost(to, m->len);
    if (m->extra) to->queued_files += m->extra->nfiles;
    waitq_wake_all(&to->wait);
}
static void purge(struct usock *u)
{
    list_t doomed = LIST_INIT(doomed);
    while (!list_empty(&u->queue)) list_push_back(&doomed, list_pop_front(&u->queue));
    u->queued = 0;
    u->queued_files = 0;
    while (!list_empty(&doomed))
        msg_free(list_entry(list_pop_front(&doomed), struct umsg, node));
}
/* Wakes everybody who may be waiting for room in u's queue. */
static void wake_writers(struct usock *u)
{
    struct usock *c;
    if (u->type != SOCK_DGRAM) {
        if (u->peer) waitq_wake_all(&u->peer->wait);
        return;
    }
    waitq_wake_all(&u->wait);
    list_for_each(c, &u->clients, client_node) waitq_wake_all(&c->wait);
}
/* A message is admitted as soon as the queue is half empty, so poll() can
 * promise writability without knowing the size of the message. */
static size_t limit(const struct usock *from, const struct usock *to)
{
    return MIN(from->sndbuf, to->rcvbuf);
}
static bool has_room(const struct usock *from, const struct usock *to, size_t cost, unsigned nfiles)
{
    size_t max = limit(from, to);
    if (nfiles && to->queued_files + nfiles > QUEUED_FILES_MAX) return false;
    return to->queued + cost <= max || to->queued <= max / 2;
}
static size_t stream_space(const struct usock *from, const struct usock *to)
{
    size_t max = limit(from, to);
    return to->queued < max ? max - to->queued : 0;
}
static int check_passed_files(const struct kmsg *msg, const struct usock *to)
{
    for (unsigned i = 0; i < msg->nfiles; i++) {
        struct socket *s = socket_from_file(msg->files[i]);
        if (!s || !is_unix(s)) continue;
        if (US(s) == to || US(s)->queued_files || US(s)->listening) return -EINVAL;
    }
    return 0;
}
static void take_files(struct umsg *m, struct kmsg *msg)
{
    memcpy(m->extra->files, msg->files, msg->nfiles * sizeof(msg->files[0]));
    m->extra->nfiles = msg->nfiles;
    msg->nfiles = 0;
}
static bool nonblocking(u32 flags) { return flags & (MSG_DONTWAIT | O_NONBLOCK); }
/* Sleeps until cond; 0, -EAGAIN (non-blocking or timeout) or -EINTR. */
#define sock_wait(q, cond, timeout, flags)                                     \
    ({                                                                         \
        int __e = nonblocking(flags) ? -EAGAIN : wait_event_timeout(q, cond, timeout); \
        __e == -ETIMEDOUT ? -EAGAIN : __e;                                     \
    })

/* --- Names ------------------------------------------------------------------------ */
static int parse_name(const struct sockaddr *addr, socklen_t len, struct sockaddr_un *out)
{
    if (addr->sa_family != AF_UNIX) return -EAFNOSUPPORT;
    if (len <= NAME_OFFSET || len > sizeof(*out)) return -EINVAL;
    memset(out, 0, sizeof(*out));
    memcpy(out, addr, len);
    return 0;
}
static bool is_abstract(const struct sockaddr_un *name) { return !name->sun_path[0]; }
static struct usock *find_abstract(const struct sockaddr_un *name, socklen_t len)
{
    struct usock *u;
    list_for_each(u, &abstract_names, abstract_node)
        if (u->namelen == len && !memcmp(&u->name, name, len)) return u;
    return NULL;
}
/* sun_path need not be terminated when it uses all of its 108 bytes. */
static void path_of(const struct sockaddr_un *name, char path[109])
{
    memcpy(path, name->sun_path, sizeof(name->sun_path));
    path[108] = 0;
}
/* The live socket bound to a name, with a reference, or ERR_PTR. */
static struct usock *find_named(const struct sockaddr *addr, socklen_t len, int type)
{
    struct sockaddr_un name;
    struct usock *u;
    int err = parse_name(addr, len, &name);
    if (err) return ERR_PTR(err);
    if (is_abstract(&name)) {
        u = find_abstract(&name, len);
        if (u) usock_get(u);
    } else {
        char path[109];
        struct path p;
        path_of(&name, path);
        err = path_lookup(path, LOOKUP_FOLLOW, &p);
        if (err) return ERR_PTR(err);
        struct vnode *vn = p.dentry->vnode;
        err = S_ISSOCK(vn->mode) ? vfs_permission(vn, W_OK) : -ECONNREFUSED;
        u = err ? NULL : vn->sock;
        if (u) usock_get(u);
        path_put(&p);
        if (err) return ERR_PTR(err);
    }
    if (!u) return ERR_PTR(-ECONNREFUSED);
    if (u->type == type) return u;
    usock_put(u);
    return ERR_PTR(-EPROTOTYPE);
}
static int unix_bind(struct socket *s, const struct sockaddr *addr, socklen_t len)
{
    struct usock *u = US(s);
    struct sockaddr_un name;
    int err = parse_name(addr, len, &name);
    if (err) return err;
    if (u->namelen > NAME_OFFSET) return -EINVAL;
    if (is_abstract(&name)) {
        if (find_abstract(&name, len)) return -EADDRINUSE;
        list_push_back(&abstract_names, &u->abstract_node);
    } else {
        char path[109];
        struct vnode *vn;
        path_of(&name, path);
        err = vfs_mknod_vnode(path, S_IFSOCK | 0777, 0, &vn);
        if (err) return err == -EEXIST ? -EADDRINUSE : err;
        if (u->namelen > NAME_OFFSET) {         /* lost a race with a thread */
            vnode_put(vn);
            return -EINVAL;
        }
        vn->sock = u;
        u->vnode = vn;
        len = (socklen_t)(NAME_OFFSET + strlen(path) + 1);
        len = MIN(len, (socklen_t)sizeof(name));
    }
    u->name = name;
    u->namelen = len;
    return 0;
}
static int unix_getname(struct socket *s, struct sockaddr_storage *out, bool peer)
{
    struct usock *u = US(s);
    if (peer && !u->connected) return -ENOTCONN;
    memcpy(out, peer ? &u->peer_name : &u->name, sizeof(u->name));
    return (int)(peer ? u->peer_namelen : u->namelen);
}

/* --- Life cycle ---------------------------------------------------------------------- */
static int unix_create(struct socket *s, int protocol)
{
    if (protocol) return -EPROTONOSUPPORT;
    struct usock *u = usock_new(s->type);
    if (!u) return -ENOMEM;
    u->sock = s;
    s->sk = u;
    return 0;
}
/* Learns the other side's identity and holds a reference on it. */
static void link_to(struct usock *u, struct usock *peer)
{
    u->peer = usock_get(peer);
    u->connected = true;
    u->peer_name = peer->name;
    u->peer_namelen = peer->namelen;
    u->peer_cred = peer->cred;
    if (u->type == SOCK_DGRAM) list_push_back(&peer->clients, &u->client_node);
}
/* Drops u->peer; `lost` tells u's owner that the other side went away. */
static void unlink_peer(struct usock *u, int error)
{
    struct usock *peer = u->peer;
    if (!peer) return;
    u->peer = NULL;
    list_remove(&u->client_node);
    if (error) set_error(u, error);
    waitq_wake_all(&u->wait);
    usock_put(peer);
}
/* Ends u: nobody will read its queue again. */
static void usock_close(struct usock *u)
{
    u->closed = true;
    u->sock = NULL;
    list_remove(&u->abstract_node);
    if (u->vnode) {
        u->vnode->sock = NULL;
        vnode_put(u->vnode);
        u->vnode = NULL;
    }
    while (!list_empty(&u->backlog)) {
        struct usock *c = list_entry(list_pop_front(&u->backlog), struct usock, backlog_node);
        u->backlog_len--;
        usock_close(c);         /* embryos have no backlog: one level deep */
    }
    if (u->type == SOCK_DGRAM) {
        while (!list_empty(&u->clients))
            unlink_peer(list_first(&u->clients, struct usock, client_node), ECONNREFUSED);
    } else if (u->peer && u->peer->peer == u) {
        u->peer->eof = true;
        /* Data that was sent but never read is a broken connection. */
        unlink_peer(u->peer, list_empty(&u->queue) ? 0 : ECONNRESET);
    }
    unlink_peer(u, 0);
    waitq_wake_all(&u->wait);
    purge(u);
    usock_put(u);
}
static void unix_release(struct socket *s)
{
    if (s->sk) usock_close(US(s));
}
static int unix_pair(struct socket *a, struct socket *b)
{
    link_to(US(a), US(b));
    link_to(US(b), US(a));
    return 0;
}

/* --- Connections ------------------------------------------------------------------------ */
static int unix_listen(struct socket *s, int backlog)
{
    struct usock *u = US(s);
    if (u->type == SOCK_DGRAM) return -EOPNOTSUPP;
    if (u->connected || u->namelen <= NAME_OFFSET) return -EINVAL;
    u->listening = true;
    u->backlog_max = (u32)backlog;
    u->cred = my_cred();
    waitq_wake_all(&u->wait);
    return 0;
}
static int connect_dgram(struct usock *u, const struct sockaddr *addr, socklen_t len)
{
    if (addr->sa_family == AF_UNSPEC) {
        unlink_peer(u, 0);
        u->connected = false;
        return 0;
    }
    struct usock *to = find_named(addr, len, u->type);
    if (IS_ERR(to)) return (int)PTR_ERR(to);
    int err = to->peer && to->peer != u ? -EPERM : 0;
    if (!err) {
        unlink_peer(u, 0);
        link_to(u, to);
    }
    usock_put(to);
    return err;
}
static int unix_connect(struct socket *s, const struct sockaddr *addr, socklen_t len, u32 flags)
{
    struct usock *u = US(s);
    if (u->type == SOCK_DGRAM) return connect_dgram(u, addr, len);
    if (u->listening) return -EINVAL;
    if (u->connected) return -EISCONN;
    struct usock *l = find_named(addr, len, u->type);
    if (IS_ERR(l)) return (int)PTR_ERR(l);
    int err = l->listening ? 0 : -ECONNREFUSED;
    if (!err && l->backlog_len >= l->backlog_max)
        err = sock_wait(&l->wait, l->closed || l->backlog_len < l->backlog_max,
                        s->snd_timeout, flags);
    if (!err && l->closed) err = -ECONNREFUSED;
    if (!err && u->connected) err = -EISCONN;
    struct usock *server = err ? NULL : usock_new(u->type);
    if (!err && !server) err = -ENOMEM;
    if (!err) {
        /* The connection works at once; accept() only gives it a descriptor. */
        u->cred = my_cred();
        server->name = l->name;
        server->namelen = l->namelen;
        server->cred = l->cred;
        link_to(server, u);
        link_to(u, server);
        list_push_back(&l->backlog, &server->backlog_node);
        l->backlog_len++;
        waitq_wake_all(&l->wait);
    }
    usock_put(l);
    return err;
}
static int unix_accept(struct socket *s, struct socket *child, u32 flags)
{
    struct usock *u = US(s);
    if (!u->listening) return -EINVAL;
    while (list_empty(&u->backlog)) {
        int err = sock_wait(&u->wait, !list_empty(&u->backlog), s->rcv_timeout, flags);
        if (err) return err;
    }
    struct usock *c = list_entry(list_pop_front(&u->backlog), struct usock, backlog_node);
    u->backlog_len--;
    waitq_wake_all(&u->wait);
    if (child->sk) usock_close(US(child));
    child->sk = c;              /* the backlog's reference moves over */
    c->sock = child;
    child->error = c->error;
    return 0;
}
static int unix_shutdown(struct socket *s, int how)
{
    struct usock *u = US(s);
    if (u->type != SOCK_DGRAM && !u->connected) return -ENOTCONN;
    if (how != SHUT_WR) u->shut_rd = true;
    if (how != SHUT_RD) {
        u->shut_wr = true;
        if (u->type != SOCK_DGRAM && u->peer) u->peer->eof = true;
    }
    waitq_wake_all(&u->wait);
    if (u->peer) waitq_wake_all(&u->peer->wait);
    return 0;
}

/* --- Sending -------------------------------------------------------------------------------- */
static bool broken(const struct usock *u) { return u->shut_wr || !u->peer || u->peer->shut_rd; }

static ssize_t send_stream(struct socket *s, struct usock *u, struct kmsg *msg, u32 flags)
{
    size_t done = 0;
    int err = 0;
    if (msg->namelen) return u->connected ? -EISCONN : -EOPNOTSUPP;
    if (!u->connected) return -ENOTCONN;
    if (!msg->len) return msg->nfiles ? -EINVAL : 0;
    while (done < msg->len) {
        if (broken(u)) {
            err = -EPIPE;
            break;
        }
        struct usock *to = u->peer;
        size_t space = stream_space(u, to), left = msg->len - done;
        if (!space || (msg->nfiles && !has_room(u, to, 0, msg->nfiles))) {
            err = sock_wait(&u->wait, broken(u) || (stream_space(u, u->peer) &&
                            (!msg->nfiles || has_room(u, u->peer, 0, msg->nfiles))),
                            s->snd_timeout, flags);
            if (err) break;
            continue;
        }
        if (msg->nfiles && (err = check_passed_files(msg, to))) break;
        size_t part = MIN(MIN(space, left), (size_t)STREAM_PIECE);
        struct umsg *m = list_empty(&to->queue) ? NULL : list_last(&to->queue, struct umsg, node);
        if (m && !m->extra && !msg->nfiles && m->room - m->len) {
            part = MIN(part, m->room - m->len); /* fill up the last buffer */
            memcpy(m->data + m->len, (char *)msg->buf + done, part);
            m->len += part;
            to->queued += part;
            waitq_wake_all(&to->wait);
        } else {
            size_t room = MAX(part, (size_t)512);
            while (!(m = msg_new(room, msg->nfiles)) && room > 512) room /= 2;
            if (!m) {
                err = -ENOMEM;
                break;
            }
            part = MIN(part, room);
            memcpy(m->data, (char *)msg->buf + done, part);
            m->len = part;
            if (msg->nfiles) take_files(m, msg);
            enqueue(to, m);
        }
        done += part;
    }
    return done ? (ssize_t)done : err;
}
static ssize_t send_message(struct socket *s, struct usock *u, struct kmsg *msg, u32 flags)
{
    bool dgram = u->type == SOCK_DGRAM;
    struct usock *to;
    if (s->error) return take_error(s);
    if (u->shut_wr) return -EPIPE;
    if (dgram && msg->namelen) {
        to = find_named((struct sockaddr *)&msg->name, msg->namelen, u->type);
        if (IS_ERR(to)) return PTR_ERR(to);
    } else {
        if (msg->namelen) return u->connected ? -EISCONN : -EOPNOTSUPP;
        if (!u->connected) return -ENOTCONN;
        if (!u->peer) return dgram ? -ECONNREFUSED : -EPIPE;
        to = usock_get(u->peer);
    }
    size_t cost = msg_cost(u, msg->len);
    ssize_t r = cost > limit(u, to) ? -EMSGSIZE : 0;
    if (!r && dgram && to->peer && to->peer != u) r = -EPERM;
    struct umsg *m = r ? NULL : msg_new(msg->len, msg->nfiles || dgram);
    if (!r && !m) r = -ENOMEM;
    if (r) goto out;
    memcpy(m->data, msg->buf, msg->len);
    m->len = msg->len;
    if (dgram) {
        m->extra->name = u->name;
        m->extra->namelen = u->namelen;
    }
    /* Datagram senders wait at the receiver, others get woken by their peer. */
    struct waitq *q = dgram ? &to->wait : &u->wait;
    if (!has_room(u, to, cost, msg->nfiles))
        r = sock_wait(q, to->closed || to->shut_rd || u->shut_wr ||
                      has_room(u, to, cost, msg->nfiles), s->snd_timeout, flags);
    if (!r && to->closed) r = dgram ? -ECONNREFUSED : -EPIPE;
    if (!r && (to->shut_rd || u->shut_wr)) r = -EPIPE;
    if (!r) r = check_passed_files(msg, to);
    if (!r) {
        if (msg->nfiles) take_files(m, msg);
        enqueue(to, m);
        r = (ssize_t)msg->len;
    } else {
        msg_free(m);
    }
out:
    usock_put(to);
    return r;
}
static ssize_t unix_sendmsg(struct socket *s, struct kmsg *msg, u32 flags)
{
    struct usock *u = US(s);
    return u->type == SOCK_STREAM ? send_stream(s, u, msg, flags) : send_message(s, u, msg, flags);
}

/* --- Receiving --------------------------------------------------------------------------------- */
static bool at_eof(const struct usock *u)
{
    return u->shut_rd || u->eof || (u->type != SOCK_DGRAM && u->connected && !u->peer);
}
static bool readable(const struct usock *u) { return !list_empty(&u->queue) || at_eof(u); }

/* 1 = there is a message, 0 = end of file, or an error. */
static int wait_message(struct socket *s, struct usock *u, u32 flags)
{
    if (u->type != SOCK_DGRAM && !u->connected) return u->listening ? -EINVAL : -ENOTCONN;
    while (list_empty(&u->queue)) {
        if (s->error) return take_error(s);
        if (at_eof(u)) return 0;
        int err = sock_wait(&u->wait, readable(u) || s->error, s->rcv_timeout, flags);
        if (err) return err;
    }
    return 1;
}
static void give_files(struct usock *u, struct umsg *m, struct kmsg *msg, bool peek)
{
    if (!m->extra) return;
    memcpy(msg->files, m->extra->files, m->extra->nfiles * sizeof(msg->files[0]));
    msg->nfiles = m->extra->nfiles;
    if (peek) {
        for (unsigned i = 0; i < msg->nfiles; i++) file_get(msg->files[i]);
    } else {
        u->queued_files -= m->extra->nfiles;
        m->extra->nfiles = 0;
    }
}
static ssize_t recv_stream(struct socket *s, struct usock *u, struct kmsg *msg, u32 flags)
{
    bool peek = flags & MSG_PEEK;
    size_t done = 0;
    if (!msg->len) return 0;
    while (done < msg->len) {
        if (done && list_empty(&u->queue) && (!(flags & MSG_WAITALL) || s->error)) break;
        int r = wait_message(s, u, flags);
        if (r <= 0) {
            if (done) break;
            return r;
        }
        struct umsg *m = list_first(&u->queue, struct umsg, node);
        size_t skip = 0;
        if (peek && done) {     /* continue behind what was looked at */
            skip = done;
            while (&m->node != &u->queue && skip >= m->len - m->off) {
                skip -= m->len - m->off;
                m = list_next(m, node);
            }
            if (&m->node == &u->queue) break;
        }
        bool files = m->extra && m->extra->nfiles;
        if (files && done) break;       /* descriptors start a new read */
        size_t part = MIN(msg->len - done, m->len - m->off - skip);
        memcpy((char *)msg->buf + done, m->data + m->off + skip, part);
        done += part;
        if (files) give_files(u, m, msg, peek);
        if (!peek) {
            m->off += part;
            u->queued -= part;
            if (m->off == m->len) {
                list_remove(&m->node);
                msg_free(m);
            }
            wake_writers(u);
        }
        if (files) break;
    }
    return (ssize_t)done;
}
static ssize_t recv_message(struct socket *s, struct usock *u, struct kmsg *msg, u32 flags)
{
    int r = wait_message(s, u, flags);
    if (r <= 0) return r;
    struct umsg *m = list_first(&u->queue, struct umsg, node);
    size_t n = MIN(msg->len, m->len);
    memcpy(msg->buf, m->data, n);
    if (n < m->len) msg->out_flags |= MSG_TRUNC;
    if (u->type == SOCK_DGRAM) {
        memcpy(&msg->name, &m->extra->name, sizeof(m->extra->name));
        msg->namelen = m->extra->namelen;
    }
    give_files(u, m, msg, flags & MSG_PEEK);
    ssize_t result = (ssize_t)(flags & MSG_TRUNC ? m->len : n);
    if (!(flags & MSG_PEEK)) {
        list_remove(&m->node);
        u->queued -= msg_cost(u, m->len);
        msg_free(m);
        wake_writers(u);
    }
    return result;
}
static ssize_t unix_recvmsg(struct socket *s, struct kmsg *msg, u32 flags)
{
    struct usock *u = US(s);
    return u->type == SOCK_STREAM ? recv_stream(s, u, msg, flags) : recv_message(s, u, msg, flags);
}

/* --- The rest --------------------------------------------------------------------------------------- */
static u32 unix_poll(struct socket *s, struct poll_table *pt)
{
    struct usock *u = US(s);
    u32 events = 0;
    poll_wait(s->file, &u->wait, pt);
    if (s->error) events |= POLLERR;
    if (u->listening) return events | (list_empty(&u->backlog) ? 0 : POLLIN);
    if (readable(u)) events |= POLLIN;
    if (u->type == SOCK_DGRAM) {
        if (!u->peer || has_room(u, u->peer, msg_cost(u, 0), 0)) events |= POLLOUT;
        return events;
    }
    if (!u->peer) return events | POLLHUP | POLLOUT;
    if (u->shut_wr && at_eof(u)) events |= POLLHUP;
    if (broken(u)) events |= POLLOUT;           /* write fails without waiting */
    else if (u->type == SOCK_STREAM ? stream_space(u, u->peer) >= 2048
                                    : has_room(u, u->peer, SOCK_MSG_MAX, 0))
        events |= POLLOUT;
    return events;
}
static int unix_setsockopt(struct socket *s, int level, int opt, const void *val, size_t len)
{
    struct usock *u = US(s);
    int n;
    if (level != SOL_SOCKET) return -ENOPROTOOPT;
    if (len < sizeof(n)) return -EINVAL;
    memcpy(&n, val, sizeof(n));
    switch (opt) {
    case SO_SNDBUF: case SO_RCVBUF:
        if (n < 0) return -EINVAL;
        *(opt == SO_SNDBUF ? &u->sndbuf : &u->rcvbuf) = CLAMP((size_t)n, (size_t)MIN_BUFFER,
                                                             (size_t)MAX_BUFFER);
        waitq_wake_all(&u->wait);
        wake_writers(u);
        return 0;
    case SO_REUSEADDR: case SO_KEEPALIVE: case SO_BROADCAST:
        return 0;               /* accepted; nothing to do for local sockets */
    }
    return -ENOPROTOOPT;
}
static int unix_getsockopt(struct socket *s, int level, int opt, void *val, size_t *len)
{
    struct usock *u = US(s);
    int n = 0;
    if (level != SOL_SOCKET) return -ENOPROTOOPT;
    switch (opt) {
    case SO_PEERCRED:
        if (!u->connected) return -ENOTCONN;
        if (*len < sizeof(u->peer_cred)) return -EINVAL;
        *len = sizeof(u->peer_cred);
        memcpy(val, &u->peer_cred, *len);
        return 0;
    case SO_SNDBUF: n = (int)u->sndbuf; break;
    case SO_RCVBUF: n = (int)u->rcvbuf; break;
    case SO_REUSEADDR: case SO_KEEPALIVE: case SO_BROADCAST: break;
    default: return -ENOPROTOOPT;
    }
    *len = MIN(*len, sizeof(n));
    memcpy(val, &n, *len);
    return 0;
}
static long unix_ioctl(struct socket *s, u32 cmd, uintptr_t arg)
{
    struct usock *u = US(s);
    if (cmd != FIONREAD) return -ENOTTY;
    if (u->listening) return -EINVAL;
    struct umsg *m = list_empty(&u->queue) ? NULL : list_first(&u->queue, struct umsg, node);
    int n = u->type == SOCK_STREAM ? (int)u->queued : m ? (int)m->len : 0;
    return put_user(n, (int __user *)arg);
}
static void unix_info(struct socket *s, struct si_socket *out)
{
    struct usock *u = US(s);
    out->state = u->listening ? 10 : u->connected && u->peer ? 1 : 7;   /* as for TCP */
    out->rx_queued = (u32)u->queued;
    out->tx_queued = u->peer ? (u32)u->peer->queued : 0;
}
static int unix_init(void)
{
    static const int types[3] = {SOCK_STREAM, SOCK_DGRAM, SOCK_SEQPACKET};
    for (int i = 0; i < 3; i++) {
        unix_ops[i] = (struct proto_ops){
            .family = AF_UNIX, .type = types[i],
            .create = unix_create, .release = unix_release, .pair = unix_pair,
            .bind = unix_bind, .listen = unix_listen, .accept = unix_accept,
            .connect = unix_connect, .shutdown = unix_shutdown,
            .sendmsg = unix_sendmsg, .recvmsg = unix_recvmsg, .getname = unix_getname,
            .setsockopt = unix_setsockopt, .getsockopt = unix_getsockopt,
            .ioctl = unix_ioctl, .poll = unix_poll, .info = unix_info,
        };
        int err = proto_register(&unix_ops[i]);
        if (err) return err;
    }
    return 0;
}
INITCALL_FS(unix_init);
