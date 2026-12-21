/* IPv4: validation, routing, fragmentation and bounded reassembly.  MiniOS is
 * a host, not a router: packets for other addresses are dropped. */
#define LOG_CHANNEL "ip"
#include <kernel/mm.h>

#include "stack.h"

#define REASS_MAX 16u                   /* partial datagrams */
#define REASS_MAX_BYTES (512u * 1024)
#define REASS_MAX_FRAGS 128u
#define REASS_TIMEOUT_NS (30 * NSEC_PER_SEC)

/* --- Addresses and routes ------------------------------------------------------- */
bool ip_is_local(struct net *net, u32 addr_be)
{
    struct netif *nif;
    if (ip_is_loopback(addr_be)) return true;
    list_for_each(nif, &net->netifs, node)
        if (nif->up && nif->ip_be && nif->ip_be == addr_be) return true;
    return false;
}
static bool directed_broadcast(const struct netif *nif, u32 addr_be)
{
    /* /31 and /32 networks have no broadcast address. */
    if (!nif->ip_be || (nif->features & NIF_LOOPBACK) || ntohl(~nif->mask_be) < 2) return false;
    return addr_be == (nif->ip_be | ~nif->mask_be);
}
bool ip_is_broadcast(struct net *net, struct netif *nif, u32 addr_be)
{
    if (addr_be == IP_BROADCAST_BE) return true;
    if (nif) return directed_broadcast(nif, addr_be);
    list_for_each(nif, &net->netifs, node)
        if (nif->up && directed_broadcast(nif, addr_be)) return true;
    return false;
}

static void add_route(struct net *net, struct netif *nif, u32 dst_be, u32 mask_be, u32 gw_be)
{
    struct route *r = kzalloc(sizeof(*r)), *pos;
    if (!r) {
        kerr("%s: out of memory for a route", nif->name);
        return;
    }
    r->dst_be = dst_be;
    r->mask_be = mask_be;
    r->gw_be = gw_be;
    r->nif = nif;
    /* Longest prefix first; equal prefixes prefer an interface with link. */
    list_for_each(pos, &net->routes, node) {
        if (ntohl(pos->mask_be) < ntohl(mask_be)) break;
        if (pos->mask_be == mask_be && nif->link && !pos->nif->link) break;
    }
    list_insert_before(&pos->node, &r->node);
}
/* The table follows from the interface configuration, so it is rebuilt. */
void ip_update_routes(struct net *net)
{
    struct list_node *node;
    struct netif *nif;
    while ((node = list_pop_front(&net->routes))) kfree(list_entry(node, struct route, node));
    list_for_each(nif, &net->netifs, node) {
        if (!nif->up || !nif->ip_be) continue;
        add_route(net, nif, nif->ip_be & nif->mask_be, nif->mask_be, 0);
        if (nif->gw_be) add_route(net, nif, 0, 0, nif->gw_be);
    }
}
static struct route *lookup(struct net *net, u32 dst_be)
{
    struct route *r;
    list_for_each(r, &net->routes, node)
        if (!((dst_be ^ r->dst_be) & r->mask_be)) return r;
    return NULL;
}

int ip_route(struct net *net, u32 dst_be, u32 src_be, int ifindex, struct ip_path *out)
{
    struct netif *nif = NULL;
    if (!dst_be) return -EADDRNOTAVAIL;
    out->nexthop_be = dst_be;
    if (ip_is_local(net, dst_be)) {
        out->nif = &net->lo;
        out->src_be = src_be ? src_be : dst_be;
        return net->lo.up ? 0 : -ENETDOWN;
    }
    bool everybody = dst_be == IP_BROADCAST_BE || ip_is_multicast(dst_be);
    if (ifindex) {
        nif = netif_by_index(net, ifindex);
        if (!nif) return -ENODEV;
        if (!nif->up) return -ENETDOWN;
        if (!everybody && (!nif->ip_be || ((dst_be ^ nif->ip_be) & nif->mask_be))) {
            if (!nif->gw_be) return -ENETUNREACH;
            out->nexthop_be = nif->gw_be;
        }
    } else {
        struct route *r = lookup(net, dst_be);
        if (r) {
            nif = r->nif;
            if (r->gw_be && !everybody) out->nexthop_be = r->gw_be;
        } else if (everybody) {
            struct netif *n;
            list_for_each(n, &net->netifs, node)
                if (!nif && n->up && !(n->features & NIF_LOOPBACK)) nif = n;
        }
        if (!nif) return -ENETUNREACH;
    }
    out->nif = nif;
    out->src_be = src_be ? src_be : nif->ip_be;
    if (ip_is_loopback(out->src_be) && !(nif->features & NIF_LOOPBACK)) return -EADDRNOTAVAIL;
    /* Only configuration protocols speak without an address. */
    if (!out->src_be && dst_be != IP_BROADCAST_BE) return -EADDRNOTAVAIL;
    return 0;
}

