/* TCP between simulated hosts, on good and bad networks. */
#include "sim.h"

#include <kernel/ktest.h>

#define H0 (&sim_hosts[0]->net)
#define H1 (&sim_hosts[1]->net)
#define IP(n) t_ip(10, 0, 0, n)
#define SEC NSEC_PER_SEC
#define MS NSEC_PER_MSEC

static u8 pattern(u32 seed, u32 i) { return (u8)((i * 167 + (i >> 8) * 13 + (i >> 16)) ^ seed); }
static struct tcp_sock *tcb(struct socket *s) { return s->sk; }
static u32 state(struct socket *s) { return tcb(s)->state; }

/* --- Bulk transfer ------------------------------------------------------------------ */
struct xfer {
    struct socket *s;
    u32 bytes, chunk, seed;
    u64 pause;
    bool send, close_after;
    ssize_t result;             /* bytes moved, or an error */
    bool corrupt;
};
static void run_xfer(void *arg)
{
    struct xfer *x = arg;
    u8 *buf = kmalloc(x->chunk);
    u32 done = 0;
    x->corrupt = false;
    while (done < x->bytes) {
        u32 n = MIN(x->chunk, x->bytes - done);
        if (x->send)
            for (u32 i = 0; i < n; i++) buf[i] = pattern(x->seed, done + i);
        ssize_t r = x->send ? t_send(x->s, buf, n, 0) : t_recv(x->s, buf, n, 0);
        if (r <= 0) {
            x->result = r;
            kfree(buf);
            return;
        }
        if (!x->send)
            for (u32 i = 0; i < (u32)r; i++) x->corrupt |= buf[i] != pattern(x->seed, done + i);
        done += (u32)r;
        if (x->pause) host_run_for(x->pause);
    }
    if (x->send && x->close_after) x->s->ops->shutdown(x->s, SHUT_WR);
    if (!x->send && t_recv(x->s, buf, 1, 0) != 0) x->corrupt = true;    /* exactly the end */
    x->result = done;
    kfree(buf);
}
/* A connected pair: *a on host 0 (client), *b on host 1. */
static bool connect_pair(struct socket **a, struct socket **b)
{
    struct socket *l = t_listen(H1, 80, 8);
    *a = t_socket(H0, &tcp_proto_ops, 0);
    *b = NULL;
    int err = t_connect(*a, IP(2), 80, 0);
    if (!err) *b = t_accept(l, 0, NULL);
    t_close(l);
    return *b != NULL;
}
static bool wait_state(struct socket *s, u32 want, u64 ns)
{
    for (u64 end = ktime_ns() + ns; ktime_ns() < end; host_run_for(MS))
        if (state(s) == want) return true;
    return state(s) == want;
}

/* Full duplex transfer; returns virtual milliseconds or -1. */
static s64 transfer(u32 bytes)
{
    struct socket *a, *b;
    /* On very bad networks address resolution may fail, which is honest. */
    for (int tries = 0; !connect_pair(&a, &b); tries++) {
        t_close(a);
        if (tries == 5) return -1;
    }
    struct xfer x[4] = {
        {.s = a, .bytes = bytes, .chunk = 10000, .seed = 1, .send = true, .close_after = true},
        {.s = b, .bytes = bytes, .chunk = 7777, .seed = 1},
        {.s = b, .bytes = bytes, .chunk = 3000, .seed = 2, .send = true, .close_after = true},
        {.s = a, .bytes = bytes, .chunk = 20000, .seed = 2},
    };
    struct sim_task t[4];
    u64 start = ktime_ns();
    for (int i = 0; i < 4; i++) sim_spawn(&t[i], "xfer", run_xfer, &x[i]);
    bool ok = true;
    for (int i = 0; i < 4; i++) {
        ok &= sim_join(&t[i], 3600 * SEC);
        ok &= x[i].result == (ssize_t)bytes && !x[i].corrupt;
        if (!ok) klog(LOG_WARN, "sim", "task %d: done %d result %ld corrupt %d", i, t[i].done, (long)x[i].result, x[i].corrupt);
        if (!ok) break;
    }
    s64 ms = (s64)((ktime_ns() - start) / MS);
    t_close(a);
    t_close(b);
    return ok ? ms : -1;
}
#define EXPECT_CLEAN_STOP()                                                    \
    do {                                                                       \
        KEXPECT_EQ(sim_bad_frames, 0);                                         \
        sim_link = (struct sim_link){.delay_ns = MS};                          \
        host_run_for(400 * SEC);                                               \
        for (int __h = 0; __h < SIM_HOSTS; __h++)                              \
            if (sim_hosts[__h]) KEXPECT_EQ(sim_hosts[__h]->net.tcp_count, 0);  \
        KEXPECT(sim_stop());                                                   \
    } while (0)

