/* Datagram sockets: UDP, unprivileged ping (SOCK_DGRAM + IPPROTO_ICMP) and
 * raw ICMP/IP sockets. */
#include <kernel/mm.h>
#include <kernel/process.h>
#include <minios/tty.h>

#include "stack.h"

#define UDP_MAX_PAYLOAD (0xffffu - 20 - 8)

static struct isock *isk(struct socket *s) { return s->sk; }

/* --- Receive queue ------------------------------------------------------------------ */
void sock_queue(struct isock *sk, struct pbuf *p)
{
    if (sk->shut_rd || sk->rxq_bytes + pbuf_footprint(p) > sk->rcvbuf) {
        sk->rx_drops++;
        pbuf_free(p);
        return;
    }
    sk->rxq_bytes += pbuf_footprint(p);
    list_push_back(&sk->rxq, &p->node);
    sock_wake(sk);
}
static void flush_rxq(struct isock *sk)
{
    struct list_node *node;
    while ((node = list_pop_front(&sk->rxq))) pbuf_free(list_entry(node, struct pbuf, node));
    sk->rxq_bytes = 0;
}

ssize_t dgram_recv(struct isock *sk, struct kmsg *msg, u32 flags,
                   void (*name)(struct isock *sk, struct pbuf *p, struct kmsg *msg))
{
    struct socket *so = sk->so;
    u64 deadline = wait_deadline(so->rcv_timeout);
    ssize_t ret = 0;
    net_lock(sk->net);
    while (list_empty(&sk->rxq)) {
        if ((ret = sock_take_error(sk)) || sk->shut_rd) goto out;
        ret = -EAGAIN;
        if (sock_nonblock(flags) || wait_expired(deadline)) goto out;
        u64 left = deadline == WAIT_FOREVER ? WAIT_FOREVER : deadline - ktime_ns();
        net_unlock(sk->net);
        ret = wait_event_timeout(&so->wait, !list_empty(&sk->rxq) || so->error || sk->shut_rd, left);
        net_lock(sk->net);
        if (ret == -EINTR) goto out;
    }
    struct pbuf *p = list_first(&sk->rxq, struct pbuf, node);
    size_t n = MIN((size_t)p->len, msg->len);
    memcpy(msg->buf, p->data, n);
    if (n < p->len) msg->out_flags |= MSG_TRUNC;
    ret = flags & MSG_TRUNC ? (ssize_t)p->len : (ssize_t)n;
    name(sk, p, msg);
    if (!(flags & MSG_PEEK)) {
        list_remove(&p->node);
        sk->rxq_bytes -= pbuf_footprint(p);
        current_proc->net_rx += p->len;
        pbuf_free(p);
    }
out:
    net_unlock(sk->net);
    return ret;
}
u32 dgram_poll(struct socket *s, struct poll_table *pt)
{
    struct isock *sk = isk(s);
    poll_wait(s->file, &s->wait, pt);
    u32 mask = POLLOUT;
    if (!list_empty(&sk->rxq) || sk->shut_rd) mask |= POLLIN;
    if (s->error) mask |= POLLERR | POLLIN;
    if (sk->shut_rd && sk->shut_wr) mask |= POLLHUP;
    return mask;
}

/* --- Ports ------------------------------------------------------------------------------ */
static bool same_space(const struct isock *a, const struct isock *b)
{
    return a->kind == b->kind;
}
static bool port_free(struct isock *sk, u16 port_be)
{
    struct isock *o;
    list_for_each(o, &sk->net->dgram_socks, node) {
        if (o == sk || !same_space(o, sk) || o->lport_be != port_be) continue;
        if (o->ifindex && sk->ifindex && o->ifindex != sk->ifindex) continue;
        if (o->laddr_be && sk->laddr_be && o->laddr_be != sk->laddr_be) continue;
        if (!o->reuse || !sk->reuse) return false;
    }
    return true;
}
/* Unlike port_free() refuses ports shared through SO_REUSEADDR. */
static bool port_unused(struct isock *sk, u16 port_be)
{
    struct isock *o;
    list_for_each(o, &sk->net->dgram_socks, node)
        if (o != sk && same_space(o, sk) && o->lport_be == port_be) return false;
    return true;
}
static int autobind(struct isock *sk)
{
    if (sk->lport_be) return 0;
    sk->lport_be = ephemeral_port(sk, port_unused);
    return sk->lport_be ? 0 : -EADDRINUSE;
}

