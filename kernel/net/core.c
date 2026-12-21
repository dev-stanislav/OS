/* Packet buffers, interfaces, the receive queue, timers and the net thread. */
#define LOG_CHANNEL "net"
#include <kernel/dev.h>
#include <kernel/init.h>
#include <kernel/mm.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/sysinfo.h>

#include "stack.h"

#define RXQ_MAX 1024u           /* frames waiting for the net thread */
#define RX_BATCH 64
#define LO_MTU 16384u

/* --- Checksums ----------------------------------------------------------------- */
u32 csum_add(u32 sum, const void *data, size_t n)
{
    const u8 *p = data;
    u64 total = sum;
    for (; n >= 4; n -= 4, p += 4) total += *(const u32 *)p;
    if (n >= 2) total += *(const u16 *)p, p += 2, n -= 2;
    if (n) total += *p;         /* little endian: pads with a zero byte */
    total = (total & 0xffffffff) + (total >> 32);
    total = (total & 0xffffffff) + (total >> 32);
    total = (total & 0xffff) + (total >> 16);
    return (u32)((total & 0xffff) + (total >> 16));
}
u32 csum_pseudo(u32 src_be, u32 dst_be, u8 proto, u16 len)
{
    return (src_be & 0xffff) + (src_be >> 16) + (dst_be & 0xffff) + (dst_be >> 16) +
           htons(proto) + htons(len);
}

/* --- Packet buffers --------------------------------------------------------------- */
struct pbuf *pbuf_alloc(u32 len)
{
    if (len > 0x20000) return NULL;
    struct pbuf *p = kmalloc(sizeof(*p) + PBUF_HEADROOM + len);
    if (!p) return NULL;
    memset(p, 0, sizeof(*p));
    list_init(&p->node);
    p->size = PBUF_HEADROOM + len;
    p->data = p->buf + PBUF_HEADROOM;
    p->len = len;
    return p;
}
void pbuf_free(struct pbuf *p) { kfree(p); }
struct pbuf *pbuf_clone(const struct pbuf *p)
{
    struct pbuf *copy = kmalloc(sizeof(*p) + p->size);
    if (!copy) return NULL;
    u32 offset = (u32)(p->data - p->buf);
    *copy = *p;
    list_init(&copy->node);
    /* The headers in front of the data are part of a received packet. */
    memcpy(copy->buf, p->buf, offset + p->len);
    copy->data = copy->buf + offset;
    return copy;
}
void *pbuf_push(struct pbuf *p, u32 n)
{
    ASSERT((u32)(p->data - p->buf) >= n);
    p->data -= n;
    p->len += n;
    return p->data;
}
bool pbuf_pull(struct pbuf *p, u32 n)
{
    if (p->len < n) return false;
    p->data += n;
    p->len -= n;
    return true;
}

/* --- Locking and timers --------------------------------------------------------------- */
void net_lock(struct net *net) { mutex_lock(&net->lock); }

static void arm_ktimer(struct net *net)
{
    if (list_empty(&net->timers)) return;
    u64 at = list_first(&net->timers, struct net_timer, node)->queued;
    if (net->ktimer_at && net->ktimer_at <= at) return;
    net->ktimer_at = at;
    ktimer_start(&net->ktimer, at);
}
void net_unlock(struct net *net)
{
    tcp_reap(net);
    arm_ktimer(net);
    mutex_unlock(&net->lock);
}
static void ktimer_fired(struct ktimer *t)
{
    struct net *net = container_of(t, struct net, ktimer);
    net->timer_fired = true;
    waitq_wake_all(&net->wait);
}

/* TCP pushes its timers forward with every ACK.  Moving a deadline to a later
 * time therefore only updates the field; when the old position is reached the
 * timer is put back at the right place. */
static void enqueue_timer(struct net *net, struct net_timer *t)
{
    struct list_node *pos = net->timers.prev;
    t->queued = t->deadline;
    while (pos != &net->timers && list_entry(pos, struct net_timer, node)->queued > t->queued)
        pos = pos->prev;
    list_insert_before(pos->next, &t->node);
}
void net_timer_start(struct net *net, struct net_timer *t, u64 delay_ns)
{
    t->deadline = ktime_ns() + delay_ns;
    if (net_timer_pending(t)) {
        if (t->queued <= t->deadline) return;
        list_remove(&t->node);
    }
    enqueue_timer(net, t);
}
void net_timer_stop(struct net_timer *t) { list_remove(&t->node); }

static void run_timers(struct net *net)
{
    u64 now = ktime_ns();
    while (!list_empty(&net->timers)) {
        struct net_timer *t = list_first(&net->timers, struct net_timer, node);
        if (t->queued > now) return;
        list_remove(&t->node);
        if (t->deadline > now) enqueue_timer(net, t);
        else t->fn(net, t);
    }
}