/* --- Output ------------------------------------------------------------------------ */
static int send_one(struct net *net, struct pbuf *p, const struct ip_info *info,
                    const struct ip_path *path, u16 id, u16 frag)
{
    struct netif *nif = path->nif;
    struct iphdr *ip = pbuf_push(p, sizeof(*ip));
    ip->ver_ihl = 0x45;
    ip->tos = info->tos;
    ip->len_be = htons((u16)p->len);
    ip->id_be = htons(id);
    ip->frag_be = htons(frag);
    ip->ttl = info->ttl ? info->ttl : IP_DEFAULT_TTL;
    ip->proto = info->proto;
    ip->csum = 0;
    ip->src_be = path->src_be;
    ip->dst_be = info->dst_be;
    ip->csum = csum(ip, sizeof(*ip));

    if (nif->features & NIF_LOOPBACK) return ether_output(nif, p, ETH_P_IP, nif->mac);
    if (ip_is_broadcast(net, nif, info->dst_be))
        return ether_output(nif, p, ETH_P_IP, eth_broadcast);
    if (ip_is_multicast(info->dst_be)) {
        u32 group = ntohl(info->dst_be);
        u8 mac[6] = {1, 0, 0x5e, (group >> 16) & 0x7f, (u8)(group >> 8), (u8)group};
        return ether_output(nif, p, ETH_P_IP, mac);
    }
    return arp_output(nif, p, path->nexthop_be);
}

int ip_output(struct net *net, struct pbuf *p, const struct ip_info *info)
{
    struct ip_path path;
    int err = ip_route(net, info->dst_be, info->src_be, info->ifindex, &path);
    u32 room = err ? 0 : path.nif->mtu - (u32)sizeof(struct iphdr);
    if (!err && p->len > 0xffff - sizeof(struct iphdr)) err = -EMSGSIZE;
    if (!err && p->len > room && info->df) err = -EMSGSIZE;
    if (err) {
        pbuf_free(p);
        return err;
    }
    u16 id = net->ip_id++;
    if (p->len <= room) return send_one(net, p, info, &path, id, info->df ? IP_DF : 0);

    room &= ~7u;                /* offsets count 8-byte units */
    for (u32 offset = 0; offset < p->len && !err; offset += room) {
        u32 n = MIN(room, p->len - offset);
        struct pbuf *f = pbuf_alloc(n);
        if (!f) {
            err = -ENOBUFS;
            break;
        }
        memcpy(f->data, p->data + offset, n);
        net->mib.frag_tx++;
        err = send_one(net, f, info, &path, id,
                       (u16)(offset / 8 | (offset + n < p->len ? IP_MF : 0)));
    }
    pbuf_free(p);
    return err;
}

/* --- Reassembly ---------------------------------------------------------------------
 * Fragments wait as they arrived, sorted by offset.  Overlapping ones are only
 * used by attacks, so they discard the whole datagram (RFC 5722 reasoning). */
