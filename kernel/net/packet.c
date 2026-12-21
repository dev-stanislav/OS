/* AF_PACKET: complete frames for tools such as tcpdump and address probing. */
#include <kernel/mm.h>
#include <kernel/process.h>
#include <minios/tty.h>

#include "stack.h"

/* isock.lport_be holds the ETH_P_* protocol, 0 = receive nothing. */
static struct isock *isk(struct socket *s) { return s->sk; }

void packet_tap(struct net *net, struct netif *nif, const struct pbuf *p, u8 pkttype)
{
    const struct ethhdr *eth = (const void *)p->data;
    struct isock *sk;
    /* Loopback frames come back through ether_input(); show them once. */
    if (pkttype == PACKET_OUTGOING && (nif->features & NIF_LOOPBACK)) return;
    list_for_each(sk, &net->packet_socks, node) {
        if (!sk->lport_be || (sk->ifindex && sk->ifindex != nif->index)) continue;
        if (sk->lport_be != htons(ETH_P_ALL) &&
            (sk->lport_be != eth->type_be || pkttype == PACKET_OUTGOING))
            continue;
        struct pbuf *copy = pbuf_clone(p);
        if (!copy) return;
        copy->nif = nif;
        copy->pkttype = pkttype;
        copy->l2 = (u16)(copy->data - copy->buf);
        copy->ethertype = ntohs(eth->type_be);
        copy->src_be = (u32)nif->index;         /* the interface may vanish */
        if (sk->so->type == SOCK_DGRAM && !pbuf_pull(copy, ETH_HLEN)) {
            pbuf_free(copy);
            continue;
        }
        sock_queue(sk, copy);
    }
}

static int packet_create(struct socket *s, int protocol)
{
    if (!capable()) return -EPERM;
    if (protocol < 0 || protocol > 0xffff) return -EPROTONOSUPPORT;
    struct isock *sk = kmalloc(sizeof(*sk));
    if (!sk) return -ENOMEM;
    isock_init(sk, s, SK_PACKET);
    sk->lport_be = (u16)protocol;
    s->sk = sk;
    net_lock(sk->net);
    list_push_back(&sk->net->packet_socks, &sk->node);
    net_unlock(sk->net);
    return 0;
}
static int get_address(const struct sockaddr *addr, socklen_t len, struct sockaddr_ll *out)
{
    if (len < sizeof(*out)) return -EINVAL;
    memcpy(out, addr, sizeof(*out));
    return out->sll_family == AF_PACKET ? 0 : -EAFNOSUPPORT;
}
static int packet_bind(struct socket *s, const struct sockaddr *addr, socklen_t len)
{
    struct isock *sk = isk(s);
    struct sockaddr_ll ll;
    int err = get_address(addr, len, &ll);
    if (err) return err;
    net_lock(sk->net);
    if (ll.sll_ifindex && !netif_by_index(sk->net, ll.sll_ifindex)) err = -ENODEV;
    else {
        if (ll.sll_ifindex) sk->ifindex = ll.sll_ifindex;
        if (ll.sll_protocol) sk->lport_be = ll.sll_protocol;
    }
    net_unlock(sk->net);
    return err;
}

static ssize_t packet_send(struct socket *s, struct kmsg *msg, u32 flags)
{
    struct isock *sk = isk(s);
    struct net *net = sk->net;
    struct sockaddr_ll ll = {.sll_protocol = sk->lport_be};
    bool raw = s->type == SOCK_RAW;
    if (msg->namelen) {
        int err = get_address((const struct sockaddr *)&msg->name, msg->namelen, &ll);
        if (err) return err;
    }
    if (!raw && (ll.sll_halen != 6 || !ll.sll_protocol)) return -EDESTADDRREQ;
    if (msg->len > 0x10000) return -EMSGSIZE;

    net_lock(net);
    ssize_t ret = -ENXIO;
    struct netif *nif = netif_by_index(net, ll.sll_ifindex ? ll.sll_ifindex : sk->ifindex);
    if (!nif) goto out;
    ret = -EMSGSIZE;
    if (msg->len > nif->mtu + (raw ? ETH_HLEN : 0) || (raw && msg->len < ETH_HLEN)) goto out;
    struct pbuf *p = pbuf_alloc((u32)msg->len);
    ret = -ENOBUFS;
    if (!p) goto out;
    memcpy(p->data, msg->buf, msg->len);
    ret = raw ? netif_xmit(nif, p)
              : ether_output(nif, p, ntohs(ll.sll_protocol), ll.sll_addr);
    if (!ret) ret = (ssize_t)msg->len;
out:
    net_unlock(net);
    return ret;
}