KTEST(tcp_sim_bulk_clean)
{
    sim_start(2);
    s64 ms = transfer(4 << 20);
    klog(LOG_INFO, "sim", "4 MiB each way in %lld ms", (long long)ms);
    KEXPECT(ms > 0 && ms < 2000);
    KEXPECT_EQ(H0->mib.tcp_retransmits + H1->mib.tcp_retransmits, 0);
    /* Two segments per ACK, not one, and no flood of tiny segments. */
    KEXPECT(sim_frames < 2 * (4 << 20) / 1460 * 2);
    EXPECT_CLEAN_STOP();
}
static void lossy(u32 loss, u32 bytes, s64 limit_ms)
{
    sim_start(2);
    sim_link.loss = loss;
    sim_link.delay_ns = 5 * MS;
    s64 ms = transfer(bytes);
    klog(LOG_INFO, "sim", "loss %u%%: %u KiB each way in %lld ms, %llu+%llu retransmits (%llu fast)", loss / 10,
         bytes / 1024, (long long)ms, (unsigned long long)H0->mib.tcp_retransmits,
         (unsigned long long)H1->mib.tcp_retransmits,
         (unsigned long long)(H0->mib.tcp_fast_retransmits + H1->mib.tcp_fast_retransmits));
    KEXPECT(ms > 0 && ms < limit_ms);
    KEXPECT(H0->mib.tcp_fast_retransmits + H1->mib.tcp_fast_retransmits > 0);
    EXPECT_CLEAN_STOP();
}
KTEST(tcp_sim_loss_1) { lossy(10, 2 << 20, 60 * 1000); }
KTEST(tcp_sim_loss_5) { lossy(50, 1 << 20, 120 * 1000); }
KTEST(tcp_sim_loss_10) { lossy(100, 512 << 10, 240 * 1000); }
KTEST(tcp_sim_loss_20) { lossy(200, 256 << 10, 1200 * 1000); }

KTEST(tcp_sim_chaos)
{
    for (u32 seed = 1; seed <= 12; seed++) {
        sim_start(2);
        sim_seed(seed * 7919);
        sim_link = (struct sim_link){.loss = 30, .duplicate = 50, .reorder = 100, .corrupt = 20,
                                     .delay_ns = 3 * MS, .jitter_ns = seed % 3 * 2 * MS};
        KEXPECT(transfer(200000) > 0);
        KEXPECT(H0->mib.tcp_rx_bad + H0->mib.ip_rx_bad + H1->mib.tcp_rx_bad + H1->mib.ip_rx_bad > 0);
        EXPECT_CLEAN_STOP();
    }
}
KTEST(tcp_sim_small_buffers)
{
    sim_start(2);
    struct socket *a, *b, *l = t_listen(H1, 80, 1);
    int size = 4096;
    KEXPECT(!l->ops->setsockopt(l, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size)));
    a = t_socket(H0, &tcp_proto_ops, 0);
    KEXPECT(!a->ops->setsockopt(a, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)));
    KEXPECT_EQ(t_connect(a, IP(2), 80, 0), 0);
    b = t_accept(l, 0, NULL);
    struct xfer x[2] = {{.s = a, .bytes = 300000, .chunk = 100000, .seed = 3, .send = true, .close_after = true},
                        {.s = b, .bytes = 300000, .chunk = 100, .seed = 3, .pause = MS / 10}};
    struct sim_task t[2];
    for (int i = 0; i < 2; i++) sim_spawn(&t[i], "xfer", run_xfer, &x[i]);
    KEXPECT(sim_join(&t[0], 600 * SEC) && sim_join(&t[1], 600 * SEC));
    KEXPECT(x[1].result == 300000 && !x[1].corrupt);
    KEXPECT(tcb(b)->rcv.cap <= 4096);
    t_close(a), t_close(b), t_close(l);
    EXPECT_CLEAN_STOP();
}

