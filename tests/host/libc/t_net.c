/* Addresses, the DNS client and getaddrinfo() against a server in this program. */
#define _GNU_SOURCE
#include "test.h"
#include <arpa/inet.h>
#include <netdb.h>
#include <pthread.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int ml_inet_aton(const char *, struct in_addr *), ml_inet_pton(int, const char *, void *);
const char *ml_inet_ntop(int, const void *, char *, socklen_t);
int ml_getaddrinfo(const char *, const char *, const struct addrinfo *, struct addrinfo **);
void ml_freeaddrinfo(struct addrinfo *);
int ml_getnameinfo(const struct sockaddr *, socklen_t, char *, socklen_t, char *, socklen_t, int);
struct hostent *ml_gethostbyname(const char *);
struct result { int count; struct in_addr addr[32]; char name[256]; };
int ml___dns_parse(const uint8_t *, size_t, uint16_t, const char *, int, struct result *);
extern char **ml_environ;
enum { A = 1, CNAME = 5, PTR = 12 };

TEST(net_addresses)
{
    static const char *const fixed[] = { "1.2.3.4", "127.1", "0x7f.1", "017.1.1.1", "1.2.3", "256.1.1.1", "1.2.3.4.5", "", ".", "1..2",
        "4294967295", "4294967296", "1.16777215", "1.16777216", "1.2.3.4 x", "1.2.3.4x", "1.2.3.", "01.2.3.4", "1.2.3.04", "0.0.0.0", "00.0.0.0",
        "1.2.65535", "1.2.65536", "0x", "08.1.1.1" };
    for (int i = 0; i < 200000 * scale + (int)(sizeof(fixed) / sizeof(*fixed)); i++) {
        char s[32], a[32], b[32];
        struct in_addr x = { 0 }, y = { 0 };
        size_t f = (size_t)i, n = 0;
        if (f < sizeof(fixed) / sizeof(*fixed)) strcpy(s, fixed[f]);
        else {
            for (unsigned k = 1 + below(4); k--;) n += (size_t)sprintf(s + n, "%u%s", below(3) ? below(260) : below(20), k ? "." : "");
            if (!below(3)) s[below((unsigned)n)] = "0x. 19a"[below(7)];
        }
        int r = ml_inet_aton(s, &x), g = inet_aton(s, &y);
        CHECK(!r == !g && (!r || x.s_addr == y.s_addr), "inet_aton '%s': %d %08x, %d %08x", s, r, x.s_addr, g, y.s_addr);
        x.s_addr = y.s_addr = 0;
        r = ml_inet_pton(AF_INET, s, &x), g = inet_pton(AF_INET, s, &y);
        CHECK(r == g && x.s_addr == y.s_addr, "inet_pton '%s'", s);
        y.s_addr = (uint32_t)rnd();
        socklen_t size = below(18);
        const char *p = ml_inet_ntop(AF_INET, &y, a, size), *q = inet_ntop(AF_INET, &y, b, size);
        CHECK(!p == !q && (!p || !strcmp(a, b)), "inet_ntop");
    }
}

/* --- Messages ------------------------------------------------------------ */
struct msg { size_t n; uint8_t b[1500]; };
static void put16(struct msg *m, unsigned v) { m->b[m->n++] = (uint8_t)(v >> 8), m->b[m->n++] = (uint8_t)v; }
static void put_name(struct msg *m, const char *s)      /* "@12": a pointer to 12 */
{
    while (*s) {
        if (*s == '@') {
            put16(m, 0xc000u | (unsigned)atoi(s + 1));
            return;
        }
        size_t k = strcspn(s, ".");
        m->b[m->n++] = (uint8_t)k;
        memcpy(m->b + m->n, s, k), m->n += k, s += k;
        if (*s == '.') s++;
    }
    m->b[m->n++] = 0;
}
static void begin(struct msg *m, unsigned id, unsigned flags, unsigned answers, const char *name, int type)
{
    m->n = 0;
    put16(m, id), put16(m, flags), put16(m, 1), put16(m, answers), put16(m, 0), put16(m, 0);
    put_name(m, name), put16(m, (unsigned)type), put16(m, 1);
}
static void record(struct msg *m, const char *owner, int type, const char *value)
{
    put_name(m, owner), put16(m, (unsigned)type), put16(m, 1), put16(m, 0), put16(m, 60);
    size_t at = m->n;
    put16(m, 0);
    if (type == A) {
        struct in_addr a;
        inet_aton(value, &a);
        memcpy(m->b + m->n, &a, 4), m->n += 4;
    } else {
        put_name(m, value);
    }
    size_t len = m->n - at - 2;
    m->b[at] = (uint8_t)(len >> 8), m->b[at + 1] = (uint8_t)len;
}

