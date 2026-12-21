/* TCP: rings, connection bookkeeping and the socket interface. */
#define LOG_CHANNEL "tcp"
#include <kernel/dev.h>
#include <kernel/mm.h>
#include <kernel/process.h>
#include <minios/tty.h>

#include "tcp.h"

/* --- Rings ------------------------------------------------------------------------- */
#define RING_KMALLOC_MAX (64u * 1024)
static void ring_free_buf(u8 *buf, u32 cap)
{
    if (cap > RING_KMALLOC_MAX) vfree(buf);
    else kfree(buf);
}
bool ring_reserve(struct ring *r, u32 need, u32 keep)
{
    if (need <= r->cap) return true;
    u32 cap = 4096;
    while (cap < need) cap *= 2;
    u8 *buf = cap > RING_KMALLOC_MAX ? vmalloc(cap) : kmalloc(cap);
    if (!buf) return false;
    if (keep) ring_get(r, 0, buf, keep);
    ring_free_buf(r->buf, r->cap);
    r->buf = buf;
    r->cap = cap;
    r->head = 0;
    return true;
}
void ring_put(struct ring *r, u32 offset, const void *src, u32 n)
{
    u32 at = (r->head + offset) & (r->cap - 1), first = MIN(n, r->cap - at);
    memcpy(r->buf + at, src, first);
    memcpy(r->buf, (const u8 *)src + first, n - first);
}
void ring_get(const struct ring *r, u32 offset, void *dst, u32 n)
{
    u32 at = (r->head + offset) & (r->cap - 1), first = MIN(n, r->cap - at);
    memcpy(dst, r->buf + at, first);
    memcpy((u8 *)dst + first, r->buf, n - first);
}
void ring_drop(struct ring *r, u32 n)
{
    if (!n) return;
    r->head = (r->head + n) & (r->cap - 1);
    r->len -= n;
}
void ring_free(struct ring *r)
{
    ring_free_buf(r->buf, r->cap);
    memset(r, 0, sizeof(*r));
}

/* --- Connections ----------------------------------------------------------------------- */
void tcp_init(struct net *net)
{
    list_init(&net->tcp_socks);
    list_init(&net->tcp_dead);
    for (int i = 0; i < TCP_HASH_SIZE; i++) list_init(&net->tcp_hash[i]);
    net->tcp_secret = random_u32();
}
static list_t *bucket(struct net *net, u32 laddr, u16 lport, u32 raddr, u16 rport)
{
    u32 h = net->tcp_secret ^ laddr;
    h = (h ^ (h >> 15)) * 0x85ebca6bu + raddr;
    h = (h ^ (h >> 13)) * 0xc2b2ae35u + ((u32)lport << 16 | rport);
    h = (h ^ (h >> 16)) * 0x9e3779b1u;
    return &net->tcp_hash[h >> 24];
}
void tcp_hash(struct tcp_sock *t)
{
    struct isock *sk = &t->sk;
    list_remove(&t->hash_node);
    list_push_front(bucket(sk->net, sk->laddr_be, sk->lport_be, sk->raddr_be, sk->rport_be),
                    &t->hash_node);
}
static struct tcp_sock *find_exact(struct net *net, u32 laddr, u16 lport, u32 raddr, u16 rport)
{
    struct tcp_sock *t;
    list_for_each(t, bucket(net, laddr, lport, raddr, rport), hash_node)
        if (t->sk.laddr_be == laddr && t->sk.raddr_be == raddr && t->sk.lport_be == lport &&
            t->sk.rport_be == rport)
            return t;
    return NULL;
}
/* The connection, else the listener.  Listeners are hashed without a peer. */
struct tcp_sock *tcp_find(struct net *net, u32 laddr, u16 lport, u32 raddr, u16 rport)
{
    struct tcp_sock *t = raddr ? find_exact(net, laddr, lport, raddr, rport) : NULL;
    if (!t) t = find_exact(net, laddr, lport, 0, 0);
    if (!t) t = find_exact(net, 0, lport, 0, 0);
    return t;
}

