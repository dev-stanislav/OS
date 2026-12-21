/* TCP: segment arrival (RFC 9293 section 3.10.7 in order). */
#define LOG_CHANNEL "tcp"
#include <kernel/dev.h>

#include "tcp.h"

struct options {
    u32 mss;                    /* 0 = absent */
    int wscale;                 /* -1 = absent */
};
struct segment {
    struct pbuf *p;             /* data = payload */
    const struct tcphdr *th;
    u32 seq, ack, window;       /* window as sent, unscaled */
    u8 flags;
    struct options opt;
};
static u32 seg_len(const struct segment *s)
{
    return s->p->len + !!(s->flags & TH_SYN) + !!(s->flags & TH_FIN);
}

static void parse_options(const u8 *o, u32 n, struct options *out)
{
    out->mss = 0;
    out->wscale = -1;
    for (u32 i = 0; i < n;) {
        if (o[i] == 0) return;
        if (o[i] == 1) {
            i++;
            continue;
        }
        if (i + 1 >= n || o[i + 1] < 2 || o[i + 1] > n - i) return;
        if (o[i] == 2 && o[i + 1] == 4) out->mss = (u32)o[i + 2] << 8 | o[i + 3];
        if (o[i] == 3 && o[i + 1] == 3) out->wscale = MIN(o[i + 2], 14);
        i += o[i + 1];
    }
}
static void apply_syn_options(struct tcp_sock *t, const struct options *opt)
{
    u32 peer = opt->mss ? opt->mss : TCP_DEFAULT_MSS;
    t->mss = MAX(MIN(peer, 65495u), TCP_MIN_MSS);
    tcp_update_mss(t, 0);
    if (opt->wscale >= 0) {
        t->snd_shift = (u8)opt->wscale;
        t->rcv_shift = TCP_WSCALE;
    } else {
        t->snd_shift = t->rcv_shift = 0;
    }
    t->cwnd = tcp_initial_cwnd(t);
    t->ssthresh = 0x7fffffff;
}

/* A segment that is suspicious but may be honest: repeat our state (RFC 5961).
 * The limit per connection keeps this from becoming a side channel. */
static void challenge(struct tcp_sock *t)
{
    if (!ratelimit_ok(&t->challenge, 10)) return;
    t->sk.net->mib.tcp_challenge_acks++;
    tcp_send_ack(t);
}

/* --- Round trip time (RFC 6298) ------------------------------------------------------ */
static void update_rto(struct tcp_sock *t)
{
    if (!t->srtt) return;
    t->rto = CLAMP(t->srtt + MAX(4 * t->rttvar, NSEC_PER_SEC / HZ), TCP_RTO_MIN, TCP_RTO_MAX);
}
static void rtt_sample(struct tcp_sock *t, u64 rtt)
{
    if (!rtt) rtt = 1;
    if (!t->srtt) {
        t->srtt = rtt;
        t->rttvar = rtt / 2;
    } else {
        u64 delta = rtt > t->srtt ? rtt - t->srtt : t->srtt - rtt;
        t->rttvar = t->rttvar - t->rttvar / 4 + delta / 4;
        t->srtt = t->srtt - t->srtt / 8 + rtt / 8;
    }
    update_rto(t);
}

/* --- Acknowledgements ------------------------------------------------------------------- */
static void duplicate_ack(struct tcp_sock *t)
{
    t->dupacks++;
    if (t->recovering) {
        t->cwnd += t->mss;              /* another packet has left the network */
    } else if (t->dupacks == 3 && SEQ_GT(t->snd_una, t->recover)) {
        t->ssthresh = MAX(tcp_flight(t) / 2, 2 * t->mss);
        t->recover = t->snd_max;
        t->recovering = true;
        t->sk.net->mib.tcp_fast_retransmits++;
        tcp_retransmit_first(t);
        t->cwnd = t->ssthresh + 3 * t->mss;
        tcp_arm_rexmt(t);
    }
}
static void congestion_on_ack(struct tcp_sock *t, u32 acked)
{
    if (t->recovering) {
        if (SEQ_GEQ(t->snd_una, t->recover)) {          /* full acknowledgement */
            t->recovering = false;
            t->cwnd = MIN(t->ssthresh, MAX(tcp_flight(t), t->mss) + t->mss);
        } else {                                        /* partial: next hole */
            tcp_retransmit_first(t);
            t->cwnd = t->cwnd > acked ? t->cwnd - acked : 0;
            if (acked >= t->mss) t->cwnd += t->mss;
            t->cwnd = MAX(t->cwnd, t->mss);
        }
        return;
    }
    if (t->cwnd < t->ssthresh) t->cwnd += MIN(acked, 2 * t->mss);       /* RFC 3465 */
    else t->cwnd += MAX(t->mss * t->mss / t->cwnd, 1u);
    t->cwnd = MIN(t->cwnd, 16u * SOCKBUF_MAX);
}

