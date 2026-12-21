/* ARP, IPv4, ICMP, UDP and packet sockets between simulated hosts. */
#include "sim.h"

#include <kernel/ktest.h>

#define H0 (&sim_hosts[0]->net)
#define H1 (&sim_hosts[1]->net)
#define IP(n) t_ip(10, 0, 0, n)
#define SEC NSEC_PER_SEC

static u8 big[70000], got[70000];
static void fill(u8 *p, u32 n, u32 seed)
{
    for (u32 i = 0; i < n; i++) p[i] = (u8)(seed + i * 31 + (i >> 8));
}
static int ping(struct net *net, u32 dst, u32 size)
{
    struct socket *s = t_socket(net, &udp_proto_ops, IPPROTO_ICMP);
    fill(big, size, size);
    memset(big, 0, 8);
    big[0] = ICMP_ECHO;
    s->rcv_timeout = 10 * SEC;
    ssize_t n = t_sendto(s, big, size, dst, 0, 0);
    if (n == (ssize_t)size) n = t_recv(s, got, sizeof(got), 0);
    if (n == (ssize_t)size && (got[0] != ICMP_ECHO_REPLY || memcmp(got + 8, big + 8, size - 8))) n = -1;
    t_close(s);
    return (int)n;
}

/* Frame builders for injected packets. */
static void put16(u8 *p, u32 v) { p[0] = (u8)(v >> 8), p[1] = (u8)v; }
static u32 build_ip(u8 *f, u8 proto, u32 src, u32 dst, u16 id, u16 frag, u32 payload)
{
    memcpy(f, sim_hosts[0]->nif.mac, 6);
    memcpy(f + 6, (u8[]){2, 0, 0, 0, 0, 0x77}, 6);
    put16(f + 12, ETH_P_IP);
    struct iphdr *ip = (void *)(f + 14);
    *ip = (struct iphdr){.ver_ihl = 0x45, .len_be = htons((u16)(20 + payload)), .id_be = htons(id),
                         .frag_be = htons(frag), .ttl = 64, .proto = proto, .src_be = src, .dst_be = dst};
    ip->csum = csum(ip, 20);
    return 34 + payload;
}

KTEST(net_sim_ping)
{
    sim_start(3);
    KEXPECT_EQ(ping(H0, IP(2), 64), 64);
    KEXPECT_EQ(ping(H0, IP(1), 64), 64);        /* own address: loopback */
    KEXPECT_EQ(ping(H0, t_ip(127, 9, 9, 9), 64), 64);
    KEXPECT_EQ(ping(H1, IP(3), 1480), 1480);
    KEXPECT_EQ(ping(H0, IP(2), 1481), 1481);    /* two fragments each way */
    KEXPECT_EQ(ping(H0, IP(2), 65000), 65000);
    KEXPECT_EQ(H1->mib.frag_ok, 2);
    KEXPECT_EQ(H0->mib.frag_tx, 2 + 44);
    KEXPECT_EQ(ping(H0, IP(77), 64), -EHOSTUNREACH);    /* nobody answers ARP */
    KEXPECT_EQ(ping(H0, t_ip(8, 8, 8, 8), 64), -ENETUNREACH);
    KEXPECT_EQ(sim_bad_frames, 0);
    KEXPECT(sim_stop());
}

KTEST(net_sim_gateway)
{
    /* Host 2 has a second address range behind it, as a router would. */
    sim_start(2);
    struct netif_config cfg;
    netif_get_config(&sim_hosts[0]->nif, &cfg);
    memcpy(cfg.gateway, (u8[]){10, 0, 0, 2}, 4);
    KEXPECT_EQ(netif_configure(&sim_hosts[0]->nif, &cfg), 0);
    struct ip_path path;
    KEXPECT_EQ(ip_route(H0, t_ip(8, 8, 8, 8), 0, 0, &path), 0);
    KEXPECT(path.nexthop_be == IP(2) && path.src_be == IP(1));
    KEXPECT_EQ(ip_route(H0, IP(9), 0, 0, &path), 0);
    KEXPECT(path.nexthop_be == IP(9));
    KEXPECT_EQ(ip_route(H0, t_ip(127, 0, 0, 5), 0, 0, &path), 0);
    KEXPECT(path.nif == &H0->lo);
    /* The "router" does not forward: a foreign packet is counted and dropped. */
    struct socket *s = t_socket(H0, &udp_proto_ops, 0);
    KEXPECT_EQ(t_sendto(s, "x", 1, t_ip(8, 8, 8, 8), 53, 0), 1);
    host_run_for(SEC);
    KEXPECT_EQ(H1->mib.ip_rx_foreign, 1);
    t_close(s);
    KEXPECT(sim_stop());
}