static void name_from_packet(struct isock *sk, struct pbuf *p, struct kmsg *msg)
{
    const struct ethhdr *eth = (const void *)(p->buf + p->l2);
    struct sockaddr_ll *ll = (void *)&msg->name;
    memset(ll, 0, sizeof(*ll));
    ll->sll_family = AF_PACKET;
    ll->sll_protocol = htons(p->ethertype);
    ll->sll_ifindex = (int)p->src_be;
    ll->sll_hatype = 1;
    ll->sll_pkttype = p->pkttype;
    ll->sll_halen = 6;
    memcpy(ll->sll_addr, eth->src, 6);
    msg->namelen = sizeof(*ll);
}
static ssize_t packet_recv(struct socket *s, struct kmsg *msg, u32 flags)
{
    return dgram_recv(isk(s), msg, flags, name_from_packet);
}

static void packet_release(struct socket *s)
{
    struct isock *sk = isk(s);
    struct list_node *node;
    if (!sk) return;
    net_lock(sk->net);
    list_remove(&sk->node);
    while ((node = list_pop_front(&sk->rxq))) pbuf_free(list_entry(node, struct pbuf, node));
    net_unlock(sk->net);
    s->sk = NULL;
    kfree(sk);
}
static int packet_getname(struct socket *s, struct sockaddr_storage *out, bool peer)
{
    struct isock *sk = isk(s);
    struct sockaddr_ll *ll = (void *)out;
    if (peer) return -EOPNOTSUPP;
    memset(ll, 0, sizeof(*ll));
    ll->sll_family = AF_PACKET;
    ll->sll_protocol = sk->lport_be;
    ll->sll_ifindex = sk->ifindex;
    net_lock(sk->net);
    struct netif *nif = netif_by_index(sk->net, sk->ifindex);
    if (nif) {
        ll->sll_hatype = 1;
        ll->sll_halen = 6;
        memcpy(ll->sll_addr, nif->mac, 6);
    }
    net_unlock(sk->net);
    return sizeof(*ll);
}
static int packet_setsockopt(struct socket *s, int level, int opt, const void *val, size_t len)
{
    return isock_setsockopt(isk(s), level, opt, val, len);
}
static int packet_getsockopt(struct socket *s, int level, int opt, void *val, size_t *len)
{
    return isock_getsockopt(isk(s), level, opt, val, len);
}
static long packet_ioctl(struct socket *s, u32 cmd, uintptr_t arg)
{
    return inet_ioctl(isk(s)->net, cmd, arg);
}
static void packet_info(struct socket *s, struct si_socket *out)
{
    out->pid = isk(s)->pid;
    out->rx_queued = isk(s)->rxq_bytes;
}

#define PACKET_OPS                                                             \
    .family = AF_PACKET, .create = packet_create, .release = packet_release,   \
    .bind = packet_bind, .sendmsg = packet_send, .recvmsg = packet_recv,       \
    .getname = packet_getname, .setsockopt = packet_setsockopt,                \
    .getsockopt = packet_getsockopt, .ioctl = packet_ioctl, .poll = dgram_poll, \
    .info = packet_info
struct proto_ops packet_dgram_ops = {.type = SOCK_DGRAM, PACKET_OPS};
struct proto_ops packet_raw_ops = {.type = SOCK_RAW, PACKET_OPS};
