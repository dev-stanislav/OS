/* DHCP state machine and configuration file, with a simulated server. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../../services/networkd/config.h"
#include "../../../../services/networkd/dhcp.h"

static int failures, checks;
#define CHECK(c)                                                               \
    do {                                                                       \
        checks++;                                                              \
        if (!(c)) failures++, printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
    } while (0)

static uint32_t ip(int a, int b, int c, int d)
{
    uint8_t x[4] = {(uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d};
    uint32_t v;
    memcpy(&v, x, 4);
    return v;
}
static const uint8_t mac[6] = {0x52, 0x54, 0, 0x12, 0x34, 0x56};

/* Finds an option in a client packet. */
static const uint8_t *option(const uint8_t *p, size_t n, uint8_t code, uint8_t *len)
{
    for (size_t i = 240; i < n && p[i] != 255;) {
        if (p[i] == 0) {
            i++;
            continue;
        }
        if (p[i] == code) {
            *len = p[i + 1];
            return p + i + 2;
        }
        i += 2u + p[i + 1];
    }
    return NULL;
}
static int type_of(const struct dhcp_action *a)
{
    uint8_t len = 0;
    const uint8_t *t = a->what & DHCP_ACT_SEND ? option(a->packet, a->length, 53, &len) : NULL;
    return t && len == 1 ? t[0] : 0;
}
/* Server answer to the client packet in a. */
static size_t answer(const struct dhcp_action *a, int type, uint32_t address, uint32_t lease, uint8_t *out)
{
    memset(out, 0, 600);
    memcpy(out, a->packet, 240);
    out[0] = 2;
    memcpy(out + 16, &address, 4);
    uint8_t *o = out + 240;
    uint32_t server = ip(10, 0, 2, 2), mask = ip(255, 255, 255, 0), dns = ip(10, 0, 2, 3);
    *o++ = 53, *o++ = 1, *o++ = (uint8_t)type;
    *o++ = 54, *o++ = 4, memcpy(o, &server, 4), o += 4;
    if (type != DHCP_NAK) {
        *o++ = 1, *o++ = 4, memcpy(o, &mask, 4), o += 4;
        *o++ = 3, *o++ = 8, memcpy(o, &server, 4), memcpy(o + 4, &dns, 4), o += 8;
        *o++ = 6, *o++ = 4, memcpy(o, &dns, 4), o += 4;
        *o++ = 51, *o++ = 4, *o++ = (uint8_t)(lease >> 24), *o++ = (uint8_t)(lease >> 16),
        *o++ = (uint8_t)(lease >> 8), *o++ = (uint8_t)lease;
    }
    *o++ = 255;
    return (size_t)(o - out);
}
/* Runs a client to the bound state; returns the time. */
static uint64_t bind_client(struct dhcp_client *c, uint64_t now, uint32_t lease)
{
    struct dhcp_action a;
    uint8_t p[600];
    dhcp_start(c, now);
    dhcp_timer(c, now, &a);
    size_t n = answer(&a, DHCP_OFFER, ip(10, 0, 2, 15), lease, p);
    dhcp_receive(c, now, p, n, &a);
    n = answer(&a, DHCP_ACK, ip(10, 0, 2, 15), lease, p);
    dhcp_receive(c, now, p, n, &a);
    dhcp_checked(c, now, false, &a);
    CHECK(a.what == DHCP_ACT_CONFIGURE && c->state == DHCP_BOUND);
    return now;
}