bool ratelimit_ok(struct ratelimit *r, u32 per_second)
{
    u64 now = ktime_ns(), gap = NSEC_PER_SEC / per_second;
    if (!r->last_ns) r->last_ns = now, r->tokens = per_second;
    if (now - r->last_ns >= NSEC_PER_SEC) {
        r->tokens = per_second;
        r->last_ns = now;
    } else {
        while (now - r->last_ns >= gap && r->tokens < per_second) {
            r->last_ns += gap;
            r->tokens++;
        }
        if (r->tokens == per_second) r->last_ns = now;
    }
    if (!r->tokens) return false;
    r->tokens--;
    return true;
}

/* --- Receiving ----------------------------------------------------------------------------- */
void netif_rx(struct netif *nif, struct pbuf *p)
{
    struct net *net = nif->net;
    if (!net || !nif->up) {     /* not registered yet, or administratively down */
        pbuf_free(p);
        return;
    }
    p->nif = nif;
    irqflags_t flags = spin_lock(&net->rx_lock);
    bool drop = net->rxq_len >= RXQ_MAX || net->stopping;
    if (drop) nif->stats.rx_dropped++;
    else {
        list_push_back(&net->rxq, &p->node);
        net->rxq_len++;
    }
    spin_unlock(&net->rx_lock, flags);
    if (drop) pbuf_free(p);
    else waitq_wake_all(&net->wait);
}
static struct pbuf *next_packet(struct net *net)
{
    irqflags_t flags = spin_lock(&net->rx_lock);
    struct list_node *node = list_pop_front(&net->rxq);
    if (node) net->rxq_len--;
    spin_unlock(&net->rx_lock, flags);
    return node ? list_entry(node, struct pbuf, node) : NULL;
}

void netif_set_link(struct netif *nif, bool link)
{
    struct net *net = nif->net;
    if (nif->link == link) return;
    nif->link = link;
    if (!net) return;
    net->link_changed = true;
    waitq_wake_all(&net->wait);
}
static void handle_link_changes(struct net *net)
{
    struct netif *nif;
    net->link_changed = false;
    list_for_each(nif, &net->netifs, node) {
        if (nif->link == nif->link_seen) continue;
        nif->link_seen = nif->link;
        kinfo("%s: link %s", nif->name, nif->link ? "up" : "down");
        if (!nif->link) arp_flush(nif);
        else if (nif->up && nif->ip_be) arp_announce(nif);
    }
    ip_update_routes(net);
}

static bool have_work(struct net *net)
{
    return net->rxq_len || net->timer_fired || net->link_changed || net->stopping;
}
static void net_thread(void *arg)
{
    struct net *net = arg;
    for (;;) {
        wait_event(&net->wait, have_work(net));
        if (net->stopping) break;
        net_lock(net);
        if (net->timer_fired) {
            net->timer_fired = false;
            net->ktimer_at = 0;
            run_timers(net);
        }
        if (net->link_changed) handle_link_changes(net);
        struct pbuf *p;
        for (int i = 0; i < RX_BATCH && (p = next_packet(net)); i++) ether_input(net, p);
        net_unlock(net);
        cond_resched();
    }
    net->stopped = true;
    waitq_wake_all(&net->wait);
}

/* --- Interfaces ------------------------------------------------------------------------------- */
struct netif *netif_by_index(struct net *net, int index)
{
    struct netif *nif;
    list_for_each(nif, &net->netifs, node)
        if (nif->index == index) return nif;
    return NULL;
}
struct netif *netif_find(const char *name)
{
    struct netif *nif;
    list_for_each(nif, &net_current->netifs, node)
        if (!strncmp(nif->name, name, sizeof(nif->name))) return nif;
    return NULL;
}
struct netif *netif_next(struct netif *prev)
{
    struct list_node *next = prev ? prev->node.next : net_current->netifs.next;
    return next == &net_current->netifs ? NULL : list_entry(next, struct netif, node);
}

