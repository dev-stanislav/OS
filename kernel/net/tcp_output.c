/* TCP: building segments, deciding what may be sent, timers. */
#define LOG_CHANNEL "tcp"
#include <kernel/dev.h>

#include "tcp.h"

/* --- Window and MSS --------------------------------------------------------------- */
/* What to announce.  The right edge never moves back, and moves forward only
 * in useful steps (receiver side of silly window avoidance, RFC 1122). */
u32 tcp_receive_window(const struct tcp_sock *t)
{
    u32 free = t->sk.rcvbuf > t->rcv.len ? t->sk.rcvbuf - t->rcv.len : 0;
    u32 promised = SEQ_GT(t->rcv_adv, t->rcv_nxt) ? t->rcv_adv - t->rcv_nxt : 0;
    u32 step = MIN(t->sk.rcvbuf / 2, t->rcv_mss);
    if (free < promised + step) return promised;
    return MIN(free, 0xffffu << t->rcv_shift);
}
void tcp_update_mss(struct tcp_sock *t, u32 mtu)
{
    struct ip_path path;
    if (!mtu) mtu = ip_route(t->sk.net, t->sk.raddr_be, t->sk.laddr_be, t->sk.ifindex, &path)
                        ? 576 : path.nif->mtu;
    mtu = MAX(mtu, TCP_MIN_PMTU);
    u32 mss = mtu - (u32)(sizeof(struct iphdr) + sizeof(struct tcphdr));
    t->mss = MIN(t->mss, mss);
}
u32 tcp_initial_cwnd(const struct tcp_sock *t)  /* RFC 6928 */
{
    return MIN(10 * t->mss, MAX(2 * t->mss, 14600u));
}
void tcp_init_send(struct tcp_sock *t)
{
    t->iss = random_u32();
    t->snd_una = t->snd_nxt = t->snd_max = t->recover = t->iss;
    t->snd_base = t->iss + 1;
    t->rto = TCP_RTO_INIT;
}

/* --- Segments -------------------------------------------------------------------------- */
static int send_segment(struct net *net, struct pbuf *p, const struct ip_info *info)
{
    struct tcphdr *th = (void *)p->data;
    th->csum = 0;
    th->csum = csum_finish(csum_add(csum_pseudo(info->src_be, info->dst_be, IPPROTO_TCP,
                                                (u16)p->len), p->data, p->len));
    return ip_output(net, p, info);
}

static int transmit(struct tcp_sock *t, u32 seq, u32 len, u8 flags)
{
    struct isock *sk = &t->sk;
    u32 optlen = 0;
    u8 opt[8];
    if (flags & TH_SYN) {
        opt[0] = 2, opt[1] = 4, opt[2] = (u8)(t->rcv_mss >> 8), opt[3] = (u8)t->rcv_mss;
        optlen = 4;
        /* Offered in a SYN; confirmed in a SYN-ACK only if the peer did. */
        if (t->state == TCP_SYN_SENT || t->rcv_shift) {
            opt[4] = 1, opt[5] = 3, opt[6] = 3, opt[7] = TCP_WSCALE;
            optlen = 8;
        }
    }
    struct pbuf *p = pbuf_alloc((u32)sizeof(struct tcphdr) + optlen + len);
    if (!p) return -ENOBUFS;

    struct tcphdr *th = (void *)p->data;
    u32 window;
    if (flags & TH_SYN) {
        window = MIN(t->sk.rcvbuf, 0xffffu);    /* never scaled */
        t->rcv_adv = t->rcv_nxt + window;
    } else {
        window = tcp_receive_window(t) >> t->rcv_shift;
        t->rcv_adv = SEQ_MAX(t->rcv_adv, t->rcv_nxt + (window << t->rcv_shift));
    }
    th->sport_be = sk->lport_be;
    th->dport_be = sk->rport_be;
    th->seq_be = htonl(seq);
    th->ack_be = flags & TH_ACK ? htonl(t->rcv_nxt) : 0;
    th->off = (u8)((sizeof(*th) + optlen) / 4 << 4);
    th->flags = flags;
    th->win_be = htons((u16)window);
    th->urg_be = 0;
    memcpy(th + 1, opt, optlen);
    if (len) ring_get(&t->snd, seq - t->snd_base, (u8 *)(th + 1) + optlen, len);
    if (flags & TH_ACK) {
        t->ack_now = false;
        t->unacked_segs = 0;
        net_timer_stop(&t->delack);
    }
    t->last_send_ns = ktime_ns();
    struct ip_info info = {.src_be = sk->laddr_be, .dst_be = sk->raddr_be, .proto = IPPROTO_TCP,
                           .ttl = sk->ttl, .df = t->df, .ifindex = sk->ifindex};
    return send_segment(sk->net, p, &info);
}