struct reass {
    struct list_node node;
    u32 src_be, dst_be;
    u16 id_be;
    u8 proto;
    u64 deadline;
    list_t frags;
    u32 nfrags, bytes;          /* footprint */
    u32 have, total;            /* payload; total 0 = last one not seen */
};
static u32 frag_offset(const struct pbuf *p)
{
    const struct iphdr *ip = (const void *)(p->buf + p->l3);
    return (ntohs(ip->frag_be) & IP_OFFMASK) * 8u;
}
static void reass_free(struct net *net, struct reass *r)
{
    struct list_node *node;
    while ((node = list_pop_front(&r->frags))) pbuf_free(list_entry(node, struct pbuf, node));
    list_remove(&r->node);
    net->reass_count--;
    net->reass_bytes -= r->bytes;
    kfree(r);
}
void ip_reass_flush(struct net *net)
{
    while (!list_empty(&net->reass))
        reass_free(net, list_first(&net->reass, struct reass, node));
}
void ip_reass_timer(struct net *net, struct net_timer *t)
{
    u64 now = ktime_ns();
    while (!list_empty(&net->reass)) {
        struct reass *r = list_first(&net->reass, struct reass, node);
        if (r->deadline > now) {
            net_timer_start(net, t, r->deadline - now);
            return;
        }
        net->mib.frag_timeout++;
        if (!list_empty(&r->frags)) {
            struct pbuf *first = list_first(&r->frags, struct pbuf, node);
            if (frag_offset(first) == 0) icmp_send_error(net, first, ICMP_TIME_EXCEEDED, 1);
        }
        reass_free(net, r);
    }
}

static struct pbuf *join(struct reass *r)
{
    struct pbuf *f, *first = list_first(&r->frags, struct pbuf, node);
    const struct iphdr *ip = (const void *)(first->buf + first->l3);
    u32 hlen = (ip->ver_ihl & 15) * 4u;
    if (hlen + r->total > 0xffff) return NULL;
    struct pbuf *p = pbuf_alloc(hlen + r->total);
    if (!p) return NULL;
    memcpy(p->data, ip, hlen);
    list_for_each(f, &r->frags, node) memcpy(p->data + hlen + frag_offset(f), f->data, f->len);
    struct iphdr *out = (void *)p->data;
    out->len_be = htons((u16)p->len);
    out->frag_be = 0;
    out->csum = 0;
    out->csum = csum(out, hlen);
    p->nif = first->nif;
    p->pkttype = first->pkttype;
    p->ethertype = first->ethertype;
    p->l2 = p->l3 = (u16)(p->data - p->buf);
    return p;
}

/* p->data is the payload of a fragment.  Consumes it; returns the complete
 * datagram (starting with its IP header) or NULL. */
static struct pbuf *reassemble(struct net *net, struct pbuf *p)
{
    const struct iphdr *ip = (const void *)(p->buf + p->l3);
    bool more = ntohs(ip->frag_be) & IP_MF;
    u32 start = frag_offset(p), end = start + p->len;
    struct reass *r;
    net->mib.frag_rx++;
    if (p->len == 0 || end > 0xffff - 20 || (more && (p->len & 7))) goto drop;

    list_for_each(r, &net->reass, node)
        if (r->src_be == ip->src_be && r->dst_be == ip->dst_be && r->id_be == ip->id_be &&
            r->proto == ip->proto)
            goto found;
    r = kzalloc(sizeof(*r));
    if (!r) goto drop;
    r->src_be = ip->src_be;
    r->dst_be = ip->dst_be;
    r->id_be = ip->id_be;
    r->proto = ip->proto;
    r->deadline = ktime_ns() + REASS_TIMEOUT_NS;
    list_init(&r->frags);
    list_push_back(&net->reass, &r->node);
    net->reass_count++;
    if (!net_timer_pending(&net->reass_timer))
        net_timer_start(net, &net->reass_timer, REASS_TIMEOUT_NS);
found:;
    struct pbuf *pos;
    list_for_each(pos, &r->frags, node) {
        u32 s = frag_offset(pos), e = s + pos->len;
        if (s == start && e == end) goto drop;          /* duplicate */
        if (s < end && start < e) goto bad;
        if (s > start) break;
    }
    if ((!more && r->total && r->total != end) || (r->total && end > r->total)) goto bad;
    if (!more) {
        if (!list_empty(&r->frags)) {
            struct pbuf *last = list_last(&r->frags, struct pbuf, node);
            if (frag_offset(last) + last->len > end) goto bad;
        }
        r->total = end;
    }
    if (++r->nfrags > REASS_MAX_FRAGS) goto bad;
    list_insert_before(&pos->node, &p->node);
    r->have += p->len;
    r->bytes += pbuf_footprint(p);
    net->reass_bytes += pbuf_footprint(p);
    if (r->total && r->have == r->total) {
        struct pbuf *whole = join(r);
        if (whole) net->mib.frag_ok++;
        reass_free(net, r);
        return whole;
    }
    while (net->reass_count > REASS_MAX || net->reass_bytes > REASS_MAX_BYTES)
        reass_free(net, list_first(&net->reass, struct reass, node));
    return NULL;
bad:
    reass_free(net, r);
drop:
    pbuf_free(p);
    return NULL;
}

