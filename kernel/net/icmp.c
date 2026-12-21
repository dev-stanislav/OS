/* ICMP: echo, error generation (RFC 1122 3.2.2) and error delivery. */
#include <kernel/mm.h>

#include "stack.h"

#define ICMP_ERRORS_PER_SECOND 100u
#define ICMP_QUOTE 548u         /* RFC 1812: answer at most 576 bytes */

void icmp_send_error(struct net *net, const struct pbuf *in, u8 type, u8 code)
{
    const struct iphdr *ip = (const void *)(in->buf + in->l3);
    u32 hlen = (ip->ver_ihl & 15) * 4u;
    u32 have = (u32)(in->data - (in->buf + in->l3)) + in->len;  /* from the IP header */
    /* Never answer broadcasts, later fragments or other errors. */
    if (in->pkttype != PACKET_HOST || (ip->frag_be & htons(IP_OFFMASK))) return;
    if (!ip_is_unicast(ip->src_be) || !ip_is_local(net, ip->dst_be)) return;
    if (ip->proto == IPPROTO_ICMP) {
        const struct icmphdr *icmp = (const void *)((const u8 *)ip + hlen);
        if (have < hlen + sizeof(*icmp)) return;
        if (icmp->type != ICMP_ECHO && icmp->type != ICMP_ECHO_REPLY) return;
    }
    if (!ratelimit_ok(&net->icmp_limit, ICMP_ERRORS_PER_SECOND)) return;

    u32 quote = MIN(have, ICMP_QUOTE);
    struct pbuf *p = pbuf_alloc((u32)sizeof(struct icmphdr) + quote);
    if (!p) return;
    struct icmphdr *icmp = (void *)p->data;
    memset(icmp, 0, sizeof(*icmp));
    icmp->type = type;
    icmp->code = code;
    memcpy(icmp + 1, ip, quote);
    icmp->csum = csum(icmp, p->len);
    struct ip_info info = {.src_be = ip->dst_be, .dst_be = ip->src_be, .proto = IPPROTO_ICMP};
    ip_output(net, p, &info);
}

static void echo_reply(struct net *net, struct pbuf *p)
{
    if (p->pkttype != PACKET_HOST || !ip_is_unicast(p->src_be)) return;
    struct pbuf *out = pbuf_alloc(p->len);
    if (!out) return;
    memcpy(out->data, p->data, p->len);
    struct icmphdr *icmp = (void *)out->data;
    icmp->type = ICMP_ECHO_REPLY;
    icmp->csum = 0;
    icmp->csum = csum(icmp, out->len);
    struct ip_info info = {.src_be = p->dst_be, .dst_be = p->src_be, .proto = IPPROTO_ICMP};
    ip_output(net, out, &info);
}

void ip_deliver_error(struct net *net, const u8 *packet, u32 len, int error, u32 mtu)
{
    const struct iphdr *ip = (const void *)packet;
    if (len < sizeof(*ip)) return;
    u32 hlen = (ip->ver_ihl & 15) * 4u;
    if (ip->ver_ihl >> 4 != 4 || hlen < sizeof(*ip) || len < hlen + 8) return;
    if (ip->frag_be & htons(IP_OFFMASK)) return;
    const u8 *l4 = packet + hlen;       /* at least 8 bytes */
    if (ip->proto == IPPROTO_TCP) tcp_error(net, ip, l4, error, mtu);
    else if (ip->proto == IPPROTO_UDP) udp_error(net, ip, l4, error);
    else if (ip->proto == IPPROTO_ICMP) ping_error(net, ip, l4, error);
}

static void handle_error(struct net *net, struct pbuf *p, const struct icmphdr *icmp)
{
    int error = EHOSTUNREACH;
    u32 mtu = 0;
    if (icmp->type == ICMP_UNREACH) {
        switch (icmp->code) {
        case UNREACH_NET: error = ENETUNREACH; break;
        case UNREACH_PROTO: error = ENOPROTOOPT; break;
        case UNREACH_PORT: error = ECONNREFUSED; break;
        case UNREACH_FRAG:
            error = EMSGSIZE;
            mtu = ntohs(icmp->frag.mtu_be);
            if (!mtu) mtu = 576;        /* a router from before RFC 1191 */
            break;
        }
    } else if (icmp->type == ICMP_PARAM_PROBLEM) {
        error = EPROTO;
    }
    ip_deliver_error(net, p->data + sizeof(*icmp), p->len - (u32)sizeof(*icmp), error, mtu);
}

void icmp_input(struct net *net, struct pbuf *p)
{
    const struct icmphdr *icmp = (const void *)p->data;
    if (p->len < sizeof(*icmp) || csum(p->data, p->len) != 0) {
        net->mib.icmp_rx_bad++;
        pbuf_free(p);
        return;
    }
    switch (icmp->type) {
    case ICMP_ECHO: echo_reply(net, p); break;
    case ICMP_ECHO_REPLY: ping_input(net, p); break;
    case ICMP_UNREACH:
    case ICMP_TIME_EXCEEDED:
    case ICMP_PARAM_PROBLEM: handle_error(net, p, icmp); break;
    }
    pbuf_free(p);
}
