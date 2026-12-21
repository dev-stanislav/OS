/* Internet addresses as numbers and text, services and protocols. */
#include "libc.h"
#include <arpa/inet.h>
#include <minios.h>
#include <net/if.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint16_t htons(uint16_t v) { return __builtin_bswap16(v); }
uint16_t ntohs(uint16_t v) { return __builtin_bswap16(v); }
uint32_t htonl(uint32_t v) { return __builtin_bswap32(v); }
uint32_t ntohl(uint32_t v) { return __builtin_bswap32(v); }

/* The classic forms: a, a.b, a.b.c, a.b.c.d with octal and hexadecimal parts;
 * the last part fills the rest. */
int inet_aton(const char *s, struct in_addr *addr)
{
    uint32_t part[4];
    int n = 0;
    for (;;) {
        char *end;
        if (n == 4 || *s < '0' || *s > '9') return 0;
        unsigned long long v = strtoull(s, &end, 0);
        if (v > 0xffffffff) return 0;
        part[n++] = (uint32_t)v;
        s = end;
        if (*s != '.') break;
        s++;
    }
    if (*s && *s != ' ' && *s != '\t' && *s != '\n') return 0;
    uint32_t a = 0;
    for (int i = 0; i < n - 1; i++) {
        if (part[i] > 255) return 0;
        a |= part[i] << (24 - 8 * i);
    }
    if (n > 1 && part[n - 1] >> (32 - 8 * (n - 1))) return 0;
    addr->s_addr = htonl(a | part[n - 1]);
    return 1;
}
in_addr_t inet_addr(const char *s)
{
    struct in_addr a;
    return inet_aton(s, &a) ? a.s_addr : INADDR_NONE;
}
/* Exactly four decimal numbers without leading zeros. */
int inet_pton(int family, const char *restrict s, void *restrict addr)
{
    uint8_t out[4];
    if (family != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    for (int i = 0; i < 4; i++) {
        unsigned v = 0;
        int digits = 0;
        for (; *s >= '0' && *s <= '9'; s++, digits++) {
            if (digits && !v) return 0;
            if ((v = v * 10 + (unsigned)(*s - '0')) > 255) return 0;
        }
        if (!digits || *s != (i < 3 ? '.' : 0)) return 0;
        s++;
        out[i] = (uint8_t)v;
    }
    memcpy(addr, out, 4);
    return 1;
}
const char *inet_ntop(int family, const void *restrict addr, char *restrict buf, socklen_t size)
{
    const uint8_t *a = addr;
    char text[INET_ADDRSTRLEN];
    if (family != AF_INET) {
        errno = EAFNOSUPPORT;
        return NULL;
    }
    snprintf(text, sizeof(text), "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
    if (strlcpy(buf, text, size) >= size) {
        errno = ENOSPC;
        return NULL;
    }
    return buf;
}
char *inet_ntoa(struct in_addr addr)
{
    static char buf[INET_ADDRSTRLEN];
    return (char *)inet_ntop(AF_INET, &addr, buf, sizeof(buf));
}

/* --- Interfaces ---------------------------------------------------------- */
unsigned if_nametoindex(const char *name)
{
    size_t n;
    unsigned index = 0;
    struct si_netif *v = minios_sysinfo_list(SYSINFO_NETIFS, sizeof(*v), 0, &n);
    if (!v) return 0;
    for (size_t i = 0; i < n && !index; i++)
        if (!strncmp(v[i].name, name, sizeof(v[i].name))) index = (unsigned)i + 1;
    free(v);
    if (!index) errno = ENODEV;
    return index;
}
char *if_indextoname(unsigned index, char *name)
{
    size_t n;
    struct si_netif *v = minios_sysinfo_list(SYSINFO_NETIFS, sizeof(*v), 0, &n);
    if (!v) return NULL;
    if (index && index <= n) strlcpy(name, v[index - 1].name, IF_NAMESIZE);
    else name = NULL, errno = ENXIO;
    free(v);
    return name;
}

/* --- Services and protocols ---------------------------------------------- */
static const struct service {
    const char *name;
    uint16_t port;
    uint8_t tcp, udp;
} services[] = {
    { "echo", 7, 1, 1 }, { "discard", 9, 1, 1 }, { "daytime", 13, 1, 1 }, { "chargen", 19, 1, 1 },
    { "ftp-data", 20, 1, 0 }, { "ftp", 21, 1, 0 }, { "ssh", 22, 1, 0 }, { "telnet", 23, 1, 0 },
    { "smtp", 25, 1, 0 }, { "time", 37, 1, 1 }, { "domain", 53, 1, 1 }, { "bootps", 67, 0, 1 },
    { "bootpc", 68, 0, 1 }, { "tftp", 69, 0, 1 }, { "finger", 79, 1, 0 }, { "http", 80, 1, 0 },
    { "pop3", 110, 1, 0 }, { "ntp", 123, 0, 1 }, { "imap", 143, 1, 0 }, { "snmp", 161, 0, 1 },
    { "irc", 194, 1, 0 }, { "https", 443, 1, 1 }, { "submissions", 465, 1, 0 }, { "syslog", 514, 0, 1 },
    { "submission", 587, 1, 0 }, { "imaps", 993, 1, 0 }, { "pop3s", 995, 1, 0 },
    { "mdns", 5353, 0, 1 }, { "http-alt", 8080, 1, 0 },
};
static char *no_aliases[1];

static struct servent *service_result(const struct service *s, const char *proto)
{
    static struct servent r;
    r = (struct servent){ (char *)s->name, no_aliases, htons(s->port),
                          (char *)(proto ? proto : s->tcp ? "tcp" : "udp") };
    return &r;
}
static int service_has(const struct service *s, const char *proto)
{
    return !proto || (!strcmp(proto, "tcp") && s->tcp) || (!strcmp(proto, "udp") && s->udp);
}
struct servent *getservbyname(const char *name, const char *proto)
{
    for (size_t i = 0; i < countof(services); i++)
        if (!strcmp(services[i].name, name) && service_has(&services[i], proto))
            return service_result(&services[i], proto);
    return NULL;
}
struct servent *getservbyport(int port, const char *proto)
{
    for (size_t i = 0; i < countof(services); i++)
        if (htons(services[i].port) == port && service_has(&services[i], proto))
            return service_result(&services[i], proto);
    return NULL;
}

static struct protoent protocols[] = {
    { (char *)"ip", no_aliases, IPPROTO_IP }, { (char *)"icmp", no_aliases, IPPROTO_ICMP },
    { (char *)"tcp", no_aliases, IPPROTO_TCP }, { (char *)"udp", no_aliases, IPPROTO_UDP },
};
struct protoent *getprotobyname(const char *name)
{
    for (size_t i = 0; i < countof(protocols); i++)
        if (!strcmp(protocols[i].p_name, name)) return &protocols[i];
    return NULL;
}
struct protoent *getprotobynumber(int proto)
{
    for (size_t i = 0; i < countof(protocols); i++)
        if (protocols[i].p_proto == proto) return &protocols[i];
    return NULL;
}
