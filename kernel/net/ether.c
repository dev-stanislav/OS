/* Ethernet framing.  Loopback uses the same frames with zero addresses. */
#include "stack.h"

const u8 eth_broadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

int netif_xmit(struct netif *nif, struct pbuf *p)
{
    if (!nif->up || !nif->link) {
        nif->stats.tx_errors++;
        pbuf_free(p);
        return -ENETDOWN;
    }
    if (p->len < ETH_HLEN || p->len > nif->mtu + ETH_HLEN) {
        nif->stats.tx_errors++;
        pbuf_free(p);
        return -EMSGSIZE;
    }
    if (!list_empty(&nif->net->packet_socks)) packet_tap(nif->net, nif, p, PACKET_OUTGOING);
    u32 len = p->len;
    int err = nif->transmit(nif, p);
    if (err) {
        nif->stats.tx_errors++;
    } else {
        nif->stats.tx_packets++;
        nif->stats.tx_bytes += len;
    }
    return err;
}

int ether_output(struct netif *nif, struct pbuf *p, u16 type, const u8 *dst)
{
    struct ethhdr *eth = pbuf_push(p, ETH_HLEN);
    memcpy(eth->dst, dst, 6);
    memcpy(eth->src, nif->mac, 6);
    eth->type_be = htons(type);
    return netif_xmit(nif, p);
}

void ether_input(struct net *net, struct pbuf *p)
{
    struct netif *nif = p->nif;
    if (!nif->up) {
        pbuf_free(p);
        return;
    }
    if (p->len < ETH_HLEN) {
        nif->stats.rx_errors++;
        pbuf_free(p);
        return;
    }
    nif->stats.rx_packets++;
    nif->stats.rx_bytes += p->len;

    const struct ethhdr *eth = (const void *)p->data;
    p->l2 = (u16)(p->data - p->buf);
    p->ethertype = ntohs(eth->type_be);
    if (!memcmp(eth->dst, nif->mac, 6)) p->pkttype = PACKET_HOST;
    else if (!memcmp(eth->dst, eth_broadcast, 6)) p->pkttype = PACKET_BROADCAST;
    else if (eth->dst[0] & 1) p->pkttype = PACKET_MULTICAST;
    else p->pkttype = PACKET_OTHERHOST;
    if (!list_empty(&net->packet_socks)) packet_tap(net, nif, p, p->pkttype);

    bool pulled = pbuf_pull(p, ETH_HLEN);
    if (!pulled || p->pkttype == PACKET_OTHERHOST) pbuf_free(p);
    else if (p->ethertype == ETH_P_IP) ip_input(net, p);
    else if (p->ethertype == ETH_P_ARP && !(nif->features & NIF_LOOPBACK)) arp_input(net, p);
    else pbuf_free(p);
}