/* --- Opening ------------------------------------------------------------------------------- */
KTEST(tcp_sim_connect_errors)
{
    sim_start(2);
    struct socket *s = t_socket(H0, &tcp_proto_ops, 0);
    KEXPECT_EQ(t_connect(s, IP(2), 81, 0), -ECONNREFUSED);
    KEXPECT_EQ(t_connect(s, t_ip(9, 9, 9, 9), 81, 0), -ENETUNREACH);
    u64 start = ktime_ns();
    KEXPECT_EQ(t_connect(s, IP(99), 81, 0), -EHOSTUNREACH);     /* ARP gives up */
    KEXPECT(ktime_ns() - start < 6 * SEC);
    /* The same socket succeeds later. */
    struct socket *l = t_listen(H1, 81, 1);
    KEXPECT_EQ(t_connect(s, IP(2), 81, 0), 0);
    KEXPECT_EQ(t_connect(s, IP(2), 81, 0), -EISCONN);
    t_close(s);
    /* Silence: all SYNs are lost. */
    s = t_socket(H0, &tcp_proto_ops, 0);
    sim_link.loss = 1000;
    start = ktime_ns();
    KEXPECT_EQ(t_connect(s, IP(2), 81, 0), -ETIMEDOUT);
    KEXPECT(ktime_ns() - start > 60 * SEC && ktime_ns() - start < 200 * SEC);
    s->snd_timeout = 3 * SEC;
    KEXPECT_EQ(t_connect(s, IP(2), 81, 0), -EINPROGRESS);
    t_close(s);
    t_close(l);
    EXPECT_CLEAN_STOP();
}
KTEST(tcp_sim_nonblocking_connect)
{
    sim_start(2);
    struct socket *l = t_listen(H1, 80, 4), *s = t_socket(H0, &tcp_proto_ops, 0);
    KEXPECT_EQ(t_connect(s, IP(2), 80, O_NONBLOCK), -EINPROGRESS);
    KEXPECT_EQ(t_connect(s, IP(2), 80, O_NONBLOCK), -EALREADY);
    KEXPECT_EQ(tcp_proto_ops.poll(s, NULL), 0);
    KEXPECT_EQ(t_send(s, "x", 1, MSG_DONTWAIT), -EAGAIN);
    KEXPECT_EQ(tcp_proto_ops.poll(l, NULL), 0);
    host_run_for(20 * MS);
    KEXPECT_EQ(tcp_proto_ops.poll(s, NULL), POLLOUT);
    KEXPECT_EQ(tcp_proto_ops.poll(l, NULL), POLLIN);
    int err = 5;
    size_t len = sizeof(err);
    KEXPECT(!s->ops->getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len) && err == 0);
    struct socket *c = t_accept(l, MSG_DONTWAIT, NULL);
    KEXPECT(c != NULL);
    KEXPECT(t_accept(l, MSG_DONTWAIT, &err) == NULL && err == -EAGAIN);
    KEXPECT_EQ(t_recv(s, &err, 1, MSG_DONTWAIT), -EAGAIN);
    KEXPECT_EQ(t_send(c, "hi", 2, 0), 2);
    host_run_for(20 * MS);
    KEXPECT_EQ(tcp_proto_ops.poll(s, NULL), POLLOUT | POLLIN);
    struct sockaddr_storage sa, ca;
    KEXPECT(c->ops->getname(c, &ca, true) == sizeof(struct sockaddr_in));
    KEXPECT(s->ops->getname(s, &sa, false) == sizeof(struct sockaddr_in));
    KEXPECT(!memcmp(&sa, &ca, sizeof(struct sockaddr_in)));
    struct si_socket info = {0};
    s->ops->info(s, &info);
    KEXPECT(info.state == TCP_ESTABLISHED && info.rport == 80 && info.rx_queued == 2);
    t_close(s), t_close(c);
    /* Refused: reported once through SO_ERROR. */
    s = t_socket(H0, &tcp_proto_ops, 0);
    KEXPECT_EQ(t_connect(s, IP(2), 82, O_NONBLOCK), -EINPROGRESS);
    host_run_for(20 * MS);
    KEXPECT(tcp_proto_ops.poll(s, NULL) & (POLLERR | POLLOUT));
    KEXPECT(!s->ops->getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len) && err == ECONNREFUSED);
    KEXPECT(!s->ops->getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len) && err == 0);
    t_close(s), t_close(l);
    EXPECT_CLEAN_STOP();
}
struct open_arg { struct socket *s; u32 ip; u16 port; int err; };
static void do_connect(void *arg)
{
    struct open_arg *o = arg;
    o->err = t_connect(o->s, o->ip, o->port, 0);
}
KTEST(tcp_sim_simultaneous_open_close)
{
    sim_start(2);
    sim_link.delay_ns = 50 * MS;
    host_run_for(SEC);
    struct socket *a = t_socket(H0, &tcp_proto_ops, 0), *b = t_socket(H1, &tcp_proto_ops, 0);
    KEXPECT(!t_bind(a, 0, 5001) && !t_bind(b, 0, 5002));
    struct open_arg x = {a, IP(2), 5002, 1}, y = {b, IP(1), 5001, 1};
    struct sim_task t[2];
    /* Resolve the addresses first so that the SYNs really cross. */
    struct socket *u = t_socket(H0, &udp_proto_ops, 0);
    t_sendto(u, "x", 1, IP(2), 9, 0);
    host_run_for(SEC);
    t_close(u);
    sim_spawn(&t[0], "a", do_connect, &x);
    sim_spawn(&t[1], "b", do_connect, &y);
    KEXPECT(sim_join(&t[0], 10 * SEC) && sim_join(&t[1], 10 * SEC));
    KEXPECT(x.err == 0 && y.err == 0);
    KEXPECT(state(a) == TCP_ESTABLISHED && state(b) == TCP_ESTABLISHED);
    char c[4];
    KEXPECT(t_send(a, "ab", 2, 0) == 2 && t_recv(b, c, 4, 0) == 2 && c[1] == 'b');
    KEXPECT(t_send(b, "cd", 2, 0) == 2 && t_recv(a, c, 4, 0) == 2 && c[1] == 'd');
    host_run_for(SEC);
    /* Both FINs cross: FIN_WAIT1 -> CLOSING -> TIME_WAIT on both sides. */
    KEXPECT(!a->ops->shutdown(a, SHUT_RDWR) && !b->ops->shutdown(b, SHUT_RDWR));
    host_run_for(60 * MS);
    KEXPECT(state(a) == TCP_CLOSING && state(b) == TCP_CLOSING);
    host_run_for(200 * MS);
    KEXPECT(state(a) == TCP_TIME_WAIT && state(b) == TCP_TIME_WAIT);
    host_run_for(61 * SEC);
    KEXPECT(state(a) == TCP_CLOSE && state(b) == TCP_CLOSE);
    t_close(a), t_close(b);
    EXPECT_CLEAN_STOP();
}