TEST(net_dns_parse)
{
    struct msg m;
    struct result r;
    begin(&m, 7, 0x8180, 2, "www.example.com", A);
    record(&m, "@12", A, "1.2.3.4"), record(&m, "WWW.@16", A, "5.6.7.8");
    CHECK(ml___dns_parse(m.b, m.n, 7, "www.EXAMPLE.com.", A, &r) == 0 && r.count == 2 && r.addr[1].s_addr == htonl(0x05060708), "%d", r.count);
    CHECK(ml___dns_parse(m.b, m.n, 8, "www.example.com", A, &r) == 1, "wrong id");
    CHECK(ml___dns_parse(m.b, m.n, 7, "www.example.org", A, &r) == 1, "wrong question");
    CHECK(ml___dns_parse(m.b, m.n, 7, "www.example.com", PTR, &r) == 1, "wrong type");
    for (size_t n = 0; n < m.n; n++) CHECK(ml___dns_parse(m.b, n, 7, "www.example.com", A, &r) == 1, "cut to %zu", n);
    m.b[2] &= 0x7f;
    CHECK(ml___dns_parse(m.b, m.n, 7, "www.example.com", A, &r) == 1, "a question is not an answer");

    /* The records of a chain can be in any order; others do not count. */
    begin(&m, 7, 0x8180, 5, "a.test", A);
    record(&m, "c.test", A, "9.9.9.9"), record(&m, "evil.test", A, "6.6.6.6"), record(&m, "b.test", CNAME, "c.test");
    record(&m, "a.test", CNAME, "b.test"), record(&m, "x.c.test", A, "6.6.6.6");
    CHECK(ml___dns_parse(m.b, m.n, 7, "a.test", A, &r) == 0 && r.count == 1 && r.addr[0].s_addr == 0x09090909 && !strcmp(r.name, "c.test"), "%s", r.name);
    begin(&m, 7, 0x8180, 1, "a.test", A), record(&m, "a.test", CNAME, "b.test");
    CHECK(ml___dns_parse(m.b, m.n, 7, "a.test", A, &r) == 2 && !strcmp(r.name, "b.test"), "alias without address");
    begin(&m, 7, 0x8180, 2, "a.test", A), record(&m, "a.test", CNAME, "b.test"), record(&m, "b.test", CNAME, "a.test");
    CHECK(ml___dns_parse(m.b, m.n, 7, "a.test", A, &r) == EAI_FAIL, "loop");
    begin(&m, 7, 0x8183, 0, "a.test", A);
    CHECK(ml___dns_parse(m.b, m.n, 7, "a.test", A, &r) == EAI_NONAME, "NXDOMAIN");
    begin(&m, 7, 0x8180, 0, "a.test", A);
    CHECK(ml___dns_parse(m.b, m.n, 7, "a.test", A, &r) == EAI_NODATA, "no records");
    begin(&m, 7, 0x8182, 0, "a.test", A);
    CHECK(ml___dns_parse(m.b, m.n, 7, "a.test", A, &r) == EAI_AGAIN, "server failure");
    begin(&m, 7, 0x8180, 1, "4.3.2.1.in-addr.arpa", PTR), record(&m, "@12", PTR, "host.test");
    CHECK(ml___dns_parse(m.b, m.n, 7, "4.3.2.1.in-addr.arpa", PTR, &r) == 0 && !strcmp(r.name, "host.test"), "PTR");
    begin(&m, 7, 0x8180, 1, "4.3.2.1.in-addr.arpa", PTR), record(&m, "@12", PTR, "ho$(id)st.test");
    CHECK(ml___dns_parse(m.b, m.n, 7, "4.3.2.1.in-addr.arpa", PTR, &r) == 1, "names with other characters");
    begin(&m, 7, 0x8180, 1, "a.test", A);
    size_t at = m.n;
    char self[16];
    sprintf(self, "@%zu", at);
    record(&m, self, A, "1.1.1.1");
    CHECK(ml___dns_parse(m.b, m.n, 7, "a.test", A, &r) == 1, "a name that points to itself");

    int accepted = 0;                   /* broken messages: only the sanitizers can complain */
    for (int i = 0; i < 300000 * scale; i++) {
        begin(&m, 7, 0x8180, 3, "a.b.test", A);
        record(&m, "@12", CNAME, "c.@14"), record(&m, "c.b.test", A, "1.2.3.4"), record(&m, "@26", A, "1.2.3.5");
        for (unsigned k = 1 + below(4); k--;) m.b[12 + below((unsigned)m.n - 12)] = below(3) ? (uint8_t)rnd() : (uint8_t)(0xc0 | below(3));
        uint8_t *exact = malloc(m.n);
        size_t n = below(4) ? m.n : below((unsigned)m.n);
        exact = realloc(exact, n ? n : 1);
        memcpy(exact, m.b, n);
        accepted += ml___dns_parse(exact, n, 7, "a.b.test", A, &r) == 0;
        CHECK(memchr(r.name, 0, sizeof(r.name)) || !accepted, "name");
        free(exact);
    }
    CHECK(accepted > 1000, "%d", accepted);
}