static void test_exchange(void)
{
    struct dhcp_client c;
    struct dhcp_action a, b;
    uint8_t p[600], len;
    dhcp_init(&c, mac, "minios", 42);
    dhcp_timer(&c, 5000, &a);
    CHECK(a.what == 0 && c.deadline == UINT64_MAX);     /* not started */
    dhcp_start(&c, 5000);
    dhcp_timer(&c, 5000, &a);
    CHECK(type_of(&a) == DHCP_DISCOVER && a.dest_ip == 0xffffffff && a.length >= 300);
    CHECK(a.packet[0] == 1 && a.packet[10] == 0x80 && !memcmp(a.packet + 28, mac, 6));
    CHECK(option(a.packet, a.length, 50, &len) == NULL && option(a.packet, a.length, 54, &len) == NULL);
    const uint8_t *name = option(a.packet, a.length, 12, &len);
    CHECK(name && len == 6 && !memcmp(name, "minios", 6));

    /* Wrong transaction, wrong address, wrong type: ignored. */
    size_t n = answer(&a, DHCP_OFFER, ip(10, 0, 2, 15), 86400, p);
    p[4] ^= 1;
    dhcp_receive(&c, 5010, p, n, &b);
    CHECK(b.what == 0 && c.state == DHCP_SELECTING);
    p[4] ^= 1, p[30] ^= 1;
    dhcp_receive(&c, 5010, p, n, &b);
    CHECK(b.what == 0);
    n = answer(&a, DHCP_ACK, ip(10, 0, 2, 15), 86400, p);
    dhcp_receive(&c, 5010, p, n, &b);
    CHECK(b.what == 0);

    n = answer(&a, DHCP_OFFER, ip(10, 0, 2, 15), 86400, p);
    dhcp_receive(&c, 5010, p, n, &b);
    CHECK(type_of(&b) == DHCP_REQUEST && c.state == DHCP_REQUESTING);
    const uint8_t *req = option(b.packet, b.length, 50, &len), *srv = option(b.packet, b.length, 54, &len);
    CHECK(req && srv && !memcmp(req, "\x0a\0\x02\x0f", 4) && !memcmp(srv, "\x0a\0\x02\x02", 4));
    CHECK(!memcmp(b.packet + 4, a.packet + 4, 4));      /* same transaction */
    n = answer(&b, DHCP_ACK, ip(10, 0, 2, 15), 86400, p);
    dhcp_receive(&c, 5020, p, n, &a);
    CHECK(a.what == DHCP_ACT_CHECK);
    dhcp_checked(&c, 6000, false, &a);
    CHECK(a.what == DHCP_ACT_CONFIGURE && c.state == DHCP_BOUND);
    CHECK(c.lease.address == ip(10, 0, 2, 15) && c.lease.netmask == ip(255, 255, 255, 0) &&
          c.lease.gateway == ip(10, 0, 2, 2) && c.lease.dns == ip(10, 0, 2, 3));
    CHECK(c.deadline == c.started + 43200000);

    /* Renewal at T1: unicast, with the address in ciaddr. */
    uint64_t t = c.deadline;
    dhcp_timer(&c, t, &a);
    CHECK(type_of(&a) == DHCP_REQUEST && a.dest_ip == ip(10, 0, 2, 2) && c.state == DHCP_RENEWING);
    CHECK(!memcmp(a.packet + 12, "\x0a\0\x02\x0f", 4) && a.packet[10] == 0 &&
          !option(a.packet, a.length, 50, &len) && !option(a.packet, a.length, 54, &len));
    n = answer(&a, DHCP_ACK, ip(10, 0, 2, 15), 86400, p);
    dhcp_receive(&c, t + 5, p, n, &b);
    CHECK(b.what == 0 && c.state == DHCP_BOUND && c.deadline == t + 43200000);  /* nothing changed */
    /* The next one is ignored until T2, then broadcast, then the end. */
    int unicast = 0, broadcast = 0;
    while (c.state == DHCP_BOUND || c.state == DHCP_RENEWING || c.state == DHCP_REBINDING) {
        t = c.deadline;
        dhcp_timer(&c, t, &a);
        if (a.what & DHCP_ACT_SEND) *(a.dest_ip == 0xffffffff ? &broadcast : &unicast) += 1;
        CHECK(unicast + broadcast < 100);
        if (unicast + broadcast >= 100) return;
    }
    CHECK(unicast > 3 && broadcast > 3 && a.what == DHCP_ACT_UNCONFIGURE);
    CHECK(t == c.expires_at && c.state == DHCP_INIT);
}

static void test_no_server(void)
{
    struct dhcp_client c;
    struct dhcp_action a;
    dhcp_init(&c, mac, "", 7);
    dhcp_start(&c, 0);
    int discovers = 0, fallbacks = 0;
    uint64_t at = 0;
    while (c.deadline < 600000) {
        uint64_t now = c.deadline;
        dhcp_timer(&c, now, &a);
        if (type_of(&a) == DHCP_DISCOVER) discovers++;
        if (a.what & DHCP_ACT_FALLBACK) fallbacks++, at = now;
    }
    CHECK(fallbacks == 1 && at > 20000 && at < 40000);
    CHECK(discovers > 16 && discovers < 40);            /* goes on, slowly */
    /* A server appears later. */
    dhcp_timer(&c, c.deadline, &a);
    while (type_of(&a) != DHCP_DISCOVER) dhcp_timer(&c, c.deadline, &a);
    uint8_t p[600];
    size_t n = answer(&a, DHCP_OFFER, ip(192, 168, 1, 9), 3600, p);
    dhcp_receive(&c, c.deadline - 500, p, n, &a);
    CHECK(type_of(&a) == DHCP_REQUEST);
}