/* False when the segment must not be processed further. */
static bool handle_ack(struct tcp_sock *t, const struct segment *s)
{
    u32 ack = s->ack;
    if (SEQ_GT(ack, t->snd_max) || SEQ_LT(ack, t->snd_una - t->max_wnd)) {
        challenge(t);
        return false;
    }
    u32 window = s->window << t->snd_shift;
    bool window_changed = window != t->snd_wnd;
    if (SEQ_LT(t->snd_wl1, s->seq) || (t->snd_wl1 == s->seq && SEQ_LEQ(t->snd_wl2, ack))) {
        t->snd_wnd = window;
        t->max_wnd = MAX(t->max_wnd, window);
        t->snd_wl1 = s->seq;
        t->snd_wl2 = ack;
    }
    if (!window || t->probing) t->retries = MIN(t->retries, t->sk.so ? TCP_PROBE_BACKOFF : TCP_RETRIES);

    if (SEQ_LEQ(ack, t->snd_una)) {
        /* RFC 5681: a duplicate says "I got something, but not that". */
        if (ack == t->snd_una && !s->p->len && !(s->flags & TH_FIN) && !window_changed && window &&
            tcp_flight(t) && !t->probing)
            duplicate_ack(t);
        return true;
    }

    u32 acked = ack - t->snd_una;
    if (t->rtt_start && SEQ_GEQ(ack, t->rtt_seq)) {
        rtt_sample(t, ktime_ns() - t->rtt_start);
        t->rtt_start = 0;
    }
    t->snd_una = ack;
    t->snd_nxt = SEQ_MAX(t->snd_nxt, ack);
    u32 data = MIN(ack - t->snd_base, t->snd.len);      /* without our FIN */
    bool was_writable = t->sk.sndbuf > t->snd.len && t->sk.sndbuf - t->snd.len >= t->sk.sndbuf / 3;
    ring_drop(&t->snd, data);
    t->snd_base += data;
    if (t->retries) update_rto(t);                      /* progress ends the backoff */
    t->retries = 0;
    t->soft_error = 0;
    if (t->snd_una == t->snd_max) net_timer_stop(&t->rexmt), t->probing = false;
    else tcp_arm_rexmt(t);
    congestion_on_ack(t, acked);
    if (!t->recovering) t->dupacks = 0;
    if (data && !was_writable) sock_wake(&t->sk);
    return true;
}
/* Our FIN has been acknowledged. */
static bool fin_acked(const struct tcp_sock *t)
{
    return t->fin_queued && !t->snd.len && t->snd_una == t->snd_base + 1;
}