static int dgram_bind(struct socket *s, const struct sockaddr *addr, socklen_t len)
{
    struct isock *sk = isk(s);
    u32 ip;
    u16 port;
    int err = sockaddr_in_get(addr, len, &ip, &port);
    if (err) return err;
    net_lock(sk->net);
    u32 old = sk->laddr_be;
    if (sk->kind != SK_RAW && sk->lport_be) err = -EINVAL;
    else if (ip && !ip_is_local(sk->net, ip) && !ip_is_broadcast(sk->net, NULL, ip) &&
             !ip_is_multicast(ip))
        err = -EADDRNOTAVAIL;
    else if (sk->kind == SK_UDP && port && ntohs(port) < 1024 && !capable()) err = -EACCES;
    else {
        sk->laddr_be = ip;
        if (sk->kind != SK_RAW) {
            if (!port) err = autobind(sk);
            else if (port_free(sk, port)) sk->lport_be = port;
            else err = -EADDRINUSE;
        }
        if (err) sk->laddr_be = old;
    }
    net_unlock(sk->net);
    return err;
}
static int dgram_connect(struct socket *s, const struct sockaddr *addr, socklen_t len, u32 flags)
{
    struct isock *sk = isk(s);
    struct net *net = sk->net;
    u32 ip;
    u16 port;
    if (len >= sizeof(sa_family_t) && addr->sa_family == AF_UNSPEC) {   /* dissolve */
        sk->raddr_be = sk->rport_be = 0;
        return 0;
    }
    int err = sockaddr_in_get(addr, len, &ip, &port);
    if (err) return err;
    if (!ip) ip = LOOPBACK_BE;
    if (sk->kind == SK_UDP && !port) return -EINVAL;
    net_lock(net);
    struct ip_path path;
    err = ip_route(net, ip, sk->laddr_be, sk->ifindex, &path);
    if (!err && ip_is_broadcast(net, NULL, ip) && !sk->broadcast) err = -EACCES;
    if (!err && sk->kind != SK_RAW) err = autobind(sk);
    if (!err) {
        if (!sk->laddr_be) sk->laddr_be = path.src_be;
        sk->raddr_be = ip;
        sk->rport_be = sk->kind == SK_UDP ? port : 0;
        s->error = 0;
    }
    net_unlock(net);
    return err;
}
static int dgram_shutdown(struct socket *s, int how)
{
    struct isock *sk = isk(s);
    if (!sk->raddr_be) return -ENOTCONN;
    if (how == SHUT_RD || how == SHUT_RDWR) sk->shut_rd = true;
    if (how == SHUT_WR || how == SHUT_RDWR) sk->shut_wr = true;
    sock_wake(sk);
    return 0;
}

static int dgram_create(struct socket *s, enum sock_kind kind, list_t *list, u8 proto)
{
    struct isock *sk = kmalloc(sizeof(*sk));
    if (!sk) return -ENOMEM;
    isock_init(sk, s, kind);
    sk->proto = proto;
    s->sk = sk;
    net_lock(sk->net);
    list_push_back(list, &sk->node);
    net_unlock(sk->net);
    return 0;
}
static int udp_create(struct socket *s, int protocol)
{
    struct net *net = net_current;
    if (protocol == 0 || protocol == IPPROTO_UDP)
        return dgram_create(s, SK_UDP, &net->dgram_socks, IPPROTO_UDP);
    if (protocol == IPPROTO_ICMP)
        return dgram_create(s, SK_PING, &net->dgram_socks, IPPROTO_ICMP);
    return -EPROTONOSUPPORT;
}
static int raw_create(struct socket *s, int protocol)
{
    if (!capable()) return -EPERM;
    if (protocol <= 0 || protocol > 255) return -EPROTONOSUPPORT;
    return dgram_create(s, SK_RAW, &net_current->raw_socks, (u8)protocol);
}
static void dgram_release(struct socket *s)
{
    struct isock *sk = isk(s);
    if (!sk) return;
    net_lock(sk->net);
    list_remove(&sk->node);
    flush_rxq(sk);
    net_unlock(sk->net);
    s->sk = NULL;
    kfree(sk);
}