void tcp_arm_rexmt(struct tcp_sock *t)
{
    t->probing = false;
    net_timer_start(t->sk.net, &t->rexmt, t->rto);
}
void tcp_send_syn(struct tcp_sock *t)
{
    transmit(t, t->iss, 0, t->state == TCP_SYN_RECV ? TH_SYN | TH_ACK : TH_SYN);
    t->snd_nxt = t->snd_max = t->iss + 1;
    if (!t->retries) {
        t->rtt_seq = t->snd_max;
        t->rtt_start = ktime_ns();
    } else {
        t->rtt_start = 0;       /* Karn: ambiguous after a retransmission */
    }
    tcp_arm_rexmt(t);
}
/* A segment without data carries snd_max, not snd_nxt: after a timeout snd_nxt
 * lies behind what the peer has seen, it would discard the segment as old, and
 * with it the acknowledgement that ends the timeouts of the peer. */
void tcp_send_ack(struct tcp_sock *t)
{
    if (tcp_synchronized(t) || t->state == TCP_SYN_RECV) transmit(t, t->snd_max, 0, TH_ACK);
}

/* Answer a segment that belongs to no connection (RFC 9293, 3.10.7.1). */
void tcp_send_rst_for(struct net *net, const struct pbuf *in, const struct tcphdr *th, u32 seglen)
{
    if ((th->flags & TH_RST) || in->pkttype != PACKET_HOST) return;
    if (!ip_is_unicast(in->src_be) || !ratelimit_ok(&net->rst_limit, 1000)) return;
    struct pbuf *p = pbuf_alloc(sizeof(struct tcphdr));
    if (!p) return;
    struct tcphdr *rst = (void *)p->data;
    memset(rst, 0, sizeof(*rst));
    rst->sport_be = th->dport_be;
    rst->dport_be = th->sport_be;
    rst->off = 5 << 4;
    if (th->flags & TH_ACK) {
        rst->seq_be = th->ack_be;
        rst->flags = TH_RST;
    } else {
        rst->ack_be = htonl(ntohl(th->seq_be) + seglen);
        rst->flags = TH_RST | TH_ACK;
    }
    net->mib.tcp_resets_sent++;
    struct ip_info info = {.src_be = in->dst_be, .dst_be = in->src_be, .proto = IPPROTO_TCP};
    send_segment(net, p, &info);
}
void tcp_reset(struct tcp_sock *t, int error)
{
    if (tcp_synchronized(t) || t->state == TCP_SYN_RECV) {
        t->sk.net->mib.tcp_resets_sent++;
        transmit(t, t->snd_max, 0, TH_RST | TH_ACK);
    }
    tcp_done(t, error);
}

/* --- The send decision --------------------------------------------------------------------- */
static u32 data_end(const struct tcp_sock *t) { return t->snd_base + t->snd.len; }

