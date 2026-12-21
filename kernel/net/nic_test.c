/* Network card tests against QEMU's user network (10.0.2.0/24, gateway and
 * DHCP server 10.0.2.2).  They run over every Ethernet interface, one at a
 * time, and do nothing on a machine without one.
 *
 * `nictcp=PORT` on the command line names a TCP echo server on the host. */
#define LOG_CHANNEL "nictest"
#include <kernel/init.h>
#include <kernel/ktest.h>
#include <kernel/dev.h>
#include <kernel/time.h>

#include "test_socket.h"

#define GATEWAY t_ip(10, 0, 2, 2)

static struct netif *next_card(struct netif *nif)
{
    do nif = netif_next(nif);
    while (nif && (nif->features & NIF_LOOPBACK));
    return nif;
}
/* Brings the interface up and waits for the carrier. */
static bool card_up(struct netif *nif, bool address)
{
    struct netif_config cfg = {.flags = NETIF_UP};
    memcpy(cfg.name, nif->name, sizeof(cfg.name));
    if (address) {
        memcpy(cfg.ipv4, (u8[]){10, 0, 2, 15}, 4);
        memcpy(cfg.netmask, (u8[]){255, 255, 255, 0}, 4);
        memcpy(cfg.gateway, (u8[]){10, 0, 2, 2}, 4);
    }
    if (netif_configure(nif, &cfg)) return false;
    for (int i = 0; i < 600 && !nif->link; i++) thread_sleep_ns(10 * NSEC_PER_MSEC);
    return nif->link;
}
static void card_down(struct netif *nif)
{
    struct netif_config cfg = {0};
    memcpy(cfg.name, nif->name, sizeof(cfg.name));
    netif_configure(nif, &cfg);
}

/* --- Ping: ARP, both rings wrapping, fragments ------------------------------- */
struct ping {
    u8 type, code;
    u16 csum, id, seq_be;
    u8 data[];
};
static bool ping_send(struct socket *s, struct ping *p, u16 seq, size_t n)
{
    memset(p, 0, sizeof(*p));
    p->type = 8;
    p->seq_be = htons(seq);
    for (size_t i = 0; i < n; i++) p->data[i] = (u8)(i * 31 + seq);
    return t_sendto(s, p, sizeof(*p) + n, GATEWAY, 0, 0) == (ssize_t)(sizeof(*p) + n);
}
static bool ping_check(const struct ping *p, ssize_t got, u16 seq, size_t n)
{
    if (got != (ssize_t)(sizeof(*p) + n) || p->type != 0 || p->seq_be != htons(seq)) return false;
    for (size_t i = 0; i < n; i++)
        if (p->data[i] != (u8)(i * 31 + seq)) return false;
    return true;
}
static const char *ping_card(struct socket *s, struct ping *p)
{
    static const u16 sizes[] = {0, 1, 17, 18, 19, 56, 1471, 1472, 1473, 4000, 8000};
    u16 seq = 1;
    for (size_t i = 0; i < ARRAY_SIZE(sizes); i++, seq++) {
        if (!ping_send(s, p, seq, sizes[i])) return "send";
        if (!ping_check(p, t_recv(s, p, 9000, 0), seq, sizes[i])) return "reply";
    }
    /* More frames than any ring has slots, several in flight. */
    for (int round = 0; round < 100; round++, seq += 8) {
        for (u16 k = 0; k < 8; k++)
            if (!ping_send(s, p, seq + k, 100 + 170u * k)) return "burst send";
        for (u16 k = 0; k < 8; k++)
            if (!ping_check(p, t_recv(s, p, 9000, 0), seq + k, 100 + 170u * k)) return "burst reply";
    }
    return NULL;
}
KTEST(nic_ping)
{
    for (struct netif *nif = next_card(NULL); nif; nif = next_card(nif)) {
        struct socket *s = NULL;
        struct ping *p = kmalloc(9000);
        const char *error = "link";
        u64 start = ktime_ns();
        if (p && card_up(nif, true)) {
            error = "socket";
            s = t_socket(net_current, &udp_proto_ops, IPPROTO_ICMP);
            if (s) {
                s->rcv_timeout = 3 * NSEC_PER_SEC;
                error = ping_card(s, p);
            }
        }
        t_close(s);
        kfree(p);
        kinfo("%s (%s, %pM): ping %s, %llu frames out, %llu in, %llu ms", nif->name, nif->driver,
              nif->mac, error ? error : "ok", (unsigned long long)nif->stats.tx_packets,
              (unsigned long long)nif->stats.rx_packets,
              (unsigned long long)((ktime_ns() - start) / NSEC_PER_MSEC));
        card_down(nif);
        if (error) {
            ktest_fail(__FILE__, __LINE__, "%s: %s", nif->driver, error);
            return;
        }
        KEXPECT_EQ(nif->stats.tx_errors + nif->stats.rx_errors, 0);
    }
}

