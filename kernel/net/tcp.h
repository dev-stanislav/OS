/* TCP internals (RFC 9293, 5681, 6298, 6582, 5961, 7323 window scaling).
 *
 * Both directions use byte rings.  The send ring holds everything from the
 * first unacknowledged byte on.  Out-of-order data is written straight to its
 * final place in the receive ring and only its sequence range is remembered,
 * so a connection never uses more memory than its two buffer limits. */
#pragma once

#include "stack.h"

struct tcphdr {
    u16 sport_be, dport_be;
    u32 seq_be, ack_be;
    u8 off;                     /* header length / 4 in the high nibble */
    u8 flags;
    u16 win_be, csum, urg_be;
} __packed;
enum { TH_FIN = 1, TH_SYN = 2, TH_RST = 4, TH_PSH = 8, TH_ACK = 16 };

#define SEQ_LT(a, b) ((s32)((a) - (b)) < 0)
#define SEQ_LEQ(a, b) ((s32)((a) - (b)) <= 0)
#define SEQ_GT(a, b) SEQ_LT(b, a)
#define SEQ_GEQ(a, b) SEQ_LEQ(b, a)
#define SEQ_MAX(a, b) (SEQ_GT(a, b) ? (a) : (b))

#define TCP_DEFAULT_MSS 536u
#define TCP_MIN_MSS 216u        /* smaller peer values only waste CPU */
#define TCP_MIN_PMTU 552u       /* RFC 5927: ignore forged tiny values */
#define TCP_WSCALE 5            /* enough for SOCKBUF_MAX */
#define TCP_MAX_OOO 48
#define TCP_MAX_BACKLOG 128u
#define TCP_MAX_SOCKS 8192u
#define TCP_MAX_TIMEWAIT 512u

#define TCP_RTO_INIT NSEC_PER_SEC
#define TCP_RTO_MIN (200 * NSEC_PER_MSEC)
#define TCP_RTO_MAX (60 * NSEC_PER_SEC)
#define TCP_DELACK_NS (40 * NSEC_PER_MSEC)
#define TCP_SYN_RETRIES 6
#define TCP_SYNACK_RETRIES 5
#define TCP_RETRIES 12          /* several minutes */
#define TCP_ORPHAN_RETRIES 8
#define TCP_PROBE_BACKOFF 7     /* answered window probes stop slowing down here */
#define TCP_TIMEWAIT_NS (60 * NSEC_PER_SEC)
#define TCP_FINWAIT2_NS (60 * NSEC_PER_SEC)

struct ring {
    u8 *buf;
    u32 cap;                    /* 0 or a power of two */
    u32 head;                   /* index of the first byte */
    u32 len;                    /* valid bytes */
};
/* Make room for `need` bytes, keeping the first `keep` ones. */
bool ring_reserve(struct ring *r, u32 need, u32 keep);
void ring_put(struct ring *r, u32 offset, const void *src, u32 n);
void ring_get(const struct ring *r, u32 offset, void *dst, u32 n);
void ring_drop(struct ring *r, u32 n);
void ring_free(struct ring *r);

struct tcp_sock {
    struct isock sk;            /* first; sk.node is in net->tcp_socks */
    struct list_node hash_node;
    u32 state;                  /* TCP_* of <minios/socket.h> */
    bool dead;                  /* on net->tcp_dead */
    bool auto_addr, auto_port;  /* laddr, lport chosen by connect() */

    /* Listener, and its children until accept(). */
    struct tcp_sock *listener;
    struct list_node queue_node;
    list_t syn_queue, accept_queue;
    u32 syn_count, accept_count, backlog;

    /* Send sequence space. */
    u32 iss, snd_una, snd_nxt, snd_max;
    u32 snd_base;               /* sequence number of snd's first byte */
    u32 snd_wnd, snd_wl1, snd_wl2, max_wnd;
    struct ring snd;
    bool fin_queued;            /* follows the last byte in snd */
    bool nodelay;
    u8 snd_shift, rcv_shift;
    u32 mss;                    /* payload per segment we send */
    u32 rcv_mss;                /* what we announced */
    bool df;                    /* path MTU discovery active */

    /* Congestion control and round trip time. */
    u32 cwnd, ssthresh, recover, dupacks;
    bool recovering;
    u32 rtt_seq;
    u64 rtt_start;              /* 0 = no measurement running */
    u64 srtt, rttvar, rto;      /* ns; srtt 0 = no sample yet */
    u32 retries;
    bool probing;               /* rexmt timer is the persist timer */
    u64 last_send_ns;

    /* Receive sequence space. */
    u32 irs, rcv_nxt, rcv_adv;  /* rcv_adv: right edge promised to the peer */
    struct ring rcv;            /* len = in-order bytes not read yet */
    struct { u32 start, end; } ooo[TCP_MAX_OOO];        /* sorted, disjoint */
    u32 ooo_count;
    bool fin_seen;              /* peer's FIN is at fin_seq */
    u32 fin_seq;
    u32 unacked_segs;
    bool ack_now;

    struct net_timer rexmt, delack, slow;       /* slow: keepalive, 2MSL */
    bool keepalive;
    u32 keep_idle, keep_intvl, keep_count, keep_probes;
    u64 last_recv_ns;
    int soft_error;
    struct ratelimit challenge;
};

static inline struct tcp_sock *tsk(struct isock *sk) { return (struct tcp_sock *)sk; }
static inline bool tcp_synchronized(const struct tcp_sock *t)
{
    return t->state != TCP_CLOSE && t->state != TCP_LISTEN && t->state != TCP_SYN_SENT &&
           t->state != TCP_SYN_RECV;
}
/* Bytes and SYN/FIN sent and not acknowledged. */
static inline u32 tcp_flight(const struct tcp_sock *t) { return t->snd_max - t->snd_una; }

/* tcp.c */
struct tcp_sock *tcp_new(struct net *net, struct socket *so);
void tcp_hash(struct tcp_sock *t);
struct tcp_sock *tcp_find(struct net *net, u32 laddr_be, u16 lport_be, u32 raddr_be, u16 rport_be);
void tcp_set_state(struct tcp_sock *t, u32 state);
/* The connection is over.  Freed at net_unlock() once no socket owns it;
 * error (positive, may be 0) is reported to the owner. */
void tcp_done(struct tcp_sock *t, int error);
void tcp_reset(struct tcp_sock *t, int error);  /* sends RST first */
void tcp_unqueue(struct tcp_sock *child);       /* from its listener */
void tcp_enter_timewait(struct tcp_sock *t);

/* tcp_output.c */
void tcp_init_send(struct tcp_sock *t);         /* chooses the ISN */
void tcp_update_mss(struct tcp_sock *t, u32 mtu);       /* 0 = of the route */
void tcp_send_syn(struct tcp_sock *t);          /* SYN or SYN-ACK by state */
void tcp_send_ack(struct tcp_sock *t);
void tcp_send_rst_for(struct net *net, const struct pbuf *p, const struct tcphdr *th, u32 seglen);
void tcp_output(struct tcp_sock *t);
void tcp_retransmit_first(struct tcp_sock *t);
void tcp_arm_rexmt(struct tcp_sock *t);
u32 tcp_initial_cwnd(const struct tcp_sock *t);
u32 tcp_receive_window(const struct tcp_sock *t);
void tcp_rexmt_timer(struct net *net, struct net_timer *timer);
void tcp_delack_timer(struct net *net, struct net_timer *timer);
void tcp_slow_timer(struct net *net, struct net_timer *timer);
void tcp_start_keepalive(struct tcp_sock *t);