static void test_refusals(void)
{
    struct dhcp_client c;
    struct dhcp_action a, b;
    uint8_t p[600], len;
    dhcp_init(&c, mac, "x", 9);
    /* NAK during a request: start again. */
    dhcp_start(&c, 0);
    dhcp_timer(&c, 0, &a);
    size_t n = answer(&a, DHCP_OFFER, ip(10, 0, 2, 15), 600, p);
    dhcp_receive(&c, 1, p, n, &a);
    n = answer(&a, DHCP_NAK, 0, 0, p);
    dhcp_receive(&c, 2, p, n, &b);
    CHECK(b.what == 0 && c.state == DHCP_INIT && c.deadline == 1002);
    /* No answer to the request: discover again. */
    dhcp_timer(&c, 1002, &a);
    n = answer(&a, DHCP_OFFER, ip(10, 0, 2, 15), 600, p);
    dhcp_receive(&c, 1003, p, n, &a);
    int requests = 1;
    while (c.state == DHCP_REQUESTING) {
        dhcp_timer(&c, c.deadline, &a);
        requests += type_of(&a) == DHCP_REQUEST;
    }
    CHECK(requests == 4 && c.state == DHCP_INIT);
    /* Address conflict: decline and wait. */
    dhcp_timer(&c, c.deadline, &a);
    n = answer(&a, DHCP_OFFER, ip(10, 0, 2, 15), 600, p);
    dhcp_receive(&c, 100000, p, n, &a);
    n = answer(&a, DHCP_ACK, ip(10, 0, 2, 15), 600, p);
    dhcp_receive(&c, 100000, p, n, &a);
    dhcp_checked(&c, 100700, true, &b);
    CHECK(type_of(&b) == DHCP_DECLINE && option(b.packet, b.length, 50, &len) &&
          option(b.packet, b.length, 54, &len) && c.deadline == 110700);
    /* NAK during renewal takes the address away. */
    uint64_t t = bind_client(&c, 200000, 600);
    dhcp_timer(&c, t + 300000, &a);
    CHECK(c.state == DHCP_RENEWING);
    n = answer(&a, DHCP_NAK, 0, 0, p);
    dhcp_receive(&c, t + 300001, p, n, &b);
    CHECK(b.what == DHCP_ACT_UNCONFIGURE && c.state == DHCP_INIT);
}

static void test_reboot(void)
{
    struct dhcp_client c;
    struct dhcp_action a, b;
    uint8_t p[600], len;
    dhcp_init(&c, mac, "x", 11);
    bind_client(&c, 1000, 7200);
    dhcp_stop(&c);                                      /* cable unplugged */
    dhcp_timer(&c, 5000, &a);
    CHECK(a.what == 0);
    dhcp_start(&c, 60000);
    dhcp_timer(&c, 60000, &a);
    CHECK(type_of(&a) == DHCP_REQUEST && option(a.packet, a.length, 50, &len) &&
          !option(a.packet, a.length, 54, &len) && a.dest_ip == 0xffffffff);
    size_t n = answer(&a, DHCP_NAK, 0, 0, p);
    dhcp_receive(&c, 60010, p, n, &b);                  /* another network */
    CHECK(b.what == DHCP_ACT_UNCONFIGURE && c.state == DHCP_INIT);
    bind_client(&c, 100000, 120);
    dhcp_stop(&c);
    dhcp_start(&c, 300000);                             /* lease expired meanwhile */
    dhcp_timer(&c, 300000, &a);
    CHECK(type_of(&a) == DHCP_DISCOVER);
    bind_client(&c, 400000, 0xffffffff);
    CHECK(c.deadline == UINT64_MAX);
}