/* --- Closing ---------------------------------------------------------------------------------- */
KTEST(tcp_sim_half_close)
{
    struct socket *a, *b;
    char buf[32];
    sim_start(2);
    KEXPECT(connect_pair(&a, &b));
    KEXPECT_EQ(t_send(a, "request", 7, 0), 7);
    KEXPECT_EQ(a->ops->shutdown(a, SHUT_WR), 0);
    KEXPECT_EQ(t_recv(b, buf, sizeof(buf), MSG_WAITALL), 7);
    KEXPECT_EQ(t_recv(b, buf, sizeof(buf), 0), 0);
    KEXPECT(state(b) == TCP_CLOSE_WAIT && wait_state(a, TCP_FIN_WAIT2, 5 * MS));
    KEXPECT(tcp_proto_ops.poll(b, NULL) == (POLLIN | POLLOUT) && tcp_proto_ops.poll(a, NULL) == 0);
    host_run_for(300 * SEC);                    /* no hurry while a is open */
    for (int i = 0; i < 10; i++) {
        KEXPECT_EQ(t_send(b, "response", 8, 0), 8);
        KEXPECT_EQ(t_recv(a, buf, 8, MSG_WAITALL), 8);
    }
    KEXPECT_EQ(t_send(a, "x", 1, 0), -EPIPE);
    t_close(b);
    KEXPECT_EQ(t_recv(a, buf, 8, 0), 0);
    KEXPECT(wait_state(a, TCP_TIME_WAIT, SEC));
    host_run_for(5 * MS);
    KEXPECT_EQ(H1->tcp_count, 0);               /* LAST_ACK finished */
    t_close(a);
    EXPECT_CLEAN_STOP();
}
KTEST(tcp_sim_reset)
{
    struct socket *a, *b;
    char buf[32];
    sim_start(2);
    /* Closing with unread data aborts the connection. */
    KEXPECT(connect_pair(&a, &b));
    KEXPECT_EQ(t_send(a, "never read", 10, 0), 10);
    KEXPECT_EQ(t_send(b, "data", 4, 0), 4);
    host_run_for(20 * MS);
    t_close(b);
    host_run_for(20 * MS);
    KEXPECT_EQ(state(a), TCP_CLOSE);
    KEXPECT_EQ(t_recv(a, buf, 32, 0), 4);       /* what had arrived is not lost */
    KEXPECT_EQ(t_recv(a, buf, 32, 0), -ECONNRESET);
    KEXPECT_EQ(t_recv(a, buf, 32, 0), 0);
    KEXPECT_EQ(t_send(a, "x", 1, 0), -EPIPE);
    t_close(a);
    /* Data for a socket that is closed completely. */
    KEXPECT(connect_pair(&a, &b));
    t_close(b);
    host_run_for(20 * MS);
    KEXPECT_EQ(state(a), TCP_CLOSE_WAIT);
    KEXPECT_EQ(t_send(a, "late", 4, 0), 4);
    host_run_for(20 * MS);
    KEXPECT_EQ(t_send(a, "later", 5, 0), -EPIPE);
    t_close(a);

    /* RFC 5961: only the exact sequence number resets a connection. */
    KEXPECT(connect_pair(&a, &b));
    struct tcp_sock *t = tcb(a);
    u8 f[54] = {2, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 2, 8, 0};
    struct iphdr *ip = (void *)(f + 14);
    struct tcphdr *th = (void *)(f + 34);
    *ip = (struct iphdr){.ver_ihl = 0x45, .len_be = htons(40), .ttl = 9, .proto = 6, .src_be = IP(2), .dst_be = IP(1)};
    ip->csum = csum(ip, 20);
    struct { u32 seq; u8 flags; bool dead; } tries[] = {
        {t->rcv_nxt + 1000, TH_RST, false}, {t->rcv_nxt - 1, TH_RST, false},
        {t->rcv_nxt + 0x40000000, TH_RST, false}, {t->rcv_nxt + 5, TH_SYN, false},
        {t->rcv_nxt, TH_SYN, false}, {t->rcv_nxt, TH_RST, true}};
    for (u32 i = 0; i < ARRAY_SIZE(tries); i++) {
        *th = (struct tcphdr){.sport_be = htons(80), .dport_be = a->sk ? t->sk.lport_be : 0,
                              .seq_be = htonl(tries[i].seq), .off = 0x50, .flags = tries[i].flags};
        th->csum = csum_finish(csum_add(csum_pseudo(IP(2), IP(1), 6, 20), th, 20));
        sim_inject(sim_hosts[0], f, 54);
        host_run_for(20 * MS);
        KEXPECT_EQ(state(a) == TCP_CLOSE, tries[i].dead);
    }
    KEXPECT(H0->mib.tcp_challenge_acks >= 3);
    KEXPECT_EQ(t_recv(a, buf, 32, 0), -ECONNRESET);
    t_close(a), t_close(b);
    EXPECT_CLEAN_STOP();
}
KTEST(tcp_sim_lost_fin)
{
    sim_start(2);
    sim_link.loss = 400;
    for (int i = 0; i < 15; i++) {
        struct socket *a = NULL, *b = NULL;
        for (int k = 0; k < 20 && !connect_pair(&a, &b); k++) t_close(a);
        KEXPECT(b != NULL);
        t_send(a, "bye", 3, 0);
        t_close(a);
        char buf[8];
        KEXPECT_EQ(t_recv(b, buf, 8, MSG_WAITALL), 3);
        t_close(b);
    }
    sim_link.loss = 0;
    EXPECT_CLEAN_STOP();
}
KTEST(tcp_sim_dead_peer)
{
    struct socket *a, *b;
    char c;
    sim_start(2);
    KEXPECT(connect_pair(&a, &b));
    int on = 1, idle = 30, intvl = 5, cnt = 3;
    a->ops->setsockopt(a, SOL_SOCKET, SO_KEEPALIVE, &on, 4);
    KEXPECT(!a->ops->setsockopt(a, IPPROTO_TCP, TCP_KEEPIDLE, &idle, 4));
    KEXPECT(!a->ops->setsockopt(a, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, 4));
    KEXPECT(!a->ops->setsockopt(a, IPPROTO_TCP, TCP_KEEPCNT, &cnt, 4));
    KEXPECT_EQ(a->ops->setsockopt(a, IPPROTO_TCP, TCP_KEEPCNT, &(int){0}, 4), -EINVAL);
    /* A living peer answers the probes. */
    host_run_for(500 * SEC);
    KEXPECT_EQ(state(a), TCP_ESTABLISHED);
    KEXPECT(sim_frames > 20 && sim_frames < 100);
    /* Cable cut: keepalive on one side, retransmission timeout on the other. */
    sim_link.loss = 1000;
    KEXPECT_EQ(t_send(b, "x", 1, 0), 1);
    u64 start = ktime_ns();
    KEXPECT_EQ(t_recv(a, &c, 1, 0), -ETIMEDOUT);
    KEXPECT(ktime_ns() - start < 60 * SEC);
    KEXPECT_EQ(t_recv(b, &c, 1, 0), -EHOSTUNREACH);     /* ARP noticed it, too */
    KEXPECT(ktime_ns() - start < 900 * SEC);
    t_close(a), t_close(b);
    EXPECT_CLEAN_STOP();
}