/* --- Sending ---------------------------------------------------------------------------------- */
static ssize_t dgram_send(struct socket *s, struct kmsg *msg, u32 flags)
{
    struct isock *sk = isk(s);
    struct net *net = sk->net;
    u32 dst = sk->raddr_be, header = sk->kind == SK_UDP ? sizeof(struct udphdr) : 0;
    u16 port = sk->rport_be;
    ssize_t ret;
    if (msg->namelen) {
        ret = sockaddr_in_get((const struct sockaddr *)&msg->name, msg->namelen, &dst, &port);
        if (ret) return ret;
        if (!dst) dst = LOOPBACK_BE;
    }
    if (sk->shut_wr) return -EPIPE;
    if (!dst) return -EDESTADDRREQ;
    if (sk->kind == SK_UDP && !port) return -EINVAL;
    if (msg->len > UDP_MAX_PAYLOAD) return -EMSGSIZE;
    if (sk->kind == SK_PING) {
        const struct icmphdr *icmp = msg->buf;
        if (msg->len < sizeof(*icmp)) return -EINVAL;
        if (icmp->type != ICMP_ECHO || icmp->code != 0) return -EPERM;
    }

    net_lock(net);
    struct ip_path path;
    struct pbuf *p;
    if ((ret = sock_take_error(sk))) goto out;
    if ((ret = ip_route(net, dst, sk->laddr_be, sk->ifindex, &path))) goto out;
    ret = -EACCES;
    if (!sk->broadcast && ip_is_broadcast(net, path.nif, dst)) goto out;
    if (sk->kind != SK_RAW && (ret = autobind(sk))) goto out;
    ret = -ENOBUFS;
    if (!(p = pbuf_alloc((u32)msg->len + header))) goto out;

    memcpy(p->data + header, msg->buf, msg->len);
    if (sk->kind == SK_UDP) {
        struct udphdr *udp = (void *)p->data;
        udp->sport_be = sk->lport_be;
        udp->dport_be = port;
        udp->len_be = htons((u16)p->len);
        udp->csum = 0;
        udp->csum = csum_finish(csum_add(csum_pseudo(path.src_be, dst, IPPROTO_UDP, (u16)p->len),
                                         p->data, p->len));
        if (!udp->csum) udp->csum = 0xffff;     /* 0 means "no checksum" */
    } else if (sk->kind == SK_PING) {
        struct icmphdr *icmp = (void *)p->data;
        icmp->echo.id_be = sk->lport_be;
        icmp->csum = 0;
        icmp->csum = csum(icmp, p->len);
    }
    /* Loopback and broadcast replies may arrive before we return. */
    struct ip_info info = {.src_be = path.src_be, .dst_be = dst, .proto = sk->proto,
                           .ttl = sk->ttl, .ifindex = sk->ifindex};
    ret = ip_output(net, p, &info);
    if (!ret) {
        ret = (ssize_t)msg->len;
        current_proc->net_tx += msg->len;
    }
out:
    net_unlock(net);
    return ret;
}

/* --- Delivery ------------------------------------------------------------------------------------ */
static bool matches(const struct isock *sk, enum sock_kind kind, const struct pbuf *p,
                    u16 lport_be, u16 rport_be)
{
    if (sk->kind != kind || sk->lport_be != lport_be) return false;
    if (sk->laddr_be && sk->laddr_be != p->dst_be) return false;
    if (sk->raddr_be && sk->raddr_be != p->src_be) return false;
    if (sk->rport_be && sk->rport_be != rport_be) return false;
    return !sk->ifindex || sk->ifindex == p->nif->index;
}
static int specificity(const struct isock *sk)
{
    return (sk->raddr_be ? 4 : 0) + (sk->laddr_be ? 2 : 0) + (sk->ifindex ? 1 : 0);
}
void udp_input(struct net *net, struct pbuf *p)
{
    const struct udphdr *udp = (const void *)p->data;
    if (p->len < sizeof(*udp)) goto bad;
    u32 len = ntohs(udp->len_be);
    if (len < sizeof(*udp) || len > p->len) goto bad;
    p->len = len;
    if (udp->csum && csum_finish(csum_add(csum_pseudo(p->src_be, p->dst_be, IPPROTO_UDP, (u16)len),
                                          p->data, len)))
        goto bad;

    struct isock *sk, *best = NULL;
    if (p->pkttype != PACKET_HOST) {
        /* Everybody who could be meant gets a copy. */
        list_for_each(sk, &net->dgram_socks, node) {
            /* Bound to a host address: still interested in broadcasts. */
            if (sk->kind != SK_UDP || sk->lport_be != udp->dport_be) continue;
            if (sk->raddr_be && (sk->raddr_be != p->src_be || sk->rport_be != udp->sport_be)) continue;
            if (sk->ifindex && sk->ifindex != p->nif->index) continue;
            if (sk->laddr_be && sk->laddr_be != p->dst_be && sk->laddr_be != p->nif->ip_be) continue;
            struct pbuf *copy = pbuf_clone(p);
            if (!copy) break;
            if (pbuf_pull(copy, sizeof(*udp))) sock_queue(sk, copy);
        }
        pbuf_free(p);
        return;
    }
    list_for_each(sk, &net->dgram_socks, node)
        if (matches(sk, SK_UDP, p, udp->dport_be, udp->sport_be) &&
            (!best || specificity(sk) > specificity(best)))
            best = sk;
    if (!best) {
        net->mib.udp_no_port++;
        icmp_send_error(net, p, ICMP_UNREACH, UNREACH_PORT);
        pbuf_free(p);
        return;
    }
    if (pbuf_pull(p, sizeof(*udp))) sock_queue(best, p);
    return;
bad:
    net->mib.udp_rx_bad++;
    p->nif->stats.rx_errors++;
    pbuf_free(p);
}
/* Errors reach connected sockets only, like everywhere else. */
void udp_error(struct net *net, const struct iphdr *ip, const u8 *l4, int error)
{
    const struct udphdr *udp = (const void *)l4;
    struct isock *sk;
    list_for_each(sk, &net->dgram_socks, node)
        if (sk->kind == SK_UDP && sk->lport_be == udp->sport_be && sk->raddr_be == ip->dst_be &&
            sk->rport_be == udp->dport_be && sk->laddr_be == ip->src_be)
            sock_error(sk, error);
}