struct tcp_sock *tcp_new(struct net *net, struct socket *so)
{
    if (net->tcp_count >= TCP_MAX_SOCKS) return NULL;
    struct tcp_sock *t = kzalloc(sizeof(*t));
    if (!t) return NULL;
    isock_init(&t->sk, so, SK_TCP);
    t->sk.net = net;
    t->state = TCP_CLOSE;
    list_init(&t->hash_node);
    list_init(&t->queue_node);
    list_init(&t->syn_queue);
    list_init(&t->accept_queue);
    net_timer_init(&t->rexmt, tcp_rexmt_timer);
    net_timer_init(&t->delack, tcp_delack_timer);
    net_timer_init(&t->slow, tcp_slow_timer);
    t->keep_idle = 7200;
    t->keep_intvl = 75;
    t->keep_count = 9;
    t->mss = 0xffff;
    t->df = true;
    list_push_back(&net->tcp_socks, &t->sk.node);
    net->tcp_count++;
    return t;
}
void tcp_set_state(struct tcp_sock *t, u32 state) { t->state = state; }

void tcp_unqueue(struct tcp_sock *child)
{
    struct tcp_sock *l = child->listener;
    if (!l) return;
    /* Children wait in the SYN queue until the handshake completes. */
    if (child->state == TCP_SYN_RECV) l->syn_count--;
    else l->accept_count--;
    list_remove(&child->queue_node);
    child->listener = NULL;
}
static void stop_timers(struct tcp_sock *t)
{
    net_timer_stop(&t->rexmt);
    net_timer_stop(&t->delack);
    net_timer_stop(&t->slow);
}
static void bury(struct tcp_sock *t)
{
    if (t->dead) return;
    t->dead = true;
    list_remove(&t->sk.node);
    list_push_back(&t->sk.net->tcp_dead, &t->sk.node);
}
void tcp_done(struct tcp_sock *t, int error)
{
    struct net *net = t->sk.net;
    if (t->state == TCP_TIME_WAIT) net->tcp_timewait--;
    tcp_unqueue(t);
    t->state = TCP_CLOSE;
    stop_timers(t);
    list_remove(&t->hash_node);
    ring_free(&t->snd);
    t->fin_queued = false;
    if (t->sk.so) {
        if (error) t->sk.so->error = error;
        sock_wake(&t->sk);              /* unread data stays readable */
    } else {
        bury(t);
    }
}
void tcp_reap(struct net *net)
{
    struct list_node *node;
    while ((node = list_pop_front(&net->tcp_dead))) {
        struct tcp_sock *t = list_entry(node, struct tcp_sock, sk.node);
        ring_free(&t->snd);
        ring_free(&t->rcv);
        net->tcp_count--;
        kfree(t);
    }
}
void tcp_abort_all(struct net *net)
{
    struct tcp_sock *t, *next;
    list_for_each_safe(t, next, &net->tcp_socks, sk.node)
        if (!t->sk.so) tcp_done(t, 0);
}

void tcp_enter_timewait(struct tcp_sock *t)
{
    struct net *net = t->sk.net;
    if (t->state != TCP_TIME_WAIT) {
        if (net->tcp_timewait >= TCP_MAX_TIMEWAIT) {
            struct tcp_sock *old;
            list_for_each(old, &net->tcp_socks, sk.node)
                if (old->state == TCP_TIME_WAIT) {
                    tcp_done(old, 0);
                    break;
                }
        }
        stop_timers(t);
        tcp_set_state(t, TCP_TIME_WAIT);
        net->tcp_timewait++;
        ring_free(&t->snd);
        if (!t->sk.so) ring_free(&t->rcv);
        t->snd_base = t->snd_nxt = t->snd_una;
        if (t->ack_now) tcp_send_ack(t);
    }
    net_timer_start(net, &t->slow, TCP_TIMEWAIT_NS);
}