/* --- Data ------------------------------------------------------------------------------------ */
static void remove_ooo(struct tcp_sock *t, u32 i)
{
    t->ooo_count--;
    memmove(&t->ooo[i], &t->ooo[i + 1], (t->ooo_count - i) * sizeof(t->ooo[0]));
}
static bool insert_ooo(struct tcp_sock *t, u32 start, u32 end)
{
    u32 i = 0;
    while (i < t->ooo_count && SEQ_LT(t->ooo[i].end, start)) i++;
    /* Merge with every range that touches or overlaps. */
    while (i < t->ooo_count && SEQ_LEQ(t->ooo[i].start, end)) {
        if (SEQ_LT(t->ooo[i].start, start)) start = t->ooo[i].start;
        end = SEQ_MAX(end, t->ooo[i].end);
        remove_ooo(t, i);
    }
    if (t->ooo_count == TCP_MAX_OOO) return false;
    memmove(&t->ooo[i + 1], &t->ooo[i], (t->ooo_count - i) * sizeof(t->ooo[0]));
    t->ooo[i].start = start;
    t->ooo[i].end = end;
    t->ooo_count++;
    return true;
}
/* [seq, seq + n) lies inside the window we promised. */
static void receive_data(struct tcp_sock *t, u32 seq, const u8 *data, u32 n)
{
    if (t->sk.shut_rd) {                /* the application does not want it */
        if (seq == t->rcv_nxt) {
            t->rcv_nxt += n;
            t->ack_now = true;
        }
        return;
    }
    u32 offset = seq - t->rcv_nxt + t->rcv.len;
    u32 keep = t->ooo_count ? t->ooo[t->ooo_count - 1].end - t->rcv_nxt + t->rcv.len : t->rcv.len;
    if (!ring_reserve(&t->rcv, offset + n, keep)) return;       /* as if lost */

    if (seq != t->rcv_nxt) {
        /* Report the hole at once: the sender counts duplicate ACKs. */
        t->ack_now = true;
        if (t->ooo_count == TCP_MAX_OOO) return;
        ring_put(&t->rcv, offset, data, n);
        insert_ooo(t, seq, seq + n);
        return;
    }
    ring_put(&t->rcv, offset, data, n);
    u32 end = seq + n;
    if (t->ooo_count) t->ack_now = true;                /* a hole was filled */
    while (t->ooo_count && SEQ_LEQ(t->ooo[0].start, end)) {
        end = SEQ_MAX(end, t->ooo[0].end);
        remove_ooo(t, 0);
    }
    t->rcv.len += end - t->rcv_nxt;
    t->rcv_nxt = end;
    if (++t->unacked_segs >= 2) t->ack_now = true;
    else if (!net_timer_pending(&t->delack))
        net_timer_start(t->sk.net, &t->delack, TCP_DELACK_NS);
    sock_wake(&t->sk);
}

static void receive_fin(struct tcp_sock *t)
{
    t->rcv_nxt++;
    t->rcv_adv = SEQ_MAX(t->rcv_adv, t->rcv_nxt);
    t->ack_now = true;
    switch (t->state) {
    case TCP_SYN_RECV:
    case TCP_ESTABLISHED: tcp_set_state(t, TCP_CLOSE_WAIT); break;
    case TCP_FIN_WAIT1:
        if (fin_acked(t)) tcp_enter_timewait(t);
        else tcp_set_state(t, TCP_CLOSING);
        break;
    case TCP_FIN_WAIT2: tcp_enter_timewait(t); break;
    }
    sock_wake(&t->sk);
}