/* --- A server ------------------------------------------------------------ */
static int asked[2];
static void *serve(void *arg)
{
    int which = *(int *)arg;
    int fd = which ? asked[1] : asked[0];
    int slow = 0;
    for (;;) {
        struct msg q, m;
        struct sockaddr_in from;
        socklen_t len = sizeof(from);
        ssize_t n = recvfrom(fd, q.b, sizeof(q.b), 0, (void *)&from, &len);
        if (n < 17) break;              /* "stop" */
        char name[256] = "";
        size_t k = 0;
        for (size_t p = 12; q.b[p]; p += q.b[p] + 1u) k += (size_t)sprintf(name + k, "%s%.*s", k ? "." : "", q.b[p], (char *)q.b + p + 1);
        unsigned id = q.b[0] * 256u + q.b[1];
        int type = q.b[n - 3];
#define SEND() sendto(fd, m.b, m.n, 0, (void *)&from, len)
        if (which) {                    /* the second server knows one name */
            begin(&m, id, strcmp(name, "second.test") ? 0x8183 : 0x8180, strcmp(name, "second.test") ? 0 : 1, name, type);
            if (!strcmp(name, "second.test")) record(&m, name, A, "10.0.0.2");
            SEND();
        } else if (!strcmp(name, "plain.test")) {
            begin(&m, id, 0x8180, 2, name, A), record(&m, "@12", A, "10.0.0.1"), record(&m, "@12", A, "10.0.0.9"), SEND();
        } else if (!strcmp(name, "alias.test")) {
            begin(&m, id, 0x8180, 1, name, A), record(&m, "@12", CNAME, "plain.test"), SEND();
        } else if (!strcmp(name, "forged.test")) {
            begin(&m, id ^ 1, 0x8180, 1, name, A), record(&m, "@12", A, "6.6.6.6"), SEND();
            begin(&m, id, 0x8180, 1, "other.test", A), record(&m, "@12", A, "6.6.6.6"), SEND();
            m.n = 20, SEND();
            begin(&m, id, 0x8180, 1, name, A), record(&m, "@12", A, "10.0.0.3"), SEND();
        } else if (!strcmp(name, "slow.test")) {
            if (slow++ < 1) continue;
            begin(&m, id, 0x8180, 1, name, A), record(&m, "@12", A, "10.0.0.4"), SEND();
        } else if (!strcmp(name, "second.test")) {
            begin(&m, id, 0x8182, 0, name, A), SEND();
        } else if (type == PTR) {
            begin(&m, id, 0x8180, 1, name, PTR), record(&m, "@12", PTR, "reverse.test"), SEND();
        } else {
            begin(&m, id, 0x8183, 0, name, type), SEND();
        }
    }
    return NULL;
}
static const char *lookup(const char *host, const char *service, int flags, int socktype)
{
    static char out[300];
    struct addrinfo hints = { .ai_flags = flags, .ai_family = AF_UNSPEC, .ai_socktype = socktype }, *list;
    int r = ml_getaddrinfo(host, service, &hints, &list);
    if (r) return sprintf(out, "%d", r), out;
    size_t n = 0;
    out[0] = 0;
    for (struct addrinfo *i = list; i; i = i->ai_next) {
        struct sockaddr_in *a = (void *)i->ai_addr;
        n += (size_t)snprintf(out + n, sizeof(out) - n, "%s%s:%d/%d", n ? " " : "", inet_ntoa(a->sin_addr), ntohs(a->sin_port), i->ai_socktype);
        if (i->ai_canonname) n += (size_t)snprintf(out + n, sizeof(out) - n, "(%s)", i->ai_canonname);
    }
    ml_freeaddrinfo(list);
    return out;
}
#define LOOKUP(want, ...)                                                      \
    do {                                                                       \
        const char *got = lookup(__VA_ARGS__);                                 \
        CHECK(!strcmp(got, want), "'%s' instead of '%s'", got, want);          \
    } while (0)