/* --- Flow control --------------------------------------------------------------------------------- */
static u32 data_frames;
static bool count_data(struct netif *from, const u8 *f, u32 len)
{
    (void)from;
    if (f[23] == 6 && len > 54 + 12) data_frames++;
    return false;
}
KTEST(tcp_sim_zero_window)
{
    struct socket *a, *b;
    static u8 buf[1 << 20];
    sim_start(2);
    KEXPECT(connect_pair(&a, &b));
    u32 sent = 0;
    for (u32 i = 0; i < sizeof(buf); i++) buf[i] = pattern(9, i);
    /* The reader sleeps: everything both buffers can hold, then EAGAIN. */
    for (int i = 0; i < 2000; i++) {
        ssize_t n = t_send(a, buf + sent, MIN(sizeof(buf) - sent, 5000u), MSG_DONTWAIT);
        if (n > 0) sent += (u32)n;
        else KEXPECT_EQ(n, -EAGAIN);
        host_run_for(MS);
    }
    KEXPECT(sent >= 370000 && sent <= 128 * 1024 + 256 * 1024);
    KEXPECT(tcb(a)->snd_wnd < 1460 && !(tcp_proto_ops.poll(a, NULL) & POLLOUT));
    /* The peer answers probes, so the connection lives for ever; few packets. */
    u32 frames = sim_frames;
    host_run_for(3600 * SEC);
    KEXPECT_EQ(state(a), TCP_ESTABLISHED);
    KEXPECT(sim_frames - frames > 50 && sim_frames - frames < 600);
    /* The window update is lost: a probe must discover the space. */
    sim_link.loss = 1000;
    static u8 got[1 << 20];
    KEXPECT_EQ(t_recv(b, got, 200000, MSG_WAITALL), 200000);
    sim_link.loss = 0;
    KEXPECT_EQ(t_recv(b, got + 200000, sent - 200000, MSG_WAITALL), sent - 200000);
    KEXPECT(!memcmp(buf, got, sent));
    t_close(a), t_close(b);
    EXPECT_CLEAN_STOP();
}
KTEST(tcp_sim_nagle_delack)
{
    struct socket *a, *b;
    char buf[100];
    sim_start(2);
    sim_link.delay_ns = 10 * MS;
    KEXPECT(connect_pair(&a, &b));
    /* One small segment in flight; the rest is collected. */
    sim_link.hook = count_data;
    data_frames = 0;
    for (int i = 0; i < 50; i++) KEXPECT_EQ(t_send(a, "0123456789abcdef", 16, 0), 16);
    host_run_for(SEC);
    KEXPECT_EQ(data_frames, 2);
    int on = 1;
    KEXPECT_EQ(a->ops->setsockopt(a, IPPROTO_TCP, TCP_NODELAY, &on, 4), 0);
    data_frames = 0;
    for (int i = 0; i < 9; i++) KEXPECT_EQ(t_send(a, "0123456789abcdef", 16, 0), 16);
    host_run_for(SEC);
    KEXPECT_EQ(data_frames, 9);
    while (t_recv(b, buf, 100, MSG_DONTWAIT) > 0) {}
    /* An answer carries the acknowledgement: 2 frames per round trip. */
    u32 frames = sim_frames;
    for (int i = 0; i < 100; i++) {
        t_send(a, "ping", 4, 0);
        KEXPECT_EQ(t_recv(b, buf, 100, 0), 4);
        t_send(b, "pong", 4, 0);
        KEXPECT_EQ(t_recv(a, buf, 100, 0), 4);
    }
    KEXPECT(sim_frames - frames <= 201);
    t_close(a), t_close(b);
    EXPECT_CLEAN_STOP();
}