/* --- Ports --------------------------------------------------------------------------------- */
static bool bind_conflict(struct isock *sk, u16 port_be)
{
    struct tcp_sock *o;
    list_for_each(o, &sk->net->tcp_socks, sk.node) {
        if (&o->sk == sk || o->sk.lport_be != port_be) continue;
        if (o->sk.ifindex && sk->ifindex && o->sk.ifindex != sk->ifindex) continue;
        if (o->sk.laddr_be && sk->laddr_be && o->sk.laddr_be != sk->laddr_be) continue;
        if (!o->sk.reuse || !sk->reuse || o->state == TCP_LISTEN) return true;
    }
    return false;
}
static bool port_unused(struct isock *sk, u16 port_be)
{
    struct tcp_sock *o;
    list_for_each(o, &sk->net->tcp_socks, sk.node)
        if (&o->sk != sk && o->sk.lport_be == port_be) return false;
    return true;
}
/* For connect() a port may be shared as long as the peer differs. */
static bool port_unconnected(struct isock *sk, u16 port_be)
{
    struct tcp_sock *o;
    if (find_exact(sk->net, sk->laddr_be, port_be, sk->raddr_be, sk->rport_be)) return false;
    list_for_each(o, &sk->net->tcp_socks, sk.node)
        if (&o->sk != sk && o->sk.lport_be == port_be && !o->sk.raddr_be) return false;
    return true;
}

/* --- Socket operations ----------------------------------------------------------------------- */
static struct tcp_sock *tcb(struct socket *s) { return s->sk; }

static int tcp_create(struct socket *s, int protocol)
{
    struct net *net = net_current;
    if (protocol != 0 && protocol != IPPROTO_TCP) return -EPROTONOSUPPORT;
    net_lock(net);
    s->sk = tcp_new(net, s);
    net_unlock(net);
    return s->sk ? 0 : -ENOBUFS;
}
static int tcp_bind(struct socket *s, const struct sockaddr *addr, socklen_t len)
{
    struct tcp_sock *t = tcb(s);
    struct isock *sk = &t->sk;
    u32 ip;
    u16 port;
    int err = sockaddr_in_get(addr, len, &ip, &port);
    if (err) return err;
    if (port && ntohs(port) < 1024 && !capable()) return -EACCES;
    net_lock(sk->net);
    if (t->state != TCP_CLOSE || sk->lport_be) err = -EINVAL;
    else if (ip && !ip_is_local(sk->net, ip)) err = -EADDRNOTAVAIL;
    else {
        sk->laddr_be = ip;
        if (!port) port = ephemeral_port(sk, port_unused);
        if (!port || bind_conflict(sk, port)) {
            err = -EADDRINUSE;
            sk->laddr_be = 0;
        } else {
            sk->lport_be = port;
        }
    }
    net_unlock(sk->net);
    return err;
}
static int tcp_listen(struct socket *s, int backlog)
{
    struct tcp_sock *t = tcb(s), *o;
    struct isock *sk = &t->sk;
    int err = 0;
    net_lock(sk->net);
    if (t->state != TCP_CLOSE && t->state != TCP_LISTEN) {
        err = -EINVAL;
        goto out;
    }
    if (!sk->lport_be) sk->lport_be = ephemeral_port(sk, port_unused);
    if (!sk->lport_be) err = -EADDRINUSE;
    /* With SO_REUSEADDR two sockets can be bound, but only one may listen. */
    list_for_each(o, &sk->net->tcp_socks, sk.node)
        if (o != t && o->state == TCP_LISTEN && o->sk.lport_be == sk->lport_be &&
            (!o->sk.laddr_be || !sk->laddr_be || o->sk.laddr_be == sk->laddr_be))
            err = -EADDRINUSE;
    if (err) goto out;
    t->backlog = CLAMP((u32)MAX(backlog, 1), 1u, TCP_MAX_BACKLOG);
    s->listening = true;
    if (t->state != TCP_LISTEN) {
        sk->raddr_be = sk->rport_be = 0;
        tcp_set_state(t, TCP_LISTEN);
        tcp_hash(t);
    }
out:
    net_unlock(sk->net);
    return err;
}

/* wait_event() that maps an expired SO_*TIMEO to -EAGAIN.  Called with the
 * lock, which is dropped while sleeping. */