static bool drop_arp(struct netif *from, const u8 *f, u32 len)
{
    (void)from; (void)len;
    return f[12] == 8 && f[13] == 6;
}
static u32 arp_seen;
static bool count_arp(struct netif *from, const u8 *f, u32 len)
{
    (void)len;
    if (f[12] == 8 && f[13] == 6 && from == &sim_hosts[0]->nif) arp_seen++;
    return false;
}
KTEST(net_sim_arp)
{
    u8 mac[6];
    sim_start(2);
    /* Packets sent during the resolution wait and all arrive in order. */
    struct socket *a = t_socket(H0, &udp_proto_ops, 0), *b = t_socket(H1, &udp_proto_ops, 0);
    KEXPECT_EQ(t_bind(b, 0, 5000), 0);
    for (u8 i = 0; i < 5; i++) KEXPECT_EQ(t_sendto(a, &i, 1, IP(2), 5000, 0), 1);
    for (u8 i = 0; i < 5; i++) {
        u8 v = 99;
        KEXPECT_EQ(t_recv(b, &v, 1, 0), 1);
        KEXPECT_EQ(v, i);
    }
    KEXPECT(arp_lookup(&sim_hosts[0]->nif, IP(2), mac) && mac[5] == 2);
    KEXPECT(arp_lookup(&sim_hosts[1]->nif, IP(1), mac) && mac[5] == 1);

    /* A fresh entry is used silently, an old one is verified. */
    sim_link.hook = count_arp;
    arp_seen = 0;
    KEXPECT_EQ(ping(H0, IP(2), 64), 64);
    KEXPECT_EQ(arp_seen, 0);
    host_run_for(70 * SEC);
    KEXPECT_EQ(ping(H0, IP(2), 64), 64);
    KEXPECT_EQ(arp_seen, 1);
    /* Verification fails: the entry disappears. */
    host_run_for(70 * SEC);
    sim_link.hook = drop_arp;
    KEXPECT_EQ(ping(H0, IP(2), 64), 64);
    host_run_for(10 * SEC);
    KEXPECT(!arp_lookup(&sim_hosts[0]->nif, IP(2), mac));
    KEXPECT_EQ(ping(H0, IP(2), 64), -EHOSTUNREACH);
    sim_link.hook = NULL;
    KEXPECT_EQ(ping(H0, IP(2), 64), 64);

    /* Unsolicited replies must not create entries, conflicts are defended. */
    u8 f[60] = {0};
    memcpy(f, sim_hosts[0]->nif.mac, 6);
    f[6] = 2, f[11] = 0x55;
    put16(f + 12, ETH_P_ARP);
    memcpy(f + 14, (u8[]){0, 1, 8, 0, 6, 4, 0, 2, 2, 0, 0, 0, 0, 0x55, 10, 0, 0, 44}, 18);
    memcpy(f + 38, (u8[]){10, 0, 0, 1}, 4);
    sim_inject(sim_hosts[0], f, 60);
    host_run_for(SEC);
    KEXPECT(!arp_lookup(&sim_hosts[0]->nif, IP(44), mac));
    f[31] = 1;                                  /* claims our address */
    sim_link.hook = count_arp;
    arp_seen = 0;
    for (int i = 0; i < 5; i++) sim_inject(sim_hosts[0], f, 60);
    host_run_for(SEC);
    KEXPECT_EQ(sim_hosts[0]->nif.conflicts, 5);
    KEXPECT_EQ(arp_seen, 1);
    /* A flood of requests from invented neighbours stays bounded. */
    f[21] = 1;
    for (u32 i = 0; i < 1000; i++) {
        put16(f + 30, sim_random());
        f[28] = 10, f[29] = 0, f[30] = 0;
        sim_inject(sim_hosts[0], f, 60);
        if (i % 50 == 0) host_run_for(NSEC_PER_MSEC);
    }
    host_run_for(SEC);
    KEXPECT(sim_hosts[0]->nif.arp_count <= 128);
    t_close(a);
    t_close(b);
    KEXPECT(sim_stop());
}