/* --- Many connections, ports ------------------------------------------------------------------------ */
struct client { u32 id; u32 rounds, errors; };
static void many_client(void *arg)
{
    struct client *c = arg;
    for (u32 r = 0; r < c->rounds; r++) {
        struct socket *s = t_socket(H0, &tcp_proto_ops, 0);
        u32 v = c->id * 1000 + r, w = 0;
        if (t_connect(s, IP(2), 80, 0) || t_send(s, &v, 4, 0) != 4 ||
            t_recv(s, &w, 4, MSG_WAITALL) != 4 || w != ~v)
            c->errors++;
        t_close(s);
    }
}
static void many_worker(void *arg)
{
    struct socket *c = arg;
    u32 v;
    if (t_recv(c, &v, 4, MSG_WAITALL) == 4) {
        v = ~v;
        t_send(c, &v, 4, 0);
    }
    t_recv(c, &v, 4, 0);        /* let the client close first */
    t_close(c);
}
static void many_server(void *arg)
{
    struct socket *l = arg, *c;
    while ((c = t_accept(l, 0, NULL))) kthread_create("worker", many_worker, c);
}
KTEST(tcp_sim_many_connections)
{
    enum { CLIENTS = 40 };
    static struct client c[CLIENTS];
    static struct sim_task t[CLIENTS];
    sim_start(2);
    sim_link.loss = 20;
    struct socket *l = t_listen(H1, 80, 16);
    struct sim_task server;
    sim_spawn(&server, "server", many_server, l);
    for (u32 i = 0; i < CLIENTS; i++) {
        c[i] = (struct client){i, 25, 0};
        sim_spawn(&t[i], "client", many_client, &c[i]);
    }
    u32 errors = 0;
    for (u32 i = 0; i < CLIENTS; i++) {
        KEXPECT(sim_join(&t[i], 3000 * SEC));
        errors += c[i].errors;
    }
    KEXPECT_EQ(errors, 0);
    KEXPECT(H0->tcp_timewait <= 512);
    /* Stop the server: listeners cannot be shut down, so make it fail. */
    net_lock(H1);
    tcp_done(tcb(l), 0);
    net_unlock(H1);
    KEXPECT(sim_join(&server, SEC));
    t_close(l);
    sim_link.loss = 0;
    EXPECT_CLEAN_STOP();
}
KTEST(tcp_sim_backlog)
{
    enum { N = 12 };
    struct socket *s[N], *c[N];
    sim_start(2);
    struct socket *l = t_listen(H1, 80, 4);
    for (int i = 0; i < N; i++) {
        s[i] = t_socket(H0, &tcp_proto_ops, 0);
        KEXPECT_EQ(t_connect(s[i], IP(2), 80, O_NONBLOCK), -EINPROGRESS);
    }
    host_run_for(500 * MS);
    KEXPECT_EQ(tcb(l)->accept_count, 4);
    /* Waiting clients get their turn as soon as there is room. */
    for (int i = 0; i < N; i++) {
        c[i] = t_accept(l, 0, NULL);
        KEXPECT(c[i] != NULL);
        KEXPECT_EQ(t_send(c[i], "k", 1, 0), 1);
    }
    for (int i = 0; i < N; i++) {
        char k;
        KEXPECT_EQ(t_recv(s[i], &k, 1, 0), 1);
        t_close(s[i]), t_close(c[i]);
    }
    /* A flood of SYNs from nowhere: bounded, and clients still get through. */
    u8 f[54] = {2, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 0x99, 8, 0};
    struct iphdr *ip = (void *)(f + 14);
    struct tcphdr *th = (void *)(f + 34);
    for (u32 i = 0; i < 3000; i++) {
        *ip = (struct iphdr){.ver_ihl = 0x45, .len_be = htons(40), .ttl = 9, .proto = 6, .src_be = htonl(0x0a000100 + i), .dst_be = IP(2)};
        ip->csum = csum(ip, 20);
        *th = (struct tcphdr){.sport_be = htons((u16)(1000 + i)), .dport_be = htons(80), .seq_be = sim_random(), .off = 0x50, .flags = TH_SYN};
        th->csum = csum_finish(csum_add(csum_pseudo(ip->src_be, ip->dst_be, 6, 20), th, 20));
        sim_inject(sim_hosts[1], f, 54);
        if (i % 10 == 0) host_run_for(MS);
    }
    KEXPECT(tcb(l)->syn_count <= 8 && H1->mib.tcp_syn_dropped > 2000);
    struct socket *late = t_socket(H0, &tcp_proto_ops, 0);
    KEXPECT_EQ(t_connect(late, IP(2), 80, 0), 0);
    t_close(late);
    /* Closing the listener resets clients nobody accepted. */
    late = t_socket(H0, &tcp_proto_ops, 0);
    KEXPECT_EQ(t_connect(late, IP(2), 80, 0), 0);
    t_close(l);
    char k;
    KEXPECT_EQ(t_recv(late, &k, 1, 0), -ECONNRESET);
    t_close(late);
    EXPECT_CLEAN_STOP();
}
KTEST(tcp_sim_port_reuse)
{
    struct socket *a, *b;
    int one = 1;
    sim_start(2);
    KEXPECT(connect_pair(&a, &b));
    struct sockaddr_storage name;
    a->ops->getname(a, &name, false);
    u16 port = ntohs(((struct sockaddr_in *)&name)->sin_port);
    t_close(b);                                 /* the server ends in TIME_WAIT */
    host_run_for(20 * MS);
    t_close(a);
    host_run_for(20 * MS);
    KEXPECT_EQ(H1->tcp_timewait, 1);
    struct socket *l = t_socket(H1, &tcp_proto_ops, 0), *l2;
    KEXPECT_EQ(t_bind(l, 0, 80), -EADDRINUSE);
    l->ops->setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, 4);
    KEXPECT_EQ(t_bind(l, 0, 80), 0);
    KEXPECT_EQ(l->ops->listen(l, 5), 0);
    KEXPECT(t_listen(H1, 80, 5) == NULL);       /* also with SO_REUSEADDR */
    l2 = t_socket(H1, &tcp_proto_ops, 0);
    KEXPECT_EQ(t_bind(l2, IP(77), 80), -EADDRNOTAVAIL);
    t_close(l2);
    /* The same address pair again: TIME_WAIT gives way to the new SYN, at
     * worst after a reset and one retransmission. */
    a = t_socket(H0, &tcp_proto_ops, 0);
    KEXPECT_EQ(t_bind(a, 0, port), 0);
    KEXPECT_EQ(t_connect(a, IP(2), 80, 0), 0);
    b = t_accept(l, 0, NULL);
    KEXPECT(b && t_send(b, "new", 3, 0) == 3);
    char buf[8];
    KEXPECT_EQ(t_recv(a, buf, 8, 0), 3);
    /* Explicitly bound twice to the same destination. */
    struct socket *c = t_socket(H0, &tcp_proto_ops, 0);
    a->ops->setsockopt(a, SOL_SOCKET, SO_REUSEADDR, &one, 4);
    c->ops->setsockopt(c, SOL_SOCKET, SO_REUSEADDR, &one, 4);
    KEXPECT_EQ(t_bind(c, 0, port), 0);
    KEXPECT_EQ(t_connect(c, IP(2), 80, 0), -EADDRNOTAVAIL);
    t_close(a), t_close(b), t_close(c), t_close(l);
    EXPECT_CLEAN_STOP();
}

