/* Address resolution (RFC 826, RFC 1122 2.3.2, conflict defence RFC 5227).
 *
 * An entry is created only when we need it or when somebody asks for our own
 * address; other traffic can merely refresh what is there, so a neighbour can
 * not fill the cache.  A confirmed entry is trusted for a minute, then checked
 * with unicast requests while it stays in use. */
#define LOG_CHANNEL "arp"
#include <kernel/mm.h>

#include "stack.h"

#define ARP_MAX_ENTRIES 128u
#define ARP_MAX_PENDING 8u
#define ARP_RETRY_NS NSEC_PER_SEC
#define ARP_TRIES 4
#define ARP_FRESH_NS (60 * NSEC_PER_SEC)
#define ARP_EXPIRE_NS (600 * NSEC_PER_SEC)
#define ARP_DEFEND_NS (10 * NSEC_PER_SEC)

struct arphdr {
    u16 htype_be, ptype_be;
    u8 hlen, plen;
    u16 op_be;
    u8 smac[6];
    u32 sip_be;
    u8 tmac[6];
    u32 tip_be;
} __packed;
enum { ARP_REQUEST = 1, ARP_REPLY = 2 };

struct arp_entry {
    struct list_node node;      /* most recently used first */
    u32 ip_be;
    u8 mac[6];
    bool known;                 /* mac is valid */
    bool probing;               /* requests are being sent */
    u8 tries;
    u64 confirmed_ns, next_try_ns;
    list_t pending;
    u32 npending;
};

static void arp_send(struct netif *nif, u16 op, const u8 *to, u32 sip_be, const u8 *tmac,
                     u32 tip_be)
{
    struct pbuf *p = pbuf_alloc(ETH_MIN_FRAME - ETH_HLEN);
    if (!p) return;             /* the retry timer covers it */
    memset(p->data, 0, p->len);
    struct arphdr *arp = (void *)p->data;
    arp->htype_be = htons(1);
    arp->ptype_be = htons(ETH_P_IP);
    arp->hlen = 6;
    arp->plen = 4;
    arp->op_be = htons(op);
    memcpy(arp->smac, nif->mac, 6);
    arp->sip_be = sip_be;
    if (tmac) memcpy(arp->tmac, tmac, 6);
    arp->tip_be = tip_be;
    ether_output(nif, p, ETH_P_ARP, to);
}
void arp_announce(struct netif *nif)
{
    if (nif->features & NIF_LOOPBACK) return;
    arp_send(nif, ARP_REQUEST, eth_broadcast, nif->ip_be, NULL, nif->ip_be);
}

static struct arp_entry *find(struct netif *nif, u32 ip_be)
{
    struct arp_entry *e;
    list_for_each(e, &nif->arp, node)
        if (e->ip_be == ip_be) return e;
    return NULL;
}
static void free_entry(struct netif *nif, struct arp_entry *e, int error)
{
    struct list_node *node;
    list_remove(&e->node);
    nif->arp_count--;
    while ((node = list_pop_front(&e->pending))) {
        struct pbuf *p = list_entry(node, struct pbuf, node);
        if (error) ip_deliver_error(nif->net, p->data, p->len, error, 0);
        pbuf_free(p);
    }
    kfree(e);
}
static struct arp_entry *create(struct netif *nif, u32 ip_be)
{
    if (nif->arp_count >= ARP_MAX_ENTRIES)
        free_entry(nif, list_last(&nif->arp, struct arp_entry, node), 0);
    struct arp_entry *e = kzalloc(sizeof(*e));
    if (!e) return NULL;
    e->ip_be = ip_be;
    list_init(&e->pending);
    list_push_front(&nif->arp, &e->node);
    nif->arp_count++;
    return e;
}
void arp_flush(struct netif *nif)
{
    while (!list_empty(&nif->arp))
        free_entry(nif, list_first(&nif->arp, struct arp_entry, node), 0);
}