static void test_parser(void)
{
    struct dhcp_client c;
    struct dhcp_action a;
    struct dhcp_reply r;
    uint8_t p[600];
    dhcp_init(&c, mac, "x", 3);
    dhcp_start(&c, 0);
    dhcp_timer(&c, 0, &a);
    size_t n = answer(&a, DHCP_OFFER, ip(172, 16, 5, 5), 100, p);
    CHECK(dhcp_parse(p, n, c.xid, mac, &r) && r.lease.gateway == 0);    /* not on our network */
    CHECK(r.lease.t1 == 50 && r.lease.t2 == 87);
    for (size_t cut = 0; cut < 250; cut++) CHECK(!dhcp_parse(p, cut, c.xid, mac, &r) || cut >= 243);
    n = answer(&a, DHCP_OFFER, ip(224, 0, 0, 1), 100, p);
    CHECK(!dhcp_parse(p, n, c.xid, mac, &r));
    /* Options continued in the file field. */
    memset(p + 240, 0, 360);
    memcpy(p + 16, "\x0a\0\0\x05", 4);
    memcpy(p + 240, "\x34\1\1\xff", 4);
    memcpy(p + 108, "\x35\1\2\x01\4\xff\xff\xff\x80\xff", 10);
    CHECK(dhcp_parse(p, 300, c.xid, mac, &r) && r.type == DHCP_OFFER &&
          r.lease.netmask == ip(255, 255, 255, 128) && r.lease.seconds == 3600);
    /* Random damage: no crash, and never an unusable address. */
    srand(1);
    for (int i = 0; i < 300000; i++) {
        n = answer(&a, i & 1 ? DHCP_OFFER : DHCP_ACK, ip(10, 0, 0, 7), (uint32_t)rand(), p);
        for (int k = rand() % 6; k; k--) p[(k & 1 ? 240 : 0) + rand() % 240] = (uint8_t)rand();
        size_t m = (size_t)rand() % (n + 1);
        uint8_t *exact = malloc(m + 1);
        memcpy(exact, p, m);
        if (dhcp_parse(exact, m, c.xid, mac, &r) && r.type != DHCP_NAK) {
            uint8_t first = ((uint8_t *)&r.lease.address)[0];
            CHECK(first != 0 && first != 127 && first < 224 && r.lease.t1 < r.lease.t2 &&
                  r.lease.t2 < r.lease.seconds && r.lease.netmask);
        }
        free(exact);
    }
    uint32_t seen = 0;
    for (unsigned i = 0; i < 1000; i++) {
        uint32_t v = link_local_address(mac, i);
        uint8_t b[4];
        memcpy(b, &v, 4);
        CHECK(b[0] == 169 && b[1] == 254 && b[2] >= 1 && b[2] <= 254);
        CHECK(v != seen);
        seen = v;
    }
}

static void test_config(void)
{
    static const char text[] =
        "# general\nmode = dhcp\ndns=1.1.1.1\n\n"
        "eth0.mode = static   # office\n eth0.address = 192.168.1.20/24\r\n"
        "eth0.gateway=192.168.1.1\neth0.mtu = 1400\neth1.mode=off\n"
        "eth2.mode=static\neth3.address = 300.1.1.1\neth3.colour = blue\n";
    struct net_settings s;
    char error[100];
    config_lookup(text, sizeof(text) - 1, "eth0", &s, error, sizeof(error));
    CHECK(s.mode == MODE_STATIC && s.address == ip(192, 168, 1, 20) && s.netmask == ip(255, 255, 255, 0) &&
          s.gateway == ip(192, 168, 1, 1) && s.dns == ip(1, 1, 1, 1) && s.mtu == 1400 && !error[0]);
    config_lookup(text, sizeof(text) - 1, "eth1", &s, error, sizeof(error));
    CHECK(s.mode == MODE_OFF && !error[0]);
    config_lookup(text, sizeof(text) - 1, "eth2", &s, error, sizeof(error));
    CHECK(s.mode == MODE_OFF && error[0]);
    config_lookup(text, sizeof(text) - 1, "eth3", &s, error, sizeof(error));
    CHECK(s.mode == MODE_DHCP && s.address == 0 && !strncmp(error, "line 11", 7));
    config_lookup("", 0, "eth0", &s, error, sizeof(error));
    CHECK(s.mode == MODE_DHCP && !s.dns && !error[0]);
    config_lookup("nonsense", 8, "eth0", &s, error, sizeof(error));
    CHECK(s.mode == MODE_DHCP && !strncmp(error, "line 1", 6));
    uint32_t v;
    CHECK(config_address("0.0.0.0", &v) && config_address("255.255.255.255", &v));
    static const char *const bad[] = {"", "1", "1.2.3", "1.2.3.4.5", "1.2.3.256", "1..2.3", "a.b.c.d",
                                      "1.2.3.4 ", "0001.2.3.4", "-1.2.3.4"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) CHECK(!config_address(bad[i], &v));
    srand(2);
    for (int i = 0; i < 20000; i++) {
        char t[sizeof(text)];
        memcpy(t, text, sizeof(t));
        for (int k = 0; k < 5; k++) t[rand() % (int)sizeof(t)] = (char)rand();
        config_lookup(t, (size_t)rand() % sizeof(t), "eth0", &s, error, sizeof(error));
    }
}

int main(void)
{
    test_exchange();
    test_no_server();
    test_refusals();
    test_reboot();
    test_parser();
    test_config();
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