#define tcp_wait(t, cond, deadline, flags)                                     \
    ({                                                                         \
        int __err = 0;                                                         \
        if (sock_nonblock(flags) || wait_expired(deadline)) {                  \
            __err = -EAGAIN;                                                   \
        } else {                                                               \
            u64 __left = (deadline) == WAIT_FOREVER ? WAIT_FOREVER             \
                                                    : (deadline) - ktime_ns(); \
            net_unlock((t)->sk.net);                                           \
            __err = wait_event_timeout(&(t)->sk.so->wait, cond, __left);       \
            net_lock((t)->sk.net);                                             \
            if (__err == -ETIMEDOUT) __err = -EAGAIN;                          \
        }                                                                      \
        __err;                                                                 \
    })

static int tcp_accept(struct socket *s, struct socket *child, u32 flags)
{
    struct tcp_sock *t = tcb(s), *c = NULL;
    u64 deadline = wait_deadline(s->rcv_timeout);
    int err = 0;
    net_lock(t->sk.net);
    while (t->state == TCP_LISTEN && list_empty(&t->accept_queue)) {
        err = tcp_wait(t, !list_empty(&t->accept_queue) || t->state != TCP_LISTEN, deadline, flags);
        if (err) break;
    }
    if (!list_empty(&t->accept_queue)) {
        err = 0;
        c = list_first(&t->accept_queue, struct tcp_sock, queue_node);
        tcp_unqueue(c);
        c->sk.so = child;
        c->sk.pid = current_proc->pid;
    } else if (!err) {
        err = -EINVAL;
    }
    if (c) {
        /* The generic layer may have created the child like any other socket. */
        struct tcp_sock *unused = child->sk;
        if (unused) {
            unused->sk.so = NULL;
            tcp_done(unused, 0);
        }
        child->sk = c;
    }
    net_unlock(t->sk.net);
    return err;
}

static bool connecting(const struct tcp_sock *t)
{
    return t->state == TCP_SYN_SENT || t->state == TCP_SYN_RECV;
}
/* A failed connection may be tried again with the same socket. */
static void reinit(struct tcp_sock *t)
{
    ring_free(&t->rcv);
    ring_free(&t->snd);
    t->fin_seen = t->fin_queued = t->recovering = t->probing = t->ack_now = false;
    t->ooo_count = t->unacked_segs = t->dupacks = t->retries = t->max_wnd = 0;
    t->snd_shift = t->rcv_shift = 0;
    t->srtt = t->rttvar = t->rtt_start = 0;
    t->rcv_nxt = t->rcv_adv = 0;
    t->soft_error = 0;
    t->mss = 0xffff;
    t->df = true;
    t->sk.shut_rd = t->sk.shut_wr = false;
}
static int start_connect(struct tcp_sock *t, u32 ip, u16 port)
{
    struct isock *sk = &t->sk;
    struct ip_path path;
    if (t->auto_addr) sk->laddr_be = 0;         /* chosen for a previous attempt */
    if (t->auto_port) sk->lport_be = 0;
    t->auto_addr = t->auto_port = false;
    if (!ip) ip = LOOPBACK_BE;
    if (!port) return -EADDRNOTAVAIL;
    if (!ip_is_unicast(ip) || ip_is_broadcast(sk->net, NULL, ip)) return -ENETUNREACH;
    int err = ip_route(sk->net, ip, sk->laddr_be, sk->ifindex, &path);
    if (err) return err;
    u32 old_laddr = sk->laddr_be;
    u16 old_lport = sk->lport_be;
    sk->laddr_be = path.src_be;
    sk->raddr_be = ip;
    sk->rport_be = port;
    if (!sk->lport_be) {
        sk->lport_be = ephemeral_port(sk, port_unconnected);
        if (!sk->lport_be) err = -EADDRNOTAVAIL;
    } else {
        struct tcp_sock *old = find_exact(sk->net, sk->laddr_be, sk->lport_be, ip, port);
        if (old && old->state == TCP_TIME_WAIT && sk->reuse) tcp_done(old, 0);
        else if (old) err = -EADDRNOTAVAIL;
    }
    if (err) {
        sk->laddr_be = old_laddr;
        sk->lport_be = old_lport;
        sk->raddr_be = sk->rport_be = 0;
        return err;
    }
    reinit(t);
    t->auto_addr = !old_laddr;
    t->auto_port = !old_lport;
    t->rcv_mss = path.nif->mtu - 40;
    tcp_init_send(t);
    sk->so->error = 0;
    tcp_set_state(t, TCP_SYN_SENT);
    tcp_hash(t);
    tcp_send_syn(t);
    return 0;
}
static int tcp_connect(struct socket *s, const struct sockaddr *addr, socklen_t len, u32 flags)
{
    struct tcp_sock *t = tcb(s);
    u32 ip;
    u16 port;
    int err = sockaddr_in_get(addr, len, &ip, &port);
    if (err) return err;
    u64 deadline = wait_deadline(s->snd_timeout);
    net_lock(t->sk.net);
    if (connecting(t)) err = sock_nonblock(flags) ? -EALREADY : 0;
    else if (t->state == TCP_LISTEN) err = -EINVAL;
    else if (t->state != TCP_CLOSE) err = -EISCONN;
    else if (s->error) err = sock_take_error(&t->sk);   /* of the previous attempt */
    else err = start_connect(t, ip, port);
    while (!err && connecting(t)) {
        err = tcp_wait(t, !connecting(t), deadline, flags);
        if (err == -EAGAIN) err = -EINPROGRESS;
    }
    if (!err && t->state == TCP_CLOSE) {
        err = sock_take_error(&t->sk);
        if (!err) err = -ECONNABORTED;
    }
    net_unlock(t->sk.net);
    return err;
}