TEST(net_getaddrinfo)
{
    LOOKUP("1.2.3.4:80/1", "1.2.3.4", "http", 0, SOCK_STREAM);
    LOOKUP("1.2.3.4:53/1 1.2.3.4:53/2", "1.2.3.4", "domain", 0, 0);
    LOOKUP("0.0.0.0:8080/1", NULL, "8080", AI_PASSIVE, SOCK_STREAM);
    LOOKUP("127.0.0.1:8080/2", NULL, "8080", 0, SOCK_DGRAM);
    LOOKUP("-2", "plain.test", "80", AI_NUMERICHOST, SOCK_STREAM);
    LOOKUP("-8", "1.2.3.4", "http", AI_NUMERICSERV, SOCK_STREAM);
    LOOKUP("-8", "1.2.3.4", "65536", 0, SOCK_STREAM);
    LOOKUP("-2", "bad name", "80", 0, SOCK_STREAM);
    LOOKUP("-2", NULL, NULL, 0, SOCK_STREAM);
    LOOKUP("127.0.0.1:1/1", "x.localhost", "1", 0, SOCK_STREAM);
    LOOKUP("-3", "plain.test", "80", 0, SOCK_STREAM);   /* no server at all */

    static char variable[] = "MINIOS_DNS=127.0.0.77,127.0.0.78";
    static char *with_dns[] = { variable, NULL };
    static int number[2] = { 0, 1 };
    pthread_t t[2];
    for (int i = 0; i < 2; i++) {
        struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr = { htonl(0x7f00004d + (uint32_t)i) } };
        asked[i] = socket(AF_INET, SOCK_DGRAM, 0);
        if (bind(asked[i], (void *)&a, sizeof(a))) {
            printf("(no permission for port 53: the server part did not run) ");
            return;
        }
    }
    for (int i = 0; i < 2; i++) pthread_create(&t[i], NULL, serve, &number[i]);
    char **saved = ml_environ;
    ml_environ = with_dns;
    LOOKUP("10.0.0.1:80/1 10.0.0.9:80/1", "plain.test", "80", 0, SOCK_STREAM);
    LOOKUP("10.0.0.1:80/1(plain.test) 10.0.0.9:80/1", "alias.test", "80", AI_CANONNAME, SOCK_STREAM);
    LOOKUP("10.0.0.3:80/1", "forged.test", "80", 0, SOCK_STREAM);
    LOOKUP("10.0.0.2:80/1", "second.test", "80", 0, SOCK_STREAM);
    LOOKUP("-2", "missing.test", "80", 0, SOCK_STREAM);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    LOOKUP("-2", "slow.test", "80", 0, SOCK_STREAM);    /* no answer: the second server says no */
    LOOKUP("10.0.0.4:80/1", "slow.test", "80", 0, SOCK_STREAM);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    CHECK(t1.tv_sec - t0.tv_sec >= 1 && t1.tv_sec - t0.tv_sec < 4, "%ld s", (long)(t1.tv_sec - t0.tv_sec));
    struct hostent *h = ml_gethostbyname("plain.test");
    CHECK(h && !strcmp(h->h_name, "plain.test") && h->h_addr_list[1] && !h->h_addr_list[2], "gethostbyname");
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(443), .sin_addr = { htonl(0x01020304) } };
    char host[100], service[20];
    CHECK(ml_getnameinfo((void *)&a, sizeof(a), host, sizeof(host), service, sizeof(service), 0) == 0 && !strcmp(host, "reverse.test")
          && !strcmp(service, "https"), "getnameinfo");
    CHECK(ml_getnameinfo((void *)&a, sizeof(a), host, sizeof(host), service, sizeof(service), NI_NUMERICHOST | NI_NUMERICSERV) == 0
          && !strcmp(host, "1.2.3.4") && !strcmp(service, "443"), "numeric getnameinfo");
    CHECK(ml_getnameinfo((void *)&a, sizeof(a), host, 5, NULL, 0, NI_NUMERICHOST) == EAI_OVERFLOW, "short buffer");
    ml_environ = saved;
    for (int i = 0; i < 2; i++) {
        struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr = { htonl(0x7f00004d + (uint32_t)i) } };
        sendto(asked[i], "stop", 4, 0, (void *)&to, sizeof(to));
        pthread_join(t[i], NULL);
        close(asked[i]);
    }
}
