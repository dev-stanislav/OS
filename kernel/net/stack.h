/* Internal interfaces of the network stack.
 *
 * Everything belongs to one `struct net`; the kernel has a single instance
 * (net_current), tests create several and connect them with simulated links.
 * net->lock protects all of it.  It is never held while sleeping, so on this
 * non-preemptible kernel taking it cannot block.  wait_event() conditions and
 * poll() run without it and only read. */
#pragma once

#include <kernel/net.h>
#include <kernel/socket.h>
#include <kernel/time.h>

#define IP_BROADCAST_BE 0xffffffffu
#define LOOPBACK_BE htonl(0x7f000001)
static inline bool ip_is_loopback(u32 be) { return (ntohl(be) >> 24) == 127; }
static inline bool ip_is_multicast(u32 be) { return (ntohl(be) >> 28) == 14; }
/* Usable as the address of a host. */
static inline bool ip_is_unicast(u32 be)
{
    return be && (ntohl(be) >> 28) < 14 && (ntohl(be) >> 24) != 0;
}

/* --- Protocol headers ------------------------------------------------------- */
struct iphdr {
    u8 ver_ihl, tos;
    u16 len_be, id_be, frag_be;
    u8 ttl, proto;
    u16 csum;
    u32 src_be, dst_be;
} __packed;
#define IP_DF 0x4000
#define IP_MF 0x2000
#define IP_OFFMASK 0x1fff
#define IP_DEFAULT_TTL 64

struct udphdr {
    u16 sport_be, dport_be, len_be, csum;
} __packed;

struct icmphdr {
    u8 type, code;
    u16 csum;
    union {
        struct { u16 id_be, seq_be; } echo;
        struct { u16 unused, mtu_be; } frag;
        u32 rest;
    };
} __packed;
enum {
    ICMP_ECHO_REPLY = 0, ICMP_UNREACH = 3, ICMP_ECHO = 8, ICMP_TIME_EXCEEDED = 11,
    ICMP_PARAM_PROBLEM = 12
};
enum { UNREACH_NET = 0, UNREACH_HOST = 1, UNREACH_PROTO = 2, UNREACH_PORT = 3, UNREACH_FRAG = 4 };

/* --- Timers: run in the net thread with the lock held ------------------------- */
struct net_timer {
    struct list_node node;
    u64 deadline;               /* when it should fire */
    u64 queued;                 /* list position; may be earlier than that */
    void (*fn)(struct net *net, struct net_timer *t);
};
static inline void net_timer_init(struct net_timer *t, void (*fn)(struct net *, struct net_timer *))
{
    list_init(&t->node);
    t->fn = fn;
}
static inline bool net_timer_pending(const struct net_timer *t) { return list_linked(&t->node); }
void net_timer_start(struct net *net, struct net_timer *t, u64 delay_ns);
void net_timer_stop(struct net_timer *t);

/* --- The stack ------------------------------------------------------------------ */
struct route {
    struct list_node node;      /* longest prefix first */
    u32 dst_be, mask_be, gw_be;
    struct netif *nif;
};
/* Token bucket limiting packets sent in answer to arbitrary packets. */
struct ratelimit {
    u64 last_ns;
    u32 tokens;
};

#define TCP_HASH_SIZE 256
struct net {
    struct mutex lock;
    struct spinlock rx_lock;    /* rxq, rxq_len, link_changed, rx_dropped */
    list_t rxq;
    u32 rxq_len;
    bool link_changed, timer_fired, stopping, stopped;
    struct waitq wait;          /* the net thread, and net_destroy() */
    struct ktimer ktimer;
    u64 ktimer_at;              /* 0 = not armed */
    list_t timers;              /* sorted by ->queued */

    list_t netifs;
    int last_index;
    struct netif lo;
    list_t routes;
    struct net_timer arp_timer;

    u16 ip_id;
    list_t reass;               /* partial datagrams, oldest first */
    u32 reass_count, reass_bytes;
    struct net_timer reass_timer;
    struct ratelimit icmp_limit, rst_limit;

    list_t dgram_socks;         /* UDP and ping */
    list_t raw_socks, packet_socks;

    list_t tcp_socks;           /* every tcp_sock */
    u32 tcp_count, tcp_timewait;
    list_t tcp_dead;            /* freed when the lock is dropped */
    list_t tcp_hash[TCP_HASH_SIZE];     /* connections by address pair */
    u32 tcp_secret;

    struct {
        u64 ip_rx_bad, ip_rx_foreign, frag_rx, frag_ok, frag_timeout, frag_tx;
        u64 icmp_rx_bad, udp_rx_bad, udp_no_port, tcp_rx_bad, tcp_retransmits;
        u64 tcp_fast_retransmits, tcp_resets_sent, tcp_challenge_acks, tcp_syn_dropped;
        u64 arp_expired;
    } mib;
};
extern struct net *net_current;         /* used by new sockets and drivers */

int net_init(struct net *net);          /* starts its thread and lo */
void net_destroy(struct net *net);      /* tests; no sockets may be left */
void net_lock(struct net *net);
void net_unlock(struct net *net);
bool ratelimit_ok(struct ratelimit *r, u32 per_second);

/* --- Link layer (ether.c, arp.c) ------------------------------------------------- */
extern const u8 eth_broadcast[6];
void ether_input(struct net *net, struct pbuf *p);
/* p->data is the payload of the frame; all output functions consume p. */
int ether_output(struct netif *nif, struct pbuf *p, u16 type, const u8 *dst);
int netif_xmit(struct netif *nif, struct pbuf *p);      /* a complete frame */
void arp_input(struct net *net, struct pbuf *p);
/* Send IPv4 packet p to the neighbour nexthop, resolving its address. */
int arp_output(struct netif *nif, struct pbuf *p, u32 nexthop_be);
void arp_announce(struct netif *nif);           /* gratuitous request */
void arp_flush(struct netif *nif);
void arp_timer_fn(struct net *net, struct net_timer *t);
/* Address from the cache; does not resolve. */
bool arp_lookup(struct netif *nif, u32 ip_be, u8 mac[6]);