/* --- New connections --------------------------------------------------------------------------- */
static void listen_input(struct tcp_sock *l, struct segment *s)
{
    struct net *net = l->sk.net;
    struct pbuf *p = s->p;
    if (s->flags & TH_RST) return;
    if (s->flags & TH_ACK) {
        tcp_send_rst_for(net, p, s->th, seg_len(s));
        return;
    }
    if (!(s->flags & TH_SYN) || p->pkttype != PACKET_HOST || !ip_is_unicast(p->src_be) ||
        !s->th->sport_be)
        return;
    if (l->accept_count >= l->backlog) goto full;
    if (l->syn_count >= MAX(l->backlog, 8u)) {
        /* Prefer newcomers: under a SYN flood old entries are the dead ones.
         * An honest client repeats its SYN. */
        struct tcp_sock *oldest = list_first(&l->syn_queue, struct tcp_sock, queue_node);
        if (!oldest->retries) goto full;
        tcp_done(oldest, 0);
    }
    struct tcp_sock *t = tcp_new(net, NULL);
    if (!t) goto full;
    t->sk.laddr_be = p->dst_be;
    t->sk.raddr_be = p->src_be;
    t->sk.lport_be = s->th->dport_be;
    t->sk.rport_be = s->th->sport_be;
    t->sk.ifindex = l->sk.ifindex;
    t->sk.reuse = l->sk.reuse;
    t->sk.ttl = l->sk.ttl;
    t->sk.rcvbuf = l->sk.rcvbuf;
    t->sk.sndbuf = l->sk.sndbuf;
    t->sk.pid = l->sk.pid;
    t->nodelay = l->nodelay;
    t->keepalive = l->keepalive;
    t->keep_idle = l->keep_idle;
    t->keep_intvl = l->keep_intvl;
    t->keep_count = l->keep_count;

    t->irs = s->seq;
    t->rcv_nxt = t->rcv_adv = s->seq + 1;
    apply_syn_options(t, &s->opt);
    t->rcv_mss = net->lo.mtu - 40;
    struct ip_path path;
    if (!ip_route(net, t->sk.raddr_be, t->sk.laddr_be, t->sk.ifindex, &path))
        t->rcv_mss = path.nif->mtu - 40;
    tcp_init_send(t);
    t->snd_wnd = t->max_wnd = s->window;
    t->snd_wl1 = s->seq;
    t->snd_wl2 = t->iss;
    t->listener = l;
    list_push_back(&l->syn_queue, &t->queue_node);
    l->syn_count++;
    tcp_set_state(t, TCP_SYN_RECV);
    tcp_hash(t);
    tcp_send_syn(t);
    return;
full:
    net->mib.tcp_syn_dropped++;
}

static void established(struct tcp_sock *t)
{
    tcp_set_state(t, TCP_ESTABLISHED);
    t->snd_max = SEQ_MAX(t->snd_max, t->snd_una);
    t->recover = t->iss;
    t->last_recv_ns = ktime_ns();
    net_timer_stop(&t->rexmt);
    t->retries = 0;
    if (!t->srtt) t->rto = MAX(t->rto, TCP_RTO_INIT);
    tcp_start_keepalive(t);
}

static void syn_sent_input(struct tcp_sock *t, struct segment *s)
{
    struct net *net = t->sk.net;
    bool ack_ok = false;
    if (s->flags & TH_ACK) {
        if (SEQ_LEQ(s->ack, t->iss) || SEQ_GT(s->ack, t->snd_max)) {
            tcp_send_rst_for(net, s->p, s->th, seg_len(s));
            return;
        }
        ack_ok = true;
    }
    if (s->flags & TH_RST) {
        if (ack_ok) tcp_done(t, ECONNREFUSED);
        return;
    }
    if (!(s->flags & TH_SYN)) return;
    t->irs = s->seq;
    t->rcv_nxt = s->seq + 1;
    t->rcv_adv = t->rcv_nxt + MIN(t->sk.rcvbuf, 0xffffu);       /* sent with our SYN */
    apply_syn_options(t, &s->opt);
    t->snd_wnd = t->max_wnd = s->window;                        /* never scaled */
    t->snd_wl1 = s->seq;
    t->snd_wl2 = s->ack;
    if (!ack_ok) {                      /* simultaneous open */
        tcp_set_state(t, TCP_SYN_RECV);
        t->retries = 0;
        t->rto = TCP_RTO_INIT;
        tcp_send_syn(t);
        return;
    }
    if (t->rtt_start) rtt_sample(t, ktime_ns() - t->rtt_start);
    t->rtt_start = 0;
    t->snd_una = s->ack;
    established(t);
    t->ack_now = true;
    sock_wake(&t->sk);
    tcp_output(t);
}