/* --- Path MTU --------------------------------------------------------------------------------------------- */
/* A router with a 1000 byte link in the middle (answers from host 2). */
static bool silent_router;
static bool narrow_link(struct netif *from, const u8 *f, u32 len)
{
    if (len <= 1014 || f[23] != 6 || !(f[20] & 0x40)) return len > 1014 && f[23] == 6 && 0;
    if (silent_router || from != &sim_hosts[0]->nif) return true;
    u8 r[14 + 20 + 8 + 28];
    memcpy(r, f + 6, 6), memcpy(r + 6, f, 6);
    r[12] = 8, r[13] = 0;
    struct iphdr *ip = (void *)(r + 14);
    const struct iphdr *bad = (const void *)(f + 14);
    *ip = (struct iphdr){.ver_ihl = 0x45, .len_be = htons(56), .ttl = 60, .proto = 1, .src_be = bad->dst_be, .dst_be = bad->src_be};
    ip->csum = csum(ip, 20);
    struct icmphdr *icmp = (void *)(r + 34);
    *icmp = (struct icmphdr){.type = ICMP_UNREACH, .code = UNREACH_FRAG, .frag = {0, htons(1000)}};
    memcpy(icmp + 1, bad, 28);
    icmp->csum = csum(icmp, 36);
    sim_inject(sim_hosts[0], r, sizeof(r));
    return true;
}
KTEST(tcp_sim_path_mtu)
{
    for (int pass = 0; pass < 2; pass++) {
        struct socket *a, *b;
        sim_start(2);
        silent_router = pass == 1;              /* a black hole: DF is given up */
        KEXPECT(connect_pair(&a, &b));
        sim_link.hook = narrow_link;
        struct xfer x[2] = {{.s = a, .bytes = 300000, .chunk = 9000, .seed = 5, .send = true, .close_after = true},
                            {.s = b, .bytes = 300000, .chunk = 9000, .seed = 5}};
        struct sim_task t[2];
        for (int i = 0; i < 2; i++) sim_spawn(&t[i], "xfer", run_xfer, &x[i]);
        KEXPECT(sim_join(&t[0], 100 * SEC) && sim_join(&t[1], 100 * SEC));
        KEXPECT(x[1].result == 300000 && !x[1].corrupt);
        if (pass == 0) KEXPECT_EQ(tcb(a)->mss, 960);
        else KEXPECT(!tcb(a)->df);
        t_close(a), t_close(b);
        EXPECT_CLEAN_STOP();
    }
}
KTEST(tcp_sim_no_memory)
{
    /* Allocation failures anywhere may break connections, never the host. */
    for (u32 n = 1; n < 400; n += 3) {
        struct socket *a, *b;
        sim_start(2);
        struct socket *l = t_listen(H1, 80, 2);
        a = t_socket(H0, &tcp_proto_ops, 0);
        host_fail_alloc_after(n);
        a->snd_timeout = 20 * SEC;
        if (!t_connect(a, IP(2), 80, 0)) {
            b = t_accept(l, MSG_DONTWAIT, NULL);
            u8 buf[3000];
            memset(buf, 1, sizeof(buf));
            for (int i = 0; i < 20; i++) t_send(a, buf, sizeof(buf), MSG_DONTWAIT);
            host_run_for(SEC);
            while (b && t_recv(b, buf, sizeof(buf), MSG_DONTWAIT) > 0) {}
            t_close(b);
        }
        host_fail_alloc_after(0);
        t_close(a), t_close(l);
        EXPECT_CLEAN_STOP();
    }
}
/* An attacker who can see and forge everything: the connection may suffer,
 * memory limits and invariants must not. */
