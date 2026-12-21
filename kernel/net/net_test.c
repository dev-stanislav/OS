/* Stack tests that need nothing but the loopback interface. */
#include <kernel/ktest.h>
#include <kernel/process.h>

#include "test_socket.h"

KTEST(net_checksum)
{
    /* The example of RFC 1071 and the header from RFC 1624 discussions. */
    static const u8 rfc[] = {0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7};
    static const u8 ip[] = {0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11,
                            0xb8, 0x61, 0xc0, 0xa8, 0x00, 0x01, 0xc0, 0xa8, 0x00, 0xc7};
    KEXPECT_EQ(csum(rfc, 8), htons(0x220d));
    KEXPECT_EQ(csum(ip, 20), 0);
    /* Splitting at any even offset gives the same sum. */
    u8 data[67];
    for (u32 i = 0; i < sizeof(data); i++) data[i] = (u8)(i * 37 + 200);
    for (u32 cut = 0; cut <= sizeof(data); cut += 2)
        KEXPECT_EQ(csum_finish(csum_add(csum_add(0, data, cut), data + cut, sizeof(data) - cut)),
                   csum(data, sizeof(data)));
    u8 ones[2048];
    memset(ones, 0xff, sizeof(ones));
    KEXPECT_EQ(csum(ones, sizeof(ones)), 0);
}

KTEST(net_ring)
{
    struct ring r = {0};
    u8 in[1000], out[1000];
    for (u32 i = 0; i < sizeof(in); i++) in[i] = (u8)(i ^ (i >> 5));
    KEXPECT(ring_reserve(&r, 4000, 0));
    r.head = 4096 - 300;                /* force wrapping */
    ring_put(&r, 0, in, 1000);
    r.len = 1000;
    ring_get(&r, 0, out, 1000);
    KEXPECT(!memcmp(in, out, 1000));
    KEXPECT(ring_reserve(&r, 5000, 1000));      /* grows, keeps contents */
    KEXPECT_EQ(r.cap, 8192);
    ring_drop(&r, 100);
    ring_get(&r, 0, out, 900);
    KEXPECT(!memcmp(in + 100, out, 900));
    KEXPECT_EQ(r.len, 900);
    ring_free(&r);
    KEXPECT_EQ(r.cap, 0);
}

KTEST(net_pbuf)
{
    struct pbuf *p = pbuf_alloc(10);
    KEXPECT(p != NULL);
    memset(p->data, 7, 10);
    memset(pbuf_push(p, 4), 9, 4);
    KEXPECT_EQ(p->len, 14);
    struct pbuf *c = pbuf_clone(p);
    KEXPECT(c && c->len == 14 && !memcmp(c->data, p->data, 14));
    bool ok = pbuf_pull(p, 14), too_much = pbuf_pull(p, 1);
    KEXPECT(ok && !too_much && p->len == 0);
    pbuf_free(p);
    pbuf_free(c);
    KEXPECT(pbuf_alloc(0x100000) == NULL);
}

KTEST(net_config)
{
    struct netif *lo = netif_find("lo");
    KEXPECT(lo != NULL && netif_next(NULL) == lo);
    struct netif_config cfg;
    netif_get_config(lo, &cfg);
    KEXPECT(cfg.ipv4[0] == 127 && cfg.netmask[0] == 255 && (cfg.flags & NETIF_UP));
    struct netif nif = {.name = "test0", .mac = {2, 0, 0, 0, 9, 9}};
    KEXPECT_EQ(netif_register(&nif), -EINVAL);      /* cannot transmit */
    nif.transmit = lo->transmit;
    KEXPECT_EQ(netif_register(&nif), 0);
    struct { u8 ip[4], mask[4], gw[4]; u32 mtu; int err; } cases[] = {
        {{192, 168, 77, 5}, {255, 255, 255, 0}, {192, 168, 77, 1}, 0, 0},
        {{192, 168, 77, 5}, {255, 255, 255, 0}, {192, 168, 78, 1}, 0, -EINVAL},
        {{192, 168, 77, 5}, {255, 0, 255, 0}, {0}, 0, -EINVAL},
        {{192, 168, 77, 5}, {0}, {0}, 0, -EINVAL},
        {{192, 168, 77, 0}, {255, 255, 255, 0}, {0}, 0, -EADDRNOTAVAIL},
        {{192, 168, 77, 255}, {255, 255, 255, 0}, {0}, 0, -EADDRNOTAVAIL},
        {{224, 0, 0, 1}, {255, 255, 255, 0}, {0}, 0, -EADDRNOTAVAIL},
        {{127, 0, 0, 2}, {255, 255, 255, 0}, {0}, 0, -EADDRNOTAVAIL},
        {{192, 168, 77, 5}, {255, 255, 255, 255}, {0}, 0, 0},
        {{192, 168, 77, 5}, {255, 255, 255, 0}, {0}, 9000, -EINVAL},
        {{192, 168, 77, 5}, {255, 255, 255, 0}, {0}, 100, -EINVAL},
        {{192, 168, 77, 5}, {255, 255, 255, 0}, {0}, 1400, 0},
    };
    int bad = -1;
    for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
        struct netif_config c = {.flags = NETIF_UP, .mtu = cases[i].mtu};
        memcpy(c.ipv4, cases[i].ip, 4);
        memcpy(c.netmask, cases[i].mask, 4);
        memcpy(c.gateway, cases[i].gw, 4);
        if (netif_configure(&nif, &c) != cases[i].err) bad = (int)i;
    }
    u32 mtu = nif.mtu;
    netif_unregister(&nif);
    KEXPECT_EQ(bad, -1);
    KEXPECT_EQ(mtu, 1400);
    KEXPECT(netif_find("test0") == NULL);
}