static void close_write(struct tcp_sock *t)
{
    t->sk.shut_wr = true;
    if (t->state == TCP_ESTABLISHED) tcp_set_state(t, TCP_FIN_WAIT1);
    else if (t->state == TCP_CLOSE_WAIT) tcp_set_state(t, TCP_LAST_ACK);
    else return;
    t->fin_queued = true;
    tcp_output(t);
}
static int tcp_shutdown(struct socket *s, int how)
{
    struct tcp_sock *t = tcb(s);
    int err = 0;
    if (how < SHUT_RD || how > SHUT_RDWR) return -EINVAL;
    net_lock(t->sk.net);
    if (t->state == TCP_LISTEN || t->state == TCP_CLOSE || connecting(t)) err = -ENOTCONN;
    else {
        if (how != SHUT_WR) {
            t->sk.shut_rd = true;
            t->ooo_count = 0;
        }
        if (how != SHUT_RD && !t->sk.shut_wr) close_write(t);
        sock_wake(&t->sk);
    }
    net_unlock(t->sk.net);
    return err;
}
static void tcp_release(struct socket *s)
{
    struct tcp_sock *t = tcb(s);
    if (!t) return;
    struct net *net = t->sk.net;
    net_lock(net);
    s->sk = NULL;
    t->sk.so = NULL;
    switch (t->state) {
    case TCP_LISTEN:
        while (!list_empty(&t->syn_queue))
            tcp_reset(list_first(&t->syn_queue, struct tcp_sock, queue_node), 0);
        while (!list_empty(&t->accept_queue))
            tcp_reset(list_first(&t->accept_queue, struct tcp_sock, queue_node), 0);
        tcp_done(t, 0);
        break;
    case TCP_CLOSE:
    case TCP_SYN_SENT: tcp_done(t, 0); break;
    case TCP_SYN_RECV: tcp_reset(t, 0); break;
    case TCP_TIME_WAIT: ring_free(&t->rcv); break;
    default:
        /* RFC 2525: data that nobody will read must not look delivered. */
        if (t->rcv.len || t->ooo_count) {
            tcp_reset(t, 0);
            break;
        }
        ring_free(&t->rcv);
        net_timer_stop(&t->slow);
        if (!t->sk.shut_wr) close_write(t);
        else if (t->state == TCP_FIN_WAIT2) net_timer_start(net, &t->slow, TCP_FINWAIT2_NS);
        break;
    }
    net_unlock(net);
}