/* --- DHCP: broadcasts without an address ----------------------------------------- */
static size_t dhcp_message(u8 *m, const u8 mac[6], u32 xid, u8 type, u32 address)
{
    static const u8 magic[4] = {99, 130, 83, 99}, server[6] = {54, 4, 10, 0, 2, 2};
    memset(m, 0, 300);
    m[0] = m[1] = 1;
    m[2] = 6;
    memcpy(m + 4, &xid, 4);
    m[10] = 0x80;                       /* answer by broadcast */
    memcpy(m + 28, mac, 6);
    memcpy(m + 236, magic, 4);
    u8 *o = m + 240;
    *o++ = 53, *o++ = 1, *o++ = type;
    if (address) {
        *o++ = 50, *o++ = 4;
        memcpy(o, &address, 4), o += 4;
        memcpy(o, server, 6), o += 6;
    }
    *o = 255;
    return 300;
}
/* Sends one message and returns the type of the answer, 0 for none. */
static u8 dhcp_talk(struct socket *s, struct netif *nif, u32 xid, u8 type, u32 *address)
{
    u8 m[600];
    for (int attempt = 0; attempt < 3; attempt++) {
        size_t n = dhcp_message(m, nif->mac, xid, type, *address);
        if (t_sendto(s, m, n, 0xffffffff, 67, 0) != (ssize_t)n) return 0;
        ssize_t got = t_recv(s, m, sizeof(m), 0);
        if (got < 243 || memcmp(m + 4, &xid, 4) || m[240] != 53) continue;
        memcpy(address, m + 16, 4);
        return m[242];
    }
    return 0;
}
KTEST(nic_dhcp)
{
    for (struct netif *nif = next_card(NULL); nif; nif = next_card(nif)) {
        u32 xid, address = 0;
        int one = 1;
        u8 offer = 0, ack = 0;
        random_bytes(&xid, sizeof(xid));
        struct socket *s = card_up(nif, false) ? t_socket(net_current, &udp_proto_ops, 0) : NULL;
        if (s) {
            s->rcv_timeout = 2 * NSEC_PER_SEC;
            if (!s->ops->setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one)) &&
                !s->ops->setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, nif->name, strlen(nif->name)) &&
                !t_bind(s, 0, 68)) {
                offer = dhcp_talk(s, nif, xid, 1, &address);
                if (offer == 2) ack = dhcp_talk(s, nif, xid, 3, &address);
            }
        }
        t_close(s);
        card_down(nif);
        kinfo("%s (%s): offer %u, answer %u, address %pI4", nif->name, nif->driver, offer, ack, &address);
        KEXPECT_EQ(offer, 2);
        KEXPECT_EQ(ack, 5);
        KEXPECT_EQ(ntohl(address) >> 8, 0x0a0002);
    }
}

/* --- TCP to a program on the host --------------------------------------------------- */
#define TCP_TOTAL (2u << 20)
static u8 tcp_byte(u32 at) { return (u8)(at * 13 + (at >> 8) * 7 + (at >> 16)); }

static const char *tcp_echo(struct socket *s, u8 *buf, size_t size)
{
    u32 sent = 0, received = 0;
    u64 progress = ktime_ns();
    while (received < TCP_TOTAL) {
        bool moved = false;
        if (sent < TCP_TOTAL) {
            u32 n = MIN((u32)size, TCP_TOTAL - sent);
            for (u32 i = 0; i < n; i++) buf[i] = tcp_byte(sent + i);
            ssize_t r = t_send(s, buf, n, MSG_DONTWAIT);
            if (r < 0 && r != -EAGAIN) return "send";
            if (r > 0) sent += (u32)r, moved = true;
            if (sent == TCP_TOTAL && s->ops->shutdown(s, SHUT_WR)) return "shutdown";
        }
        ssize_t r = t_recv(s, buf, size, MSG_DONTWAIT);
        if (r == 0) return "early end";
        if (r < 0 && r != -EAGAIN) return "receive";
        for (ssize_t i = 0; i < r; i++)
            if (buf[i] != tcp_byte(received + (u32)i)) return "content";
        if (r > 0) received += (u32)r, moved = true;
        if (moved) progress = ktime_ns();
        else if (ktime_ns() - progress > 10 * NSEC_PER_SEC) return "stalled";
        else thread_sleep_ns(NSEC_PER_MSEC);
    }
    return t_recv(s, buf, size, 0) == 0 ? NULL : "end of stream";
}
KTEST(nic_tcp)
{
    char port[8];
    u32 number = 0;
    if (!cmdline_value("nictcp", port, sizeof(port))) return;
    for (const char *c = port; *c >= '0' && *c <= '9'; c++) number = number * 10 + (u32)(*c - '0');
    KEXPECT(number > 0 && number < 65536);
    for (struct netif *nif = next_card(NULL); nif; nif = next_card(nif)) {
        struct socket *s = NULL;
        u8 *buf = kmalloc(16384);
        const char *error = "link";
        u64 start = ktime_ns();
        if (buf && card_up(nif, true)) {
            error = "connect";
            s = t_socket(net_current, &tcp_proto_ops, 0);
            if (s) {
                s->rcv_timeout = s->snd_timeout = 10 * NSEC_PER_SEC;
                start = ktime_ns();
                if (!t_connect(s, GATEWAY, (u16)number, 0)) error = tcp_echo(s, buf, 16384);
            }
        }
        t_close(s);
        kfree(buf);
        kinfo("%s (%s): tcp %s, %u KiB each way in %llu ms", nif->name, nif->driver, error ? error : "ok",
              TCP_TOTAL >> 10, (unsigned long long)((ktime_ns() - start) / NSEC_PER_MSEC));
        card_down(nif);
        if (error) {
            ktest_fail(__FILE__, __LINE__, "%s: %s", nif->driver, error);
            return;
        }
    }
}