KTEST(net_sim_udp)
{
    sim_start(3);
    struct socket *a = t_socket(H0, &udp_proto_ops, 0), *b = t_socket(H1, &udp_proto_ops, 0);
    struct socket *c = t_socket(&sim_hosts[2]->net, &udp_proto_ops, 0);
    int one = 1;
    u32 ip;
    u16 port;
    KEXPECT(!t_bind(a, 0, 1000) && !t_bind(b, 0, 2000) && !t_bind(c, IP(3), 2000));
    static const u32 sizes[] = {0, 1, 1471, 1472, 1473, 8000, 65507};
    for (u32 i = 0; i < ARRAY_SIZE(sizes); i++) {
        fill(big, sizes[i], i);
        KEXPECT_EQ(t_sendto(a, big, sizes[i], IP(2), 2000, 0), sizes[i]);
        KEXPECT_EQ(t_recvfrom(b, got, sizeof(got), 0, &ip, &port), sizes[i]);
        KEXPECT(!memcmp(big, got, sizes[i]) && ip == IP(1) && port == 1000);
    }
    KEXPECT_EQ(t_sendto(a, big, 65508, IP(2), 2000, 0), -EMSGSIZE);
    /* Broadcast needs permission and reaches everybody but the sender. */
    KEXPECT_EQ(t_sendto(a, "all", 3, IP(255), 2000, 0), -EACCES);
    KEXPECT_EQ(a->ops->setsockopt(a, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one)), 0);
    KEXPECT_EQ(t_sendto(a, "all", 3, IP(255), 2000, 0), 3);
    KEXPECT(t_recv(b, got, 10, 0) == 3 && t_recv(c, got, 10, 0) == 3);
    KEXPECT_EQ(t_sendto(a, "all", 3, IP_BROADCAST_BE, 2000, 0), 3);
    KEXPECT(t_recv(b, got, 10, 0) == 3 && t_recv(c, got, 10, 0) == 3);
    /* A closed port: ICMP error for a connected socket, none for others. */
    KEXPECT_EQ(t_sendto(a, "x", 1, IP(2), 2001, 0), 1);
    host_run_for(SEC);
    KEXPECT_EQ(a->error, 0);
    KEXPECT_EQ(t_connect(a, IP(2), 2001, 0), 0);
    KEXPECT_EQ(t_send(a, "x", 1, 0), 1);
    host_run_for(SEC);
    KEXPECT(udp_proto_ops.poll(a, NULL) & POLLERR);
    KEXPECT_EQ(t_recv(a, got, 10, 0), -ECONNREFUSED);
    /* Connected sockets accept only their peer. */
    KEXPECT_EQ(t_connect(a, IP(2), 2000, 0), 0);
    KEXPECT_EQ(t_sendto(c, "spoof", 5, IP(1), 1000, 0), 5);
    KEXPECT_EQ(t_sendto(b, "real", 4, IP(1), 1000, 0), 4);
    KEXPECT_EQ(t_recv(a, got, 10, 0), 4);
    /* The receive buffer is bounded, whatever arrives. */
    int small = 5000;
    KEXPECT_EQ(b->ops->setsockopt(b, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small)), 0);
    for (int i = 0; i < 100; i++) t_sendto(a, big, 500, IP(2), 2000, 0);
    host_run_for(SEC);
    struct isock *sk = b->sk;
    KEXPECT(sk->rxq_bytes <= 5000 && sk->rx_drops >= 90);
    t_close(a);
    t_close(b);
    t_close(c);
    KEXPECT_EQ(sim_bad_frames, 0);
    KEXPECT(sim_stop());
}