KTEST(tcp_sim_forged_segments)
{
    for (u32 seed = 1; seed <= 40; seed++) {
        struct socket *a, *b;
        sim_start(2);
        sim_seed(seed);
        KEXPECT(connect_pair(&a, &b));
        for (u32 i = 0; i < 2000 && state(a) != TCP_CLOSE; i++) {
            struct tcp_sock *t = tcb(a);
            u8 f[54 + 40 + 600] = {2, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 2, 8, 0};
            struct iphdr *ip = (void *)(f + 14);
            struct tcphdr *th = (void *)(f + 34);
            u32 opt = sim_random() % 11 * 4, n = sim_random() % 600;
            for (u32 k = 54; k < sizeof(f); k++) f[k] = (u8)(k % 7 ? sim_random() : sim_random() % 4);
            *ip = (struct iphdr){.ver_ihl = 0x45, .len_be = htons((u16)(40 + opt + n)), .ttl = 9, .proto = 6,
                                 .src_be = IP(2), .dst_be = IP(1)};
            ip->csum = csum(ip, 20);
            u8 flags = sim_random() % 40 ? TH_ACK : (u8)sim_random();
            *th = (struct tcphdr){.sport_be = htons(80), .dport_be = t->sk.lport_be,
                                  .seq_be = htonl(t->rcv_nxt + sim_random() % 3000 - 700 + (sim_random() % 9 ? 0 : 260000)),
                                  .ack_be = htonl(t->snd_max - sim_random() % 1000),
                                  .off = (u8)((5 + opt / 4) << 4), .flags = flags, .win_be = (u16)sim_random()};
            th->csum = csum_finish(csum_add(csum_pseudo(IP(2), IP(1), 6, (u16)(20 + opt + n)), th, 20 + opt + n));
            sim_inject(sim_hosts[0], f, 54 + opt + n);
            if (i % 5 == 0) t_send(a, f, sim_random() % 600 + 1, MSG_DONTWAIT);
            if (i % 90 == 0) t_recv(a, f, sizeof(f), MSG_DONTWAIT);
            if (i % 4 == 0) host_run_for(MS);
            KEXPECT(t->rcv.len <= t->sk.rcvbuf && t->rcv.cap <= SOCKBUF_MAX && t->snd.len <= t->sk.sndbuf);
            KEXPECT(t->ooo_count <= TCP_MAX_OOO && SEQ_LEQ(t->snd_una, t->snd_max) &&
                    SEQ_LEQ(t->snd_una, t->snd_nxt) && SEQ_LEQ(t->rcv_nxt, t->rcv_adv));
            for (u32 k = 0; k < t->ooo_count; k++)
                KEXPECT(SEQ_LT(t->ooo[k].start, t->ooo[k].end) && SEQ_GT(t->ooo[k].start, t->rcv_nxt) &&
                        (k == 0 || SEQ_LT(t->ooo[k - 1].end, t->ooo[k].start)));
        }
        t_close(a), t_close(b);
        EXPECT_CLEAN_STOP();
    }
}
KTEST(tcp_sim_capture)
{
    /* For Wireshark; the frames are checked by sim_verify_frame() as well. */
    sim_start(2);
    sim_capture("build/host/net-capture.pcap");
    sim_link.loss = 20;
    KEXPECT(transfer(100000) > 0);
    EXPECT_CLEAN_STOP();
}