/* Send [seq, seq+len) and maybe FIN; keeps snd_max and the RTT measurement. */
static int send_data(struct tcp_sock *t, u32 seq, u32 len, bool fin)
{
    u8 flags = TH_ACK;
    if (len && seq + len == data_end(t)) flags |= TH_PSH;
    if (fin) flags |= TH_FIN;
    int err = transmit(t, seq, len, flags);
    if (err == -EMSGSIZE) {     /* the interface MTU was lowered */
        tcp_update_mss(t, 0);
        return err;
    }
    u32 end = seq + len + fin;
    if (SEQ_LT(seq, t->snd_max)) {
        t->sk.net->mib.tcp_retransmits++;
        t->rtt_start = 0;
    } else if (!t->rtt_start) {
        t->rtt_seq = end;
        t->rtt_start = ktime_ns();
    }
    t->snd_max = SEQ_MAX(t->snd_max, end);
    return 0;                   /* a dropped packet is handled as loss */
}
void tcp_retransmit_first(struct tcp_sock *t)
{
    u32 left = SEQ_LT(t->snd_una, data_end(t)) ? data_end(t) - t->snd_una : 0;
    u32 len = MIN(left, t->mss);
    /* Never beyond what has been sent already. */
    len = MIN(len, t->snd_max - t->snd_una);
    bool fin = t->fin_queued && len == left && SEQ_GT(t->snd_max, data_end(t));
    if (len || fin) send_data(t, t->snd_una, len, fin);
}

void tcp_output(struct tcp_sock *t)
{
    if (!tcp_synchronized(t) || t->state == TCP_TIME_WAIT) return;
    u32 end = data_end(t);
    bool idle = t->snd_max == t->snd_una;
    /* After a pause the window no longer reflects the path (RFC 5681 4.1). */
    if (idle && t->srtt && ktime_ns() - t->last_send_ns > t->rto)
        t->cwnd = MIN(t->cwnd, tcp_initial_cwnd(t));

    for (;;) {
        u32 cwnd = t->cwnd;
        if (!t->recovering && t->dupacks) cwnd += MIN(t->dupacks, 2u) * t->mss;     /* RFC 3042 */
        u32 window = MIN(t->snd_wnd, cwnd), sent = t->snd_nxt - t->snd_una;
        u32 usable = window > sent ? window - sent : 0;
        u32 avail = SEQ_LT(t->snd_nxt, end) ? end - t->snd_nxt : 0;
        u32 len = MIN(MIN(avail, usable), t->mss);
        bool fin = t->fin_queued && len == avail && SEQ_LEQ(t->snd_nxt, end);
        bool again = SEQ_LT(t->snd_nxt, t->snd_max);
        bool send = fin;
        if (len == t->mss) send = true;
        else if (len && len == avail)           /* the last, partial segment: Nagle */
            send = send || t->nodelay || again || t->snd_nxt == t->snd_una;
        else if (len)                           /* limited by a window */
            send = send || again || (t->snd_wnd < cwnd && len >= t->max_wnd / 2);
        if (!send) break;
        if (send_data(t, t->snd_nxt, len, fin)) break;
        t->snd_nxt += len + fin;
        if (!net_timer_pending(&t->rexmt) || t->probing) tcp_arm_rexmt(t);
    }
    if (t->ack_now) tcp_send_ack(t);

    /* Nothing in flight, so no ACK will restart us: probe the window. */
    bool waiting = SEQ_LT(t->snd_nxt, end) || (t->fin_queued && SEQ_LEQ(t->snd_nxt, end));
    if (waiting && t->snd_nxt == t->snd_una && !net_timer_pending(&t->rexmt)) {
        t->probing = true;
        t->retries = 0;
        net_timer_start(t->sk.net, &t->rexmt, MAX(t->rto, TCP_RTO_MIN));
    }
}