/* --- Input ----------------------------------------------------------------------------- */
/* Source routing lets a sender choose the return path; nobody needs it. */
static bool has_source_route(const u8 *opt, u32 n)
{
    for (u32 i = 0; i < n;) {
        if (opt[i] == 0) return false;
        if (opt[i] == 1) {
            i++;
            continue;
        }
        if (opt[i] == 131 || opt[i] == 137) return true;
        if (i + 1 >= n || opt[i + 1] < 2) return true;  /* malformed */
        i += opt[i + 1];
    }
    return false;
}

static void deliver(struct net *net, struct pbuf *p)
{
    const struct iphdr *ip = (const void *)p->data;
    p->src_be = ip->src_be;
    p->dst_be = ip->dst_be;
    if (!list_empty(&net->raw_socks)) raw_input(net, p);
    u8 proto = ip->proto;
    if (!pbuf_pull(p, (ip->ver_ihl & 15) * 4u)) {
        pbuf_free(p);
        return;
    }
    if (proto == IPPROTO_TCP) tcp_input(net, p);
    else if (proto == IPPROTO_UDP) udp_input(net, p);
    else if (proto == IPPROTO_ICMP) icmp_input(net, p);
    else {
        icmp_send_error(net, p, ICMP_UNREACH, UNREACH_PROTO);
        pbuf_free(p);
    }
}

/* An interface without an address must be able to receive the answer to its
 * DHCP request, which many servers send to the offered address. */
static bool is_dhcp_answer(const struct netif *nif, const struct pbuf *p, u32 hlen)
{
    const struct iphdr *ip = (const void *)p->data;
    if (nif->ip_be || ip->proto != IPPROTO_UDP || (ip->frag_be & htons(IP_OFFMASK))) return false;
    if (p->len < hlen + sizeof(struct udphdr)) return false;
    return ((const struct udphdr *)(p->data + hlen))->dport_be == htons(68);
}

void ip_input(struct net *net, struct pbuf *p)
{
    struct netif *nif = p->nif;
    const struct iphdr *ip = (const void *)p->data;
    if (p->len < sizeof(*ip)) goto bad;
    u32 hlen = (ip->ver_ihl & 15) * 4u, total = ntohs(ip->len_be);
    if (ip->ver_ihl >> 4 != 4 || hlen < sizeof(*ip) || total < hlen || total > p->len) goto bad;
    if (csum(ip, hlen) != 0) goto bad;
    p->len = total;             /* short frames are padded */
    p->l3 = (u16)(p->data - p->buf);
    if (hlen > sizeof(*ip) && has_source_route(p->data + sizeof(*ip), hlen - sizeof(*ip)))
        goto bad;

    /* A source must be a host; loopback addresses never come from outside. */
    bool lo = nif->features & NIF_LOOPBACK;
    if (ip->src_be && !ip_is_unicast(ip->src_be)) goto bad;
    if (!lo && (ip_is_loopback(ip->src_be) || ip_is_loopback(ip->dst_be))) goto bad;
    if (ip_is_broadcast(net, nif, ip->src_be)) goto bad;

    bool everybody = ip_is_broadcast(net, nif, ip->dst_be) || ip_is_multicast(ip->dst_be);
    if (!everybody && !ip_is_local(net, ip->dst_be) && !is_dhcp_answer(nif, p, hlen)) {
        net->mib.ip_rx_foreign++;
        pbuf_free(p);
        return;
    }
    if (!everybody && p->pkttype != PACKET_HOST && ip_is_local(net, ip->dst_be)) goto bad;
    if (everybody && p->pkttype == PACKET_HOST) p->pkttype = PACKET_BROADCAST;

    if (ip->frag_be & htons(IP_MF | IP_OFFMASK)) {
        if (!pbuf_pull(p, hlen)) goto bad;
        p = reassemble(net, p);
        if (!p) return;
    }
    deliver(net, p);
    return;
bad:
    net->mib.ip_rx_bad++;
    nif->stats.rx_errors++;
    pbuf_free(p);
}