KTEST(net_sim_fragments)
{
    u8 f[1514] = {0};
    sim_start(2);
    struct socket *s = t_socket(H0, &udp_proto_ops, 0);
    KEXPECT_EQ(t_bind(s, 0, 9), 0);
    /* UDP datagram of 24 bytes in three pieces, last one first. */
    u8 udp[24] = {0, 9, 0, 9, 0, 24};
    for (u8 i = 8; i < 24; i++) udp[i] = i;
    static const u8 order[] = {2, 0, 0, 1};     /* one duplicate */
    for (u32 i = 0; i < 4; i++) {
        u32 k = order[i];
        u32 n = build_ip(f, IPPROTO_UDP, IP(9), IP(1), 77, (u16)(k | (k < 2 ? IP_MF : 0)), 8);
        memcpy(f + 34, udp + 8 * k, 8);
        sim_inject(sim_hosts[0], f, n);
    }
    KEXPECT_EQ(t_recv(s, got, 100, 0), 16);
    KEXPECT(!memcmp(got, udp + 8, 16));
    /* Overlap destroys the datagram. */
    u32 n = build_ip(f, IPPROTO_UDP, IP(9), IP(1), 78, IP_MF, 16);
    memcpy(f + 34, udp, 16);
    sim_inject(sim_hosts[0], f, n);
    n = build_ip(f, IPPROTO_UDP, IP(9), IP(1), 78, 1, 16);
    memcpy(f + 34, udp + 8, 16);
    sim_inject(sim_hosts[0], f, n);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(H0->reass_count, 0);
    KEXPECT_EQ(t_recv(s, got, 100, MSG_DONTWAIT), -EAGAIN);
    /* Beyond 64 KiB ("ping of death"). */
    n = build_ip(f, IPPROTO_UDP, IP(9), IP(1), 79, 0x1fff, 1000);
    sim_inject(sim_hosts[0], f, n);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(H0->reass_count, 0);
    /* Memory stays bounded and everything is forgotten after the timeout. */
    for (u32 i = 0; i < 2000; i++) {
        n = build_ip(f, IPPROTO_UDP, IP(9), IP(1), (u16)sim_random(),
                     (u16)(sim_random() % 100 | IP_MF), 1480);
        sim_inject(sim_hosts[0], f, n);
        if (i % 100 == 0) host_run_for(NSEC_PER_MSEC);
    }
    host_run_for(NSEC_PER_MSEC);
    KEXPECT(H0->reass_count <= 16 && H0->reass_bytes <= 512 * 1024);
    host_run_for(31 * SEC);
    KEXPECT_EQ(H0->reass_count, 0);
    KEXPECT_EQ(H0->reass_bytes, 0);
    t_close(s);
    KEXPECT(sim_stop());
}

KTEST(net_sim_icmp_errors)
{
    u8 f[128] = {0};
    sim_start(2);
    struct socket *raw = t_socket(H1, &raw_proto_ops, IPPROTO_ICMP);
    struct socket *cap = t_socket(H1, &packet_dgram_ops, htons(ETH_P_IP));
    KEXPECT(raw && cap);
    /* An unknown protocol sent by host 2 to host 1. */
    struct socket *other = t_socket(H1, &raw_proto_ops, 200);
    KEXPECT_EQ(t_sendto(other, "abcdefgh", 8, IP(1), 0, 0), 8);
    ssize_t n = t_recv(raw, got, sizeof(got), 0);
    KEXPECT_EQ(n, 20 + 8 + 28);
    KEXPECT(got[20] == ICMP_UNREACH && got[21] == UNREACH_PROTO && got[28 + 9] == 200);
    KEXPECT_EQ(t_recv(cap, got, sizeof(got), 0), 56);
    /* No error about an error, a broadcast or a source that is no host. */
    u64 before = sim_hosts[0]->nif.stats.tx_packets;
    u32 len = build_ip(f, IPPROTO_ICMP, IP(2), IP(1), 1, 0, 8);
    f[34] = ICMP_UNREACH;
    put16(f + 36, ntohs(csum(f + 34, 8)));
    sim_inject(sim_hosts[0], f, len);
    len = build_ip(f, 201, IP(2), IP(255), 1, 0, 8);
    memset(f, 0xff, 6);
    sim_inject(sim_hosts[0], f, len);
    len = build_ip(f, 201, t_ip(224, 0, 0, 1), IP(1), 1, 0, 8);
    sim_inject(sim_hosts[0], f, len);
    host_run_for(SEC);
    KEXPECT_EQ(sim_hosts[0]->nif.stats.tx_packets, before);
    /* Errors are rate limited. */
    len = build_ip(f, 201, IP(2), IP(1), 1, 0, 8);
    for (int i = 0; i < 1000; i++) sim_inject(sim_hosts[0], f, len);
    host_run_for(100 * NSEC_PER_MSEC);
    KEXPECT(sim_hosts[0]->nif.stats.tx_packets - before <= 120);
    t_close(raw);
    t_close(cap);
    t_close(other);
    KEXPECT(sim_stop());
}