/* --- Arrival --------------------------------------------------------------------------------------- */
/* Cut the segment down to the receive window; false = nothing acceptable. */
static bool trim_to_window(struct tcp_sock *t, struct segment *s)
{
    u32 window = SEQ_GT(t->rcv_adv, t->rcv_nxt) ? t->rcv_adv - t->rcv_nxt : 0;
    u32 len = seg_len(s), end = s->seq + len;
    if (len == 0) {
        if (window == 0) return s->seq == t->rcv_nxt;
        return SEQ_GEQ(s->seq, t->rcv_nxt) && SEQ_LT(s->seq, t->rcv_nxt + window);
    }
    if (SEQ_LEQ(end, t->rcv_nxt)) return false;         /* old duplicate */
    if (SEQ_GT(s->seq, t->rcv_nxt + window)) return false;

    if (SEQ_LT(s->seq, t->rcv_nxt)) {                   /* partly old */
        u32 cut = t->rcv_nxt - s->seq;
        if (s->flags & TH_SYN) {
            s->flags &= (u8)~TH_SYN;
            s->seq++;
            cut--;
        }
        if (cut > s->p->len || !pbuf_pull(s->p, cut)) return false;
        s->seq += cut;
    }
    u32 room = t->rcv_nxt + window - s->seq;
    if (s->p->len > room) {
        s->p->len = room;
        s->flags &= (u8)~(TH_FIN | TH_PSH);
        /* Zero window: the ACK of a probe must still be processed. */
        t->ack_now = true;
    }
    return true;
}

static void conn_input(struct tcp_sock *t, struct segment *s)
{
    struct net *net = t->sk.net;
    if (!trim_to_window(t, s)) {
        if (s->flags & TH_RST) return;
        if (t->state == TCP_TIME_WAIT && (s->flags & TH_FIN)) tcp_enter_timewait(t);
        /* A repeated SYN means that our SYN-ACK was lost. */
        if (t->state == TCP_SYN_RECV && (s->flags & (TH_SYN | TH_ACK)) == TH_SYN && s->seq == t->irs)
            tcp_send_syn(t);
        else if (seg_len(s)) tcp_send_ack(t);
        else challenge(t);
        return;
    }
    t->last_recv_ns = ktime_ns();
    if (t->keep_probes) tcp_start_keepalive(t);

    if (s->flags & TH_RST) {
        /* RFC 5961: only the exact number is proof, others could be blind. */
        if (s->seq != t->rcv_nxt) {
            challenge(t);
            return;
        }
        int error = t->state == TCP_SYN_RECV ? ECONNREFUSED
                  : t->state == TCP_CLOSE_WAIT ? EPIPE : ECONNRESET;
        if (t->state == TCP_TIME_WAIT || t->state == TCP_CLOSING || t->state == TCP_LAST_ACK) error = 0;
        tcp_done(t, error);
        return;
    }
    if (s->flags & TH_SYN) {
        challenge(t);
        return;
    }
    if (!(s->flags & TH_ACK)) return;

    if (t->state == TCP_SYN_RECV) {
        if (SEQ_LEQ(s->ack, t->iss) || SEQ_GT(s->ack, t->snd_max)) {
            tcp_send_rst_for(net, s->p, s->th, seg_len(s));
            return;
        }
        struct tcp_sock *l = t->listener;
        if (l) {
            /* No room: stay here, the peer (or our timer) tries again. */
            if (l->accept_count >= l->backlog) return;
            tcp_unqueue(t);
            t->listener = l;
            list_push_back(&l->accept_queue, &t->queue_node);
            l->accept_count++;
        }
        if (t->rtt_start) rtt_sample(t, ktime_ns() - t->rtt_start);
        t->rtt_start = 0;
        t->snd_una = t->iss + 1;
        t->snd_wnd = s->window << t->snd_shift;
        t->max_wnd = MAX(t->max_wnd, t->snd_wnd);
        t->snd_wl1 = s->seq;
        t->snd_wl2 = s->ack;
        established(t);
        if (l) sock_wake(&l->sk);
        else sock_wake(&t->sk);
    }
    if (!handle_ack(t, s)) return;

    if (fin_acked(t)) {
        if (t->state == TCP_FIN_WAIT1) {
            tcp_set_state(t, TCP_FIN_WAIT2);
            if (!t->sk.so) net_timer_start(net, &t->slow, TCP_FINWAIT2_NS);
        } else if (t->state == TCP_CLOSING) {
            tcp_enter_timewait(t);
        } else if (t->state == TCP_LAST_ACK) {
            tcp_done(t, 0);
            return;
        }
    }
    if (t->state == TCP_TIME_WAIT) return;

    bool receiving = t->state == TCP_ESTABLISHED || t->state == TCP_FIN_WAIT1 ||
                     t->state == TCP_FIN_WAIT2;
    if (s->p->len && receiving) {
        if (!t->sk.so && !t->listener) {        /* closed: nobody will read this */
            tcp_reset(t, 0);
            return;
        }
        receive_data(t, s->seq, s->p->data, s->p->len);
    }
    if ((s->flags & TH_FIN) && receiving) {
        t->fin_seen = true;
        t->fin_seq = s->seq + s->p->len;
        if (t->fin_seq != t->rcv_nxt) t->ack_now = true;
    }
    if (t->fin_seen && receiving && t->rcv_nxt == t->fin_seq) receive_fin(t);
    tcp_output(t);
}