static bool writable(const struct tcp_sock *t)
{
    u32 limit = t->sk.sndbuf;
    return t->snd.len < limit && limit - t->snd.len >= limit / 3;
}
static bool can_send(const struct tcp_sock *t)
{
    return t->state == TCP_ESTABLISHED || t->state == TCP_CLOSE_WAIT;
}
static ssize_t tcp_sendmsg(struct socket *s, struct kmsg *msg, u32 flags)
{
    struct tcp_sock *t = tcb(s);
    u64 deadline = wait_deadline(s->snd_timeout);
    size_t done = 0;
    int err = 0;
    net_lock(t->sk.net);
    while (done < msg->len || !msg->len) {
        if ((err = sock_take_error(&t->sk))) break;
        if (t->sk.shut_wr) {
            err = -EPIPE;
            break;
        }
        if (connecting(t)) {
            if ((err = tcp_wait(t, !connecting(t), deadline, flags))) break;
            continue;
        }
        if (!can_send(t)) {
            err = t->state == TCP_CLOSE && t->sk.raddr_be ? -EPIPE : -ENOTCONN;
            break;
        }
        if (!msg->len) break;
        if (t->snd.len >= t->sk.sndbuf) {
            if ((err = tcp_wait(t, writable(t) || s->error || !can_send(t), deadline, flags))) break;
            continue;
        }
        u32 n = (u32)MIN((size_t)(t->sk.sndbuf - t->snd.len), msg->len - done);
        if (!ring_reserve(&t->snd, t->snd.len + n, t->snd.len)) {
            err = -ENOBUFS;
            break;
        }
        ring_put(&t->snd, t->snd.len, (const u8 *)msg->buf + done, n);
        t->snd.len += n;
        done += n;
        tcp_output(t);
    }
    net_unlock(t->sk.net);
    current_proc->net_tx += done;
    return done ? (ssize_t)done : err;
}

/* Nothing will arrive any more. */
static bool at_end(const struct tcp_sock *t)
{
    return t->sk.shut_rd || (t->state != TCP_ESTABLISHED && t->state != TCP_FIN_WAIT1 &&
                             t->state != TCP_FIN_WAIT2 && !connecting(t));
}
static ssize_t tcp_recvmsg(struct socket *s, struct kmsg *msg, u32 flags)
{
    struct tcp_sock *t = tcb(s);
    u64 deadline = wait_deadline(s->rcv_timeout);
    size_t done = 0;
    int err = 0;
    net_lock(t->sk.net);
    if (t->state == TCP_LISTEN || (t->state == TCP_CLOSE && !t->sk.raddr_be && !s->error)) err = -ENOTCONN;
    while (!err && done < msg->len) {
        /* Peeking does not consume, so it continues behind what was copied. */
        u32 skip = flags & MSG_PEEK ? (u32)done : 0;
        if (t->rcv.len > skip) {
            u32 n = (u32)MIN((size_t)(t->rcv.len - skip), msg->len - done);
            ring_get(&t->rcv, skip, (u8 *)msg->buf + done, n);
            done += n;
            if (flags & MSG_PEEK) continue;
            ring_drop(&t->rcv, n);
            /* Tell a waiting sender as soon as a useful window is open. */
            u32 window = tcp_receive_window(t);
            if (tcp_synchronized(t) && t->state != TCP_TIME_WAIT && !t->fin_seen &&
                SEQ_GEQ(t->rcv_nxt + window, t->rcv_adv + MIN(t->sk.rcvbuf / 2, 2 * t->rcv_mss)))
                tcp_send_ack(t);
            continue;
        }
        if (done && !(flags & MSG_WAITALL)) break;
        if ((err = sock_take_error(&t->sk)) || at_end(t)) break;
        err = tcp_wait(t, t->rcv.len > skip || s->error || at_end(t), deadline, flags);
    }
    net_unlock(t->sk.net);
    if (!(flags & MSG_PEEK)) current_proc->net_rx += done;
    msg->namelen = 0;
    return done ? (ssize_t)done : err;
}

static u32 tcp_poll(struct socket *s, struct poll_table *pt)
{
    struct tcp_sock *t = tcb(s);
    poll_wait(s->file, &s->wait, pt);
    if (t->state == TCP_LISTEN) return list_empty(&t->accept_queue) ? 0 : POLLIN;
    u32 mask = 0;
    if (s->error) mask |= POLLERR | POLLIN | POLLOUT;
    if (connecting(t)) return mask;
    if (t->rcv.len || at_end(t)) mask |= POLLIN;
    if (t->state == TCP_CLOSE) mask |= POLLHUP | POLLOUT;       /* writing fails, but does not block */
    else if (t->sk.shut_wr) mask |= at_end(t) ? POLLHUP : 0;
    else if (writable(t)) mask |= POLLOUT;
    return mask;
}