static void request(struct netif *nif, struct arp_entry *e)
{
    /* Ask the known address first, everybody after two failures. */
    const u8 *to = e->known && e->tries < 2 ? e->mac : eth_broadcast;
    e->probing = true;
    e->tries++;
    e->next_try_ns = ktime_ns() + ARP_RETRY_NS;
    arp_send(nif, ARP_REQUEST, to, nif->ip_be, NULL, e->ip_be);
    if (!net_timer_pending(&nif->net->arp_timer))
        net_timer_start(nif->net, &nif->net->arp_timer, ARP_RETRY_NS);
}
void arp_timer_fn(struct net *net, struct net_timer *t)
{
    struct netif *nif;
    u64 now = ktime_ns(), next = UINT64_MAX;
    list_for_each(nif, &net->netifs, node) {
        struct arp_entry *e, *tmp;
        list_for_each_safe(e, tmp, &nif->arp, node) {
            if (!e->probing) continue;
            if (e->next_try_ns <= now) {
                if (e->tries >= ARP_TRIES) {
                    net->mib.arp_expired++;
                    free_entry(nif, e, EHOSTUNREACH);
                    continue;
                }
                request(nif, e);
            }
            next = MIN(next, e->next_try_ns);
        }
    }
    if (next != UINT64_MAX) net_timer_start(net, t, next > now ? next - now : 1);
}

static void confirm(struct netif *nif, struct arp_entry *e, const u8 *mac)
{
    struct list_node *node;
    memcpy(e->mac, mac, 6);
    e->known = true;
    e->probing = false;
    e->tries = 0;
    e->confirmed_ns = ktime_ns();
    e->npending = 0;
    while ((node = list_pop_front(&e->pending)))
        ether_output(nif, list_entry(node, struct pbuf, node), ETH_P_IP, e->mac);
}

bool arp_lookup(struct netif *nif, u32 ip_be, u8 mac[6])
{
    struct arp_entry *e = find(nif, ip_be);
    if (!e || !e->known) return false;
    memcpy(mac, e->mac, 6);
    return true;
}

int arp_output(struct netif *nif, struct pbuf *p, u32 nexthop_be)
{
    u64 now = ktime_ns();
    struct arp_entry *e = find(nif, nexthop_be);
    if (!e && !(e = create(nif, nexthop_be))) {
        pbuf_free(p);
        return -ENOBUFS;
    }
    list_remove(&e->node);
    list_push_front(&nif->arp, &e->node);
    if (e->known && now - e->confirmed_ns > ARP_EXPIRE_NS && !e->probing) e->known = false;
    if (e->known) {
        if (!e->probing && now - e->confirmed_ns > ARP_FRESH_NS) request(nif, e);
        return ether_output(nif, p, ETH_P_IP, e->mac);
    }
    if (e->npending >= ARP_MAX_PENDING) {       /* keep the newest packets */
        pbuf_free(list_entry(list_pop_front(&e->pending), struct pbuf, node));
        e->npending--;
    }
    list_push_back(&e->pending, &p->node);
    e->npending++;
    if (!e->probing) request(nif, e);
    return 0;
}

void arp_input(struct net *net, struct pbuf *p)
{
    struct netif *nif = p->nif;
    struct arphdr arp;
    if (p->len < sizeof(arp)) goto out;
    memcpy(&arp, p->data, sizeof(arp));
    if (arp.htype_be != htons(1) || arp.ptype_be != htons(ETH_P_IP) || arp.hlen != 6 ||
        arp.plen != 4 || (arp.smac[0] & 1))
        goto out;
    u16 op = ntohs(arp.op_be);
    if ((op != ARP_REQUEST && op != ARP_REPLY) || !nif->ip_be) goto out;
    if (!memcmp(arp.smac, nif->mac, 6)) goto out;       /* our own, reflected */

    if (arp.sip_be == nif->ip_be) {
        /* Somebody else uses our address: defend it, but not in a loop. */
        u64 now = ktime_ns();
        nif->conflicts++;
        if (!nif->conflict_ns || now - nif->conflict_ns > ARP_DEFEND_NS) {
            nif->conflict_ns = now;
            kwarn("%s: address %pI4 is also used by %pM", nif->name, &nif->ip_be, arp.smac);
            arp_announce(nif);
        }
        goto out;
    }
    bool for_us = op == ARP_REQUEST && arp.tip_be == nif->ip_be;
    bool on_link = ip_is_unicast(arp.sip_be) && !((arp.sip_be ^ nif->ip_be) & nif->mask_be) &&
                   !ip_is_broadcast(net, nif, arp.sip_be);
    if (on_link) {              /* false for probes: sender address 0 */
        struct arp_entry *e = find(nif, arp.sip_be);
        if (!e && for_us) e = create(nif, arp.sip_be);
        if (e) confirm(nif, e, arp.smac);
    }
    if (for_us) arp_send(nif, ARP_REPLY, arp.smac, nif->ip_be, arp.smac, arp.sip_be);
out:
    pbuf_free(p);
}