static int add_netif(struct net *net, struct netif *nif)
{
    struct netif *other;
    if (!nif->mtu) nif->mtu = 1500;
    if (!nif->max_mtu) nif->max_mtu = nif->mtu;
    if (!nif->transmit || nif->mtu > nif->max_mtu) return -EINVAL;
    for (int i = 0; !nif->name[0] && i < 100; i++) {
        char name[sizeof(nif->name)];
        snprintf(name, sizeof(name), "eth%d", i);
        bool used = false;
        list_for_each(other, &net->netifs, node) used |= !strcmp(other->name, name);
        if (!used) strlcpy(nif->name, name, sizeof(nif->name));
    }
    if (!nif->name[0]) return -ENOSPC;
    list_for_each(other, &net->netifs, node)
        if (!strcmp(other->name, nif->name)) return -EEXIST;

    list_init(&nif->arp);
    nif->arp_count = 0;
    nif->up = false;
    nif->link_seen = nif->link;
    nif->ip_be = nif->mask_be = nif->gw_be = nif->dns_be = nif->flags = 0;
    nif->index = ++net->last_index;
    list_push_back(&net->netifs, &nif->node);
    nif->net = net;
    return 0;
}
int netif_register(struct netif *nif)
{
    struct net *net = net_current;
    net_lock(net);
    int err = add_netif(net, nif);
    net_unlock(net);
    if (err) return err;
    kinfo("%s: %pM, %s%s", nif->name, nif->mac, nif->driver ? nif->driver : "?",
          nif->link ? "" : ", no link");
    return 0;
}
void netif_unregister(struct netif *nif)
{
    struct net *net = nif->net;
    struct pbuf *p, *next;
    if (!net) return;
    net_lock(net);
    if (nif->up && nif->stop) nif->stop(nif);
    nif->up = false;
    irqflags_t flags = spin_lock(&net->rx_lock);
    nif->net = NULL;
    list_for_each_safe(p, next, &net->rxq, node) {
        if (p->nif != nif) continue;
        list_remove(&p->node);
        net->rxq_len--;
        pbuf_free(p);
    }
    spin_unlock(&net->rx_lock, flags);
    arp_flush(nif);
    list_remove(&nif->node);
    ip_reass_flush(net);        /* fragments remember their interface */
    ip_update_routes(net);
    net_unlock(net);
}

static bool mask_valid(u32 mask_be)
{
    u32 inverse = ~ntohl(mask_be);
    return (inverse & (inverse + 1)) == 0;
}
int netif_configure(struct netif *nif, const struct netif_config *cfg)
{
    struct net *net = nif->net;
    u32 ip, mask, gw, dns;
    memcpy(&ip, cfg->ipv4, 4);
    memcpy(&mask, cfg->netmask, 4);
    memcpy(&gw, cfg->gateway, 4);
    memcpy(&dns, cfg->dns, 4);
    if (!net) return -ENODEV;
    if (cfg->flags & ~(u32)(NETIF_UP | NETIF_DHCP)) return -EINVAL;
    if (cfg->mtu && (cfg->mtu < 576 || cfg->mtu > nif->max_mtu)) return -EINVAL;

    bool up = cfg->flags & NETIF_UP;
    if (nif->features & NIF_LOOPBACK) {
        /* 127.0.0.1 is fixed; only the state may change. */
        ip = nif->ip_be, mask = nif->mask_be, gw = dns = 0;
    } else if (ip) {
        if (!ip_is_unicast(ip) || ip_is_loopback(ip)) return -EADDRNOTAVAIL;
        if (!mask || !mask_valid(mask)) return -EINVAL;
        u32 host = ~mask & ip;
        if (~mask && (~mask != htonl(1)) && (host == 0 || host == ~mask)) return -EADDRNOTAVAIL;
        if (gw && (!ip_is_unicast(gw) || ((gw ^ ip) & mask) || gw == ip)) return -EINVAL;
    } else if (mask || gw) {
        return -EINVAL;
    }

    net_lock(net);
    int err = 0;
    if (up && !nif->up && nif->open) err = nif->open(nif);
    if (err) {
        net_unlock(net);
        return err;
    }
    if (!up && nif->up && nif->stop) nif->stop(nif);
    bool announce = up && ip && (ip != nif->ip_be || !nif->up);
    if (ip != nif->ip_be || mask != nif->mask_be || !up) arp_flush(nif);
    nif->up = up;
    nif->ip_be = ip;
    nif->mask_be = mask;
    nif->gw_be = gw;
    nif->dns_be = dns;
    nif->flags = cfg->flags;
    if (cfg->mtu) nif->mtu = cfg->mtu;
    ip_update_routes(net);
    if (announce && nif->link) arp_announce(nif);
    net_unlock(net);
    return 0;
}
void netif_get_config(struct netif *nif, struct netif_config *out)
{
    memset(out, 0, sizeof(*out));
    strlcpy(out->name, nif->name, sizeof(out->name));
    memcpy(out->ipv4, &nif->ip_be, 4);
    memcpy(out->netmask, &nif->mask_be, 4);
    memcpy(out->gateway, &nif->gw_be, 4);
    memcpy(out->dns, &nif->dns_be, 4);
    out->flags = (nif->flags & ~(u32)NETIF_UP) | (nif->up ? NETIF_UP : 0);
    out->mtu = nif->mtu;
}