KTEST(net_udp_loopback)
{
    struct socket *a = t_socket(net_current, &udp_proto_ops, 0);
    struct socket *b = t_socket(net_current, &udp_proto_ops, 0);
    char buf[64];
    u32 ip = 0;
    u16 port = 0;
    KEXPECT(a && b);
    KEXPECT_EQ(t_bind(a, 0, 7071), 0);
    KEXPECT_EQ(t_bind(b, 0, 7071), -EADDRINUSE);
    KEXPECT_EQ(t_recv(a, buf, sizeof(buf), MSG_DONTWAIT), -EAGAIN);
    KEXPECT_EQ(t_sendto(b, "hello", 5, LOOPBACK_BE, 7071, 0), 5);
    KEXPECT_EQ(t_recvfrom(a, buf, sizeof(buf), 0, &ip, &port), 5);
    KEXPECT(!memcmp(buf, "hello", 5) && ip == LOOPBACK_BE && port >= 49152);
    KEXPECT_EQ(t_sendto(a, "answer", 6, ip, port, 0), 6);
    struct kmsg m = {.buf = buf, .len = 3};
    KEXPECT_EQ(b->ops->recvmsg(b, &m, 0), 3);
    KEXPECT(m.out_flags & MSG_TRUNC);
    a->rcv_timeout = 20 * NSEC_PER_MSEC;
    KEXPECT_EQ(t_recv(a, buf, sizeof(buf), 0), -EAGAIN);
    t_close(a);
    /* A connected socket learns that nobody listens. */
    KEXPECT_EQ(t_connect(b, LOOPBACK_BE, 7071, 0), 0);
    KEXPECT_EQ(t_send(b, "x", 1, 0), 1);
    KEXPECT_EQ(t_recv(b, buf, sizeof(buf), 0), -ECONNREFUSED);
    t_close(b);
}

KTEST(net_ping_loopback)
{
    struct socket *s = t_socket(net_current, &udp_proto_ops, IPPROTO_ICMP);
    u8 out[64] = {ICMP_ECHO, 0}, in[64];
    KEXPECT(s != NULL);
    out[7] = 5;
    for (u32 i = 8; i < 64; i++) out[i] = (u8)i;
    KEXPECT_EQ(t_sendto(s, out, 64, LOOPBACK_BE, 0, 0), 64);
    KEXPECT_EQ(t_recv(s, in, 64, 0), 64);
    KEXPECT(in[0] == ICMP_ECHO_REPLY && in[7] == 5 && !memcmp(in + 8, out + 8, 56));
    out[0] = ICMP_UNREACH;                      /* only echo is allowed */
    KEXPECT_EQ(t_sendto(s, out, 64, LOOPBACK_BE, 0, 0), -EPERM);
    t_close(s);
}

struct echo {
    struct socket *listener;
    bool done;
    struct waitq wait;
};
static void echo_server(void *arg)
{
    struct echo *e = arg;
    struct socket *c = t_accept(e->listener, 0, NULL);
    u8 *buf = kmalloc(8192);
    ssize_t n;
    while (c && buf && (n = t_recv(c, buf, 8192, 0)) > 0)
        if (t_send(c, buf, (size_t)n, 0) != n) break;
    t_close(c);
    kfree(buf);
    e->done = true;
    waitq_wake_all(&e->wait);
}
KTEST(net_tcp_loopback)
{
    struct echo e = {.listener = t_listen(net_current, 7072, 4)};
    struct socket *s = t_socket(net_current, &tcp_proto_ops, 0);
    u8 *buf = kmalloc(8192);
    waitq_init(&e.wait);
    KEXPECT(e.listener && s && buf);
    kthread_create("echo", echo_server, &e);
    KEXPECT_EQ(t_connect(s, LOOPBACK_BE, 7072, 0), 0);
    u32 errors = 0;
    for (u32 round = 0; round < 100; round++) {
        for (u32 i = 0; i < 8192; i++) buf[i] = (u8)(i * 7 + round);
        if (t_send(s, buf, 8192, 0) != 8192) errors++;
        memset(buf, 0, 8192);
        if (t_recv(s, buf, 8192, MSG_WAITALL) != 8192) errors++;
        for (u32 i = 0; i < 8192; i++) errors += buf[i] != (u8)(i * 7 + round);
    }
    KEXPECT_EQ(errors, 0);
    KEXPECT_EQ(s->ops->shutdown(s, SHUT_WR), 0);
    KEXPECT_EQ(t_send(s, buf, 1, 0), -EPIPE);
    KEXPECT_EQ(t_recv(s, buf, 1, 0), 0);        /* the server closed after our end */
    wait_event(&e.wait, e.done);
    t_close(s);
    t_close(e.listener);
    s = t_socket(net_current, &tcp_proto_ops, 0);
    KEXPECT_EQ(t_connect(s, LOOPBACK_BE, 7072, 0), -ECONNREFUSED);
    t_close(s);
    kfree(buf);
}