void tcp_input(struct net *net, struct pbuf *p)
{
    struct segment s = {.p = p};
    const struct tcphdr *th = (const void *)p->data;
    if (p->len < sizeof(*th)) goto bad;
    u32 hlen = (th->off >> 4) * 4u;
    if (hlen < sizeof(*th) || hlen > p->len) goto bad;
    if (csum_finish(csum_add(csum_pseudo(p->src_be, p->dst_be, IPPROTO_TCP, (u16)p->len),
                             p->data, p->len)))
        goto bad;
    s.th = th;
    s.seq = ntohl(th->seq_be);
    s.ack = ntohl(th->ack_be);
    s.window = ntohs(th->win_be);
    s.flags = th->flags;
    parse_options((const u8 *)(th + 1), hlen - (u32)sizeof(*th), &s.opt);
    if (!pbuf_pull(p, hlen)) goto bad;

    struct tcp_sock *t = tcp_find(net, p->dst_be, th->dport_be, p->src_be, th->sport_be);
    if (t && t->sk.ifindex && t->sk.ifindex != p->nif->index) t = NULL;
    if (t && t->state == TCP_TIME_WAIT && (s.flags & (TH_SYN | TH_RST | TH_ACK)) == TH_SYN &&
        SEQ_GT(s.seq, t->rcv_nxt)) {
        /* RFC 9293 3.10.7.4: a new incarnation may replace TIME_WAIT. */
        struct tcp_sock *l = tcp_find(net, p->dst_be, th->dport_be, 0, 0);
        if (l) {
            tcp_done(t, 0);
            t = l;
        }
    }
    if (!t) tcp_send_rst_for(net, p, th, seg_len(&s));
    else if (t->state == TCP_LISTEN) listen_input(t, &s);
    else if (t->state == TCP_SYN_SENT) syn_sent_input(t, &s);
    else conn_input(t, &s);
    pbuf_free(p);
    return;
bad:
    net->mib.tcp_rx_bad++;
    p->nif->stats.rx_errors++;
    pbuf_free(p);
}

/* ICMP errors, or a neighbour that does not answer.  l4 has 8 bytes. */
void tcp_error(struct net *net, const struct iphdr *ip, const u8 *l4, int error, u32 mtu)
{
    const struct tcphdr *th = (const void *)l4;
    struct tcp_sock *t = tcp_find(net, ip->src_be, th->sport_be, ip->dst_be, th->dport_be);
    u32 seq = ntohl(th->seq_be);
    if (!t || t->state == TCP_LISTEN || t->state == TCP_TIME_WAIT) return;
    if (SEQ_LT(seq, t->snd_una) || SEQ_GT(seq, t->snd_max)) return;     /* forged or late */
    if (mtu) {
        u32 old = t->mss;
        if (!t->df) return;
        tcp_update_mss(t, mtu);
        if (t->mss < old && tcp_synchronized(t)) {
            t->snd_nxt = t->snd_una;
            t->rtt_start = 0;
            tcp_output(t);
        }
        return;
    }
    /* Established connections survive temporary routing problems. */
    if (t->state == TCP_SYN_SENT && t->sk.so) tcp_done(t, error);
    else t->soft_error = error;
}