/* --- Timers -------------------------------------------------------------------------------------- */
static u64 backoff(u64 rto, u32 retries)
{
    for (; retries && rto < TCP_RTO_MAX; retries--) rto *= 2;
    return MIN(rto, TCP_RTO_MAX);
}
static void give_up(struct tcp_sock *t)
{
    tcp_reset(t, t->soft_error ? t->soft_error : ETIMEDOUT);
}
static void window_probe(struct tcp_sock *t)
{
    /* A peer that answers may keep its window closed for as long as it likes. */
    if (t->retries >= (t->sk.so ? TCP_RETRIES : TCP_ORPHAN_RETRIES)) {
        give_up(t);
        return;
    }
    t->retries++;
    if (SEQ_LT(t->snd_nxt, data_end(t))) {
        u32 window = t->snd_wnd > t->snd_nxt - t->snd_una ? t->snd_wnd : 1;
        send_data(t, t->snd_nxt, MIN(MIN(data_end(t) - t->snd_nxt, window), t->mss), false);
    } else if (t->fin_queued) {
        send_data(t, t->snd_nxt, 0, true);
    } else {
        return;
    }
    t->rtt_start = 0;
    t->probing = true;
    net_timer_start(t->sk.net, &t->rexmt, backoff(t->rto, t->retries));
}
void tcp_rexmt_timer(struct net *net, struct net_timer *timer)
{
    struct tcp_sock *t = container_of(timer, struct tcp_sock, rexmt);
    if (t->probing) {
        window_probe(t);
        return;
    }
    u32 limit = t->state == TCP_SYN_SENT ? TCP_SYN_RETRIES
              : t->state == TCP_SYN_RECV ? TCP_SYNACK_RETRIES
              : t->sk.so || t->listener ? TCP_RETRIES : TCP_ORPHAN_RETRIES;
    if (t->retries >= limit) {
        if (t->state == TCP_SYN_SENT) tcp_done(t, t->soft_error ? t->soft_error : ETIMEDOUT);
        else give_up(t);
        return;
    }
    t->retries++;
    t->rtt_start = 0;
    if (!tcp_synchronized(t)) {
        t->rto = MIN(t->rto * 2, TCP_RTO_MAX);
        tcp_send_syn(t);
        return;
    }
    if (t->snd_una == t->snd_max) return;       /* everything was acknowledged */

    if (t->retries == 1) t->ssthresh = MAX(tcp_flight(t) / 2, 2 * t->mss);
    if (t->retries == 3 && t->df) t->df = false;        /* maybe an MTU black hole */
    t->cwnd = t->mss;
    t->recovering = false;
    t->dupacks = 0;
    t->recover = t->snd_max;
    t->rto = MIN(t->rto * 2, TCP_RTO_MAX);
    t->snd_nxt = t->snd_una;                    /* go back, slow start */
    tcp_arm_rexmt(t);
    if (t->snd_wnd) tcp_output(t);
    /* The peer closed its window over data in flight. */
    else tcp_retransmit_first(t);
}
void tcp_delack_timer(struct net *net, struct net_timer *timer)
{
    struct tcp_sock *t = container_of(timer, struct tcp_sock, delack);
    if (t->unacked_segs) tcp_send_ack(t);
}

void tcp_start_keepalive(struct tcp_sock *t)
{
    if (t->state == TCP_TIME_WAIT || (t->state == TCP_FIN_WAIT2 && !t->sk.so)) return;
    t->keep_probes = 0;
    if (t->keepalive && tcp_synchronized(t))
        net_timer_start(t->sk.net, &t->slow, t->keep_idle * NSEC_PER_SEC);
    else net_timer_stop(&t->slow);
}
void tcp_slow_timer(struct net *net, struct net_timer *timer)
{
    struct tcp_sock *t = container_of(timer, struct tcp_sock, slow);
    if (t->state == TCP_TIME_WAIT || !t->sk.so) {       /* 2MSL, or a dead peer in FIN_WAIT2 */
        tcp_done(t, 0);
        return;
    }
    if (!t->keepalive || !tcp_synchronized(t)) return;
    u64 idle = ktime_ns() - t->last_recv_ns, limit = t->keep_idle * NSEC_PER_SEC;
    if (idle < limit) {
        t->keep_probes = 0;
        net_timer_start(net, timer, limit - idle);
        return;
    }
    if (t->keep_probes >= t->keep_count) {
        give_up(t);
        return;
    }
    t->keep_probes++;
    /* An old sequence number makes the peer answer with its state. */
    if (t->snd_una == t->snd_max) transmit(t, t->snd_una - 1, 0, TH_ACK);
    net_timer_start(net, timer, t->keep_intvl * NSEC_PER_SEC);
}