KTEST(net_sim_packet_socket)
{
    sim_start(2);
    struct socket *p = t_socket(H0, &packet_raw_ops, htons(ETH_P_ALL));
    KEXPECT_EQ(p->ops->setsockopt(p, SOL_SOCKET, SO_BINDTODEVICE, "eth0", 4), 0);
    KEXPECT_EQ(p->ops->setsockopt(p, SOL_SOCKET, SO_BINDTODEVICE, "eth9", 4), -ENODEV);
    KEXPECT_EQ(ping(H0, IP(2), 64), 64);
    /* ARP request, reply, echo, echo reply. */
    static const u8 types[] = {PACKET_OUTGOING, PACKET_HOST, PACKET_OUTGOING, PACKET_HOST};
    for (int i = 0; i < 4; i++) {
        struct kmsg m = {.buf = got, .len = 2000};
        KEXPECT_EQ(p->ops->recvmsg(p, &m, 0), i < 2 ? 60 : 98);
        struct sockaddr_ll *ll = (void *)&m.name;
        KEXPECT(ll->sll_family == AF_PACKET && ll->sll_pkttype == types[i] && ll->sll_ifindex == 2);
        KEXPECT_EQ(ntohs(ll->sll_protocol), i < 2 ? ETH_P_ARP : ETH_P_IP);
    }
    /* An address probe as networkd sends it: sender 0.0.0.0. */
    struct socket *arp = t_socket(H0, &packet_dgram_ops, htons(ETH_P_ARP));
    u8 probe[28] = {0, 1, 8, 0, 6, 4, 0, 1, 2, 0, 0, 0, 0, 1};
    memcpy(probe + 24, (u8[]){10, 0, 0, 2}, 4);
    struct kmsg m = {.buf = probe, .len = 28, .namelen = sizeof(struct sockaddr_ll)};
    struct sockaddr_ll *ll = (void *)&m.name;
    *ll = (struct sockaddr_ll){.sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_ARP),
                               .sll_ifindex = 2, .sll_halen = 6, .sll_addr = {255, 255, 255, 255, 255, 255}};
    KEXPECT_EQ(arp->ops->sendmsg(arp, &m, 0), 28);
    KEXPECT_EQ(t_recv(arp, got, 100, 0), 46);
    KEXPECT(got[7] == 2 && !memcmp(got + 14, probe + 24, 4));
    t_close(p);
    t_close(arp);
    KEXPECT(sim_stop());
}