/* --- Loopback ------------------------------------------------------------------------------------ */
static int lo_transmit(struct netif *nif, struct pbuf *p)
{
    netif_rx(nif, p);
    return 0;
}

/* --- Instances --------------------------------------------------------------------------------------- */
int net_init(struct net *net)
{
    memset(net, 0, sizeof(*net));
    mutex_init(&net->lock);
    list_init(&net->rxq);
    waitq_init(&net->wait);
    ktimer_init(&net->ktimer, ktimer_fired);
    list_init(&net->timers);
    list_init(&net->netifs);
    list_init(&net->routes);
    list_init(&net->reass);
    list_init(&net->dgram_socks);
    list_init(&net->raw_socks);
    list_init(&net->packet_socks);
    net_timer_init(&net->arp_timer, arp_timer_fn);
    net_timer_init(&net->reass_timer, ip_reass_timer);
    random_bytes(&net->ip_id, sizeof(net->ip_id));
    tcp_init(net);

    struct netif *lo = &net->lo;
    strlcpy(lo->name, "lo", sizeof(lo->name));
    lo->driver = "loopback";
    lo->mtu = lo->max_mtu = LO_MTU;
    lo->features = NIF_LOOPBACK;
    lo->transmit = lo_transmit;
    lo->link = true;
    int err = add_netif(net, lo);
    if (err) return err;
    lo->up = true;
    lo->flags = NETIF_UP;
    lo->ip_be = LOOPBACK_BE;
    lo->mask_be = htonl(0xff000000);
    ip_update_routes(net);
    struct thread *t = kthread_create("net", net_thread, net);
    if (!t || IS_ERR(t)) return -ENOMEM;
    thread_set_priority(t, SCHED_CLASS_NORMAL, -15);
    return 0;
}
void net_destroy(struct net *net)
{
    struct pbuf *p;
    net->stopping = true;
    waitq_wake_all(&net->wait);
    wait_event(&net->wait, net->stopped);
    while (!list_empty(&net->netifs))
        netif_unregister(list_first(&net->netifs, struct netif, node));
    while ((p = next_packet(net))) pbuf_free(p);
    net_lock(net);
    ip_reass_flush(net);
    ip_update_routes(net);
    /* Connections that outlived their sockets (FIN_WAIT, TIME_WAIT, ...). */
    tcp_abort_all(net);
    list_init(&net->timers);
    net_unlock(net);
    ktimer_cancel(&net->ktimer);
}

static struct net the_net;
struct net *net_current = &the_net;

static ssize_t info_netifs(void *buf, size_t size, uintptr_t arg)
{
    struct net *net = net_current;
    struct si_netif *out = buf;
    struct netif *nif;
    size_t n = 0;
    net_lock(net);
    list_for_each(nif, &net->netifs, node) {
        if ((n + 1) * sizeof(*out) <= size) {
            struct si_netif *si = &out[n];
            memset(si, 0, sizeof(*si));
            strlcpy(si->name, nif->name, sizeof(si->name));
            strlcpy(si->driver, nif->driver ? nif->driver : "", sizeof(si->driver));
            memcpy(si->mac, nif->mac, 6);
            si->up = nif->up;
            si->running = nif->link;
            memcpy(si->ipv4, &nif->ip_be, 4);
            memcpy(si->netmask, &nif->mask_be, 4);
            memcpy(si->gateway, &nif->gw_be, 4);
            memcpy(si->dns, &nif->dns_be, 4);
            si->mtu = nif->mtu;
            si->flags = (nif->features & NIF_LOOPBACK ? 1 : 0) | (nif->flags & NETIF_DHCP ? 2 : 0);
            si->rx_packets = nif->stats.rx_packets;
            si->tx_packets = nif->stats.tx_packets;
            si->rx_bytes = nif->stats.rx_bytes;
            si->tx_bytes = nif->stats.tx_bytes;
            si->rx_errors = nif->stats.rx_errors;
            si->tx_errors = nif->stats.tx_errors;
            si->rx_dropped = nif->stats.rx_dropped;
        }
        n++;
    }
    net_unlock(net);
    return (ssize_t)(n * sizeof(struct si_netif));
}

/* The stack exists before drivers (INIT_DRIVER) register interfaces. */
static int net_core_init(void) { return net_init(&the_net); }
INITCALL_CORE(net_core_init);

static int net_socket_init(void)
{
    struct proto_ops *all[] = {&tcp_proto_ops, &udp_proto_ops, &raw_proto_ops,
                               &packet_dgram_ops, &packet_raw_ops};
    for (size_t i = 0; i < ARRAY_SIZE(all); i++) {
        int err = proto_register(all[i]);
        if (err) return err;
    }
    return sysinfo_register(SYSINFO_NETIFS, info_netifs);
}
INITCALL_NET(net_socket_init);