void ping_input(struct net *net, struct pbuf *p)
{
    const struct icmphdr *icmp = (const void *)p->data;
    struct isock *sk;
    list_for_each(sk, &net->dgram_socks, node) {
        if (!matches(sk, SK_PING, p, icmp->echo.id_be, 0)) continue;
        struct pbuf *copy = pbuf_clone(p);
        if (copy) sock_queue(sk, copy);
    }
}
void ping_error(struct net *net, const struct iphdr *ip, const u8 *l4, int error)
{
    const struct icmphdr *icmp = (const void *)l4;
    struct isock *sk;
    if (icmp->type != ICMP_ECHO) return;
    list_for_each(sk, &net->dgram_socks, node)
        if (sk->kind == SK_PING && sk->lport_be == icmp->echo.id_be) sock_error(sk, error);
}
/* p->data is the IP header, which raw sockets receive too. */
void raw_input(struct net *net, struct pbuf *p)
{
    const struct iphdr *ip = (const void *)p->data;
    struct isock *sk;
    list_for_each(sk, &net->raw_socks, node) {
        if (sk->proto != ip->proto || (sk->laddr_be && sk->laddr_be != p->dst_be) ||
            (sk->raddr_be && sk->raddr_be != p->src_be) ||
            (sk->ifindex && sk->ifindex != p->nif->index))
            continue;
        struct pbuf *copy = pbuf_clone(p);
        if (copy) sock_queue(sk, copy);
    }
}

/* --- Operations ------------------------------------------------------------------------------------- */
static void name_from_packet(struct isock *sk, struct pbuf *p, struct kmsg *msg)
{
    u16 port = 0;
    if (sk->kind == SK_UDP) port = ((const struct udphdr *)(p->data - sizeof(struct udphdr)))->sport_be;
    msg->namelen = sockaddr_in_put(&msg->name, p->src_be, port);
}
static ssize_t dgram_recvmsg(struct socket *s, struct kmsg *msg, u32 flags)
{
    return dgram_recv(isk(s), msg, flags, name_from_packet);
}
static int dgram_getname(struct socket *s, struct sockaddr_storage *out, bool peer)
{
    return inet_getname(isk(s), out, peer);
}
static int dgram_setsockopt(struct socket *s, int level, int opt, const void *val, size_t len)
{
    return isock_setsockopt(isk(s), level, opt, val, len);
}
static int dgram_getsockopt(struct socket *s, int level, int opt, void *val, size_t *len)
{
    return isock_getsockopt(isk(s), level, opt, val, len);
}
static long dgram_ioctl(struct socket *s, u32 cmd, uintptr_t arg)
{
    struct isock *sk = isk(s);
    if (cmd != FIONREAD) return inet_ioctl(sk->net, cmd, arg);
    int n = list_empty(&sk->rxq) ? 0 : (int)list_first(&sk->rxq, struct pbuf, node)->len;
    return copy_to_user((void __user *)arg, &n, sizeof(n)) ? -EFAULT : 0;
}
static void dgram_info(struct socket *s, struct si_socket *out) { inet_info(isk(s), out); }

#define DGRAM_OPS                                                              \
    .release = dgram_release, .bind = dgram_bind, .connect = dgram_connect,    \
    .shutdown = dgram_shutdown, .sendmsg = dgram_send, .recvmsg = dgram_recvmsg, \
    .getname = dgram_getname, .setsockopt = dgram_setsockopt,                  \
    .getsockopt = dgram_getsockopt, .ioctl = dgram_ioctl, .poll = dgram_poll,  \
    .info = dgram_info
struct proto_ops udp_proto_ops = {.family = AF_INET, .type = SOCK_DGRAM, .create = udp_create,
                                  DGRAM_OPS};
struct proto_ops raw_proto_ops = {.family = AF_INET, .type = SOCK_RAW, .create = raw_create,
                                  DGRAM_OPS};