/* What a DHCP client needs from the stack before it has an address. */
KTEST(net_sim_unconfigured)
{
    sim_start(2);
    struct netif_config none = {.flags = NETIF_UP | NETIF_DHCP};
    KEXPECT_EQ(netif_configure(&sim_hosts[0]->nif, &none), 0);
    struct socket *c = t_socket(H0, &udp_proto_ops, 0), *s = t_socket(H1, &udp_proto_ops, 0);
    int one = 1;
    u32 ip;
    u16 port;
    KEXPECT(!t_bind(c, 0, 68) && !t_bind(s, 0, 67));
    c->ops->setsockopt(c, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    KEXPECT_EQ(c->ops->setsockopt(c, SOL_SOCKET, SO_BINDTODEVICE, "eth0", 5), 0);
    KEXPECT_EQ(t_sendto(c, "discover", 8, IP_BROADCAST_BE, 67, 0), 8);
    KEXPECT_EQ(t_recvfrom(s, got, 100, 0, &ip, &port), 8);
    KEXPECT(ip == 0 && port == 68);
    KEXPECT(t_sendto(c, "x", 1, IP(2), 67, 0) < 0);
    /* An answer sent to the offered address, which is not configured yet. */
    u8 f[100] = {0};
    u32 n = build_ip(f, IPPROTO_UDP, IP(2), IP(50), 5, 0, 13);
    put16(f + 34, 67);
    put16(f + 36, 68);
    put16(f + 38, 13);
    memcpy(f + 42, "offer", 5);
    sim_inject(sim_hosts[0], f, n);
    KEXPECT_EQ(t_recv(c, got, 100, 0), 5);
    /* Drivers may receive all the time; an interface that is down is deaf. */
    none.flags = 0;
    KEXPECT_EQ(netif_configure(&sim_hosts[0]->nif, &none), 0);
    u64 before = sim_hosts[0]->nif.stats.rx_packets;
    sim_inject(sim_hosts[0], f, n);
    host_run_for(10 * NSEC_PER_MSEC);
    KEXPECT_EQ(sim_hosts[0]->nif.stats.rx_packets, before);
    KEXPECT_EQ(t_recv(c, got, 100, MSG_DONTWAIT), -EAGAIN);
    t_close(c);
    t_close(s);
    KEXPECT(sim_stop());
}

KTEST(net_sim_link_changes)
{
    u8 mac[6];
    sim_start(2);
    KEXPECT_EQ(ping(H0, IP(2), 64), 64);
    netif_set_link(&sim_hosts[0]->nif, false);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT(!arp_lookup(&sim_hosts[0]->nif, IP(2), mac));
    KEXPECT_EQ(ping(H0, IP(2), 64) < 0, 1);
    u64 before = sim_hosts[0]->nif.stats.tx_packets;
    netif_set_link(&sim_hosts[0]->nif, true);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(sim_hosts[0]->nif.stats.tx_packets, before + 1);         /* announcement */
    KEXPECT_EQ(ping(H0, IP(2), 64), 64);
    KEXPECT(sim_stop());
}

/* Random and mutated packets: ASan and UBSan are the judges, and the host must
 * still work afterwards. */
KTEST(net_sim_fuzz)
{
    static u8 seeds[64][200];
    static u32 lens[64];
    sim_start(2);
    struct socket *l = t_listen(H0, 80, 16), *u = t_socket(H0, &udp_proto_ops, 0);
    struct socket *raw = t_socket(H0, &raw_proto_ops, IPPROTO_ICMP);
    KEXPECT(l && raw && !t_bind(u, 0, 53));
    static const u8 protos[] = {1, 6, 17, 6, 6, 0, 255, 1};
    for (u32 i = 0; i < 64; i++) {
        u32 n = sim_random() % 120;
        lens[i] = build_ip(seeds[i], protos[i % 8], IP(2), IP(1), (u16)i,
                           i % 5 == 0 ? (u16)sim_random() & 0x3fff : 0, n);
        for (u32 k = 0; k < n; k++) seeds[i][34 + k] = (u8)sim_random();
        if (protos[i % 8] == 6) put16(seeds[i] + 36, 80), seeds[i][46] = (u8)(5 + i % 3) << 4;
        if (protos[i % 8] == 17) put16(seeds[i] + 36, 53), put16(seeds[i] + 38, n), put16(seeds[i] + 40, 0);
    }
    for (u32 round = 0; round < 60000; round++) {
        u8 f[260];
        u32 k = sim_random() % 64, n = lens[k];
        memcpy(f, seeds[k], n);
        for (u32 m = sim_random() % 4; m; m--) f[12 + sim_random() % (n - 12)] = (u8)sim_random();
        if (sim_random() % 8 == 0) n = sim_random() % (n + 1);
        if (n >= 34 && sim_random() % 8) {      /* usually repair the checksums */
            u32 hlen = (f[14] & 15) * 4u;
            if (hlen >= 20 && 14 + hlen <= n) {
                put16(f + 24, 0);
                put16(f + 24, ntohs(csum(f + 14, hlen)));
                u8 *l4 = f + 14 + hlen;
                u32 len = n - 14 - hlen;
                u32 at = f[23] == 6 ? 16 : f[23] == 1 ? 2 : 0;
                if (at && len > at + 2) {
                    struct iphdr *ip = (void *)(f + 14);
                    u32 sum = f[23] == 6 ? csum_pseudo(ip->src_be, ip->dst_be, 6, (u16)len) : 0;
                    put16(l4 + at, 0);
                    put16(l4 + at, ntohs(csum_finish(csum_add(sum, l4, len))));
                }
            }
        }
        sim_inject(sim_hosts[0], f, n);
        if (round % 32 == 0) host_run_for(NSEC_PER_MSEC);
        while (t_recv(u, got, sizeof(got), MSG_DONTWAIT) >= 0) {}
        while (t_recv(raw, got, sizeof(got), MSG_DONTWAIT) >= 0) {}
        struct socket *c = t_accept(l, MSG_DONTWAIT, NULL);
        t_close(c);
    }
    t_close(l);
    t_close(u);
    t_close(raw);
    host_run_for(200 * SEC);
    KEXPECT_EQ(H0->tcp_count, 0);
    KEXPECT_EQ(sim_bad_frames, 0);
    KEXPECT_EQ(ping(H1, IP(1), 100), 100);
    KEXPECT(sim_stop());
}