static int tcp_setsockopt(struct socket *s, int level, int opt, const void *val, size_t len)
{
    struct tcp_sock *t = tcb(s);
    bool keepalive = level == SOL_SOCKET && opt == SO_KEEPALIVE;
    if (level != IPPROTO_TCP && !keepalive) return isock_setsockopt(&t->sk, level, opt, val, len);
    int v, err = 0;
    if (len < sizeof(v)) return -EINVAL;
    memcpy(&v, val, sizeof(v));
    net_lock(t->sk.net);
    if (keepalive) t->keepalive = v != 0;
    else if (opt == TCP_NODELAY) {
        t->nodelay = v != 0;
        tcp_output(t);
    } else if (opt != TCP_KEEPIDLE && opt != TCP_KEEPINTVL && opt != TCP_KEEPCNT) {
        err = -ENOPROTOOPT;
    } else if (v < 1 || v > (opt == TCP_KEEPCNT ? 127 : 32767)) {
        err = -EINVAL;
    } else {
        *(opt == TCP_KEEPIDLE ? &t->keep_idle : opt == TCP_KEEPINTVL ? &t->keep_intvl
                                                                     : &t->keep_count) = (u32)v;
    }
    if (!err && (keepalive || opt != TCP_NODELAY)) tcp_start_keepalive(t);
    net_unlock(t->sk.net);
    return err;
}
static int tcp_getsockopt(struct socket *s, int level, int opt, void *val, size_t *len)
{
    struct tcp_sock *t = tcb(s);
    int v;
    if (level == SOL_SOCKET && opt == SO_KEEPALIVE) v = t->keepalive;
    else if (level != IPPROTO_TCP) return isock_getsockopt(&t->sk, level, opt, val, len);
    else if (opt == TCP_NODELAY) v = t->nodelay;
    else if (opt == TCP_KEEPIDLE) v = (int)t->keep_idle;
    else if (opt == TCP_KEEPINTVL) v = (int)t->keep_intvl;
    else if (opt == TCP_KEEPCNT) v = (int)t->keep_count;
    else return -ENOPROTOOPT;
    if (*len > sizeof(v)) *len = sizeof(v);
    memcpy(val, &v, *len);
    return 0;
}
static int tcp_getname(struct socket *s, struct sockaddr_storage *out, bool peer)
{
    struct tcp_sock *t = tcb(s);
    if (peer && (t->state == TCP_CLOSE || t->state == TCP_SYN_SENT)) return -ENOTCONN;
    return inet_getname(&t->sk, out, peer);
}
static long tcp_ioctl(struct socket *s, u32 cmd, uintptr_t arg)
{
    struct tcp_sock *t = tcb(s);
    if (cmd != FIONREAD) return inet_ioctl(t->sk.net, cmd, arg);
    int n = (int)t->rcv.len;
    return copy_to_user((void __user *)arg, &n, sizeof(n)) ? -EFAULT : 0;
}
static void tcp_info(struct socket *s, struct si_socket *out)
{
    struct tcp_sock *t = tcb(s);
    inet_info(&t->sk, out);
    out->state = t->state;
    out->rx_queued = t->state == TCP_LISTEN ? t->accept_count : t->rcv.len;
    out->tx_queued = t->state == TCP_LISTEN ? t->backlog : t->snd.len;
}

struct proto_ops tcp_proto_ops = {
    .family = AF_INET, .type = SOCK_STREAM, .create = tcp_create, .release = tcp_release,
    .bind = tcp_bind, .listen = tcp_listen, .accept = tcp_accept, .connect = tcp_connect,
    .shutdown = tcp_shutdown, .sendmsg = tcp_sendmsg, .recvmsg = tcp_recvmsg,
    .getname = tcp_getname, .setsockopt = tcp_setsockopt, .getsockopt = tcp_getsockopt,
    .ioctl = tcp_ioctl, .poll = tcp_poll, .info = tcp_info,
};