/* --- IPv4 (ip.c) ------------------------------------------------------------------- */
struct ip_info {
    u32 src_be, dst_be;         /* src 0 = choose by route */
    u8 proto, ttl, tos;         /* ttl 0 = default */
    bool df;
    int ifindex;                /* 0 = any interface */
};
struct ip_path {
    struct netif *nif;
    u32 nexthop_be, src_be;
};
void ip_input(struct net *net, struct pbuf *p);
int ip_route(struct net *net, u32 dst_be, u32 src_be, int ifindex, struct ip_path *out);
int ip_output(struct net *net, struct pbuf *p, const struct ip_info *info);
bool ip_is_local(struct net *net, u32 addr_be);
/* Limited, directed (of nif, or of any interface when NULL) broadcast. */
bool ip_is_broadcast(struct net *net, struct netif *nif, u32 addr_be);
void ip_update_routes(struct net *net);
void ip_reass_timer(struct net *net, struct net_timer *t);
void ip_reass_flush(struct net *net);

/* --- ICMP (icmp.c) ------------------------------------------------------------------ */
void icmp_input(struct net *net, struct pbuf *p);
/* Report a problem with received packet p, whose L3 header is intact. */
void icmp_send_error(struct net *net, const struct pbuf *p, u8 type, u8 code);
/* `packet` starts with the IPv4 header of something we sent.  error is a
 * positive errno; mtu is set for "fragmentation needed". */
void ip_deliver_error(struct net *net, const u8 *packet, u32 len, int error, u32 mtu);

/* --- Sockets --------------------------------------------------------------------------- */
enum sock_kind { SK_TCP, SK_UDP, SK_PING, SK_RAW, SK_PACKET };
struct isock {
    struct list_node node;
    struct net *net;
    struct socket *so;          /* NULL once closed (TCP only) */
    enum sock_kind kind;
    u8 proto;                   /* SK_RAW */
    u8 ttl;                     /* 0 = default */
    bool reuse, broadcast;
    bool shut_rd, shut_wr;
    int ifindex;                /* SO_BINDTODEVICE */
    int pid;
    u32 laddr_be, raddr_be;
    u16 lport_be, rport_be;     /* ping: lport is the ICMP id */
    u32 rcvbuf, sndbuf;
    /* Datagram kinds: */
    list_t rxq;
    u32 rxq_bytes;
    u32 rx_drops;
};
#define SOCKBUF_MIN 4096u
#define SOCKBUF_MAX (1024u * 1024)

static inline bool sock_nonblock(u32 flags) { return (flags & (MSG_DONTWAIT | O_NONBLOCK)) != 0; }
void isock_init(struct isock *sk, struct socket *so, enum sock_kind kind);
void sock_wake(struct isock *sk);
void sock_error(struct isock *sk, int error);   /* positive errno, wakes */
int sock_take_error(struct isock *sk);          /* 0 or -errno */
/* Options shared by all protocols; -ENOPROTOOPT when unknown. */
int isock_setsockopt(struct isock *sk, int level, int opt, const void *val, size_t len);
int isock_getsockopt(struct isock *sk, int level, int opt, void *val, size_t *len);
int inet_getname(struct isock *sk, struct sockaddr_storage *out, bool peer);
void inet_info(struct isock *sk, struct si_socket *out);
long inet_ioctl(struct net *net, u32 cmd, uintptr_t arg);
int sockaddr_in_get(const struct sockaddr *addr, socklen_t len, u32 *ip_be, u16 *port_be);
socklen_t sockaddr_in_put(struct sockaddr_storage *out, u32 ip_be, u16 port_be);
struct netif *netif_by_index(struct net *net, int index);
/* First free port of the dynamic range, starting at a random one; 0 = none. */
u16 ephemeral_port(struct isock *sk, bool (*usable)(struct isock *sk, u16 port_be));

/* dgram.c: queueing and delivery for UDP, ping, raw and packet sockets. */
void sock_queue(struct isock *sk, struct pbuf *p);      /* consumes p */
ssize_t dgram_recv(struct isock *sk, struct kmsg *msg, u32 flags,
                   void (*name)(struct isock *sk, struct pbuf *p, struct kmsg *msg));
u32 dgram_poll(struct socket *s, struct poll_table *pt);

void udp_input(struct net *net, struct pbuf *p);
void udp_error(struct net *net, const struct iphdr *ip, const u8 *l4, int error);
void ping_input(struct net *net, struct pbuf *p);       /* does not consume */
void ping_error(struct net *net, const struct iphdr *ip, const u8 *l4, int error);
void raw_input(struct net *net, struct pbuf *p);        /* does not consume */
void packet_tap(struct net *net, struct netif *nif, const struct pbuf *p, u8 pkttype);

void tcp_init(struct net *net);
void tcp_input(struct net *net, struct pbuf *p);
void tcp_error(struct net *net, const struct iphdr *ip, const u8 *l4, int error, u32 mtu);
void tcp_reap(struct net *net);                 /* free closed connections */
void tcp_abort_all(struct net *net);            /* net_destroy() */

extern struct proto_ops tcp_proto_ops, udp_proto_ops, raw_proto_ops;
extern struct proto_ops packet_dgram_ops, packet_raw_ops;
