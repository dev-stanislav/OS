/* Names of hosts: numbers, /etc/hosts, then DNS. */
#include "dns.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

int *__h_errno_location(void) { return &__self()->herr; }

/* --- /etc/hosts ---------------------------------------------------------- */
/* Looks for `name`, or for the address when name is NULL (the first name of the
 * line goes to result->name). */
static int lookup_hosts(const char *name, struct in_addr want, struct dns_result *result)
{
    FILE *f = fopen("/etc/hosts", "re");
    char line[1024];
    result->count = 0;
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        if (n + 1 == sizeof(line) && line[n - 1] != '\n')       /* the rest of a long line */
            for (int c; (c = getc(f)) != EOF && c != '\n';) { }
        line[strcspn(line, "#\n")] = 0;
        char *save, *word = strtok_r(line, " \t\r", &save), *first;
        struct in_addr addr;
        if (!word || inet_pton(AF_INET, word, &addr) != 1) continue;
        if (!(first = strtok_r(NULL, " \t\r", &save)) || !__dns_valid_name(first)) continue;
        if (!name) {
            if (addr.s_addr != want.s_addr) continue;
            strlcpy(result->name, first, sizeof(result->name));
            result->count = 1;
            break;
        }
        for (word = first; word; word = strtok_r(NULL, " \t\r", &save))
            if (!strcasecmp(word, name)) {
                if (!result->count) strlcpy(result->name, first, sizeof(result->name));
                if (result->count < DNS_ADDRESSES) result->addr[result->count++] = addr;
                break;
            }
    }
    fclose(f);
    return result->count;
}

static int is_localhost(const char *name)
{
    size_t n = strlen(name);
    if (n && name[n - 1] == '.') n--;
    return n >= 9 && !strncasecmp(name + n - 9, "localhost", 9) && (n == 9 || name[n - 10] == '.');
}

/* 0 or an EAI_* error. */
static int resolve(const char *name, int numeric_only, struct dns_result *result)
{
    result->count = 1;
    strlcpy(result->name, name, sizeof(result->name));
    if (inet_aton(name, &result->addr[0])) return 0;
    if (numeric_only || !__dns_valid_name(name)) return EAI_NONAME;
    if (lookup_hosts(name, (struct in_addr){ 0 }, result)) return 0;
    if (is_localhost(name)) {           /* never asks the network (RFC 6761) */
        result->count = 1;
        result->addr[0].s_addr = htonl(INADDR_LOOPBACK);
        strcpy(result->name, "localhost");
        return 0;
    }
    return __dns_lookup(name, DNS_A, result);
}
static int resolve_address(struct in_addr addr, struct dns_result *result)
{
    char name[64];
    const uint8_t *a = (const uint8_t *)&addr;
    if (lookup_hosts(NULL, addr, result)) return 0;
    if (a[0] == IN_LOOPBACKNET) {
        strcpy(result->name, "localhost");
        return 0;
    }
    snprintf(name, sizeof(name), "%u.%u.%u.%u.in-addr.arpa", a[3], a[2], a[1], a[0]);
    return __dns_lookup(name, DNS_PTR, result);
}

/* --- getaddrinfo --------------------------------------------------------- */
static int find_port(const char *service, int flags, const char *proto)
{
    char *end;
    unsigned long v = strtoul(service, &end, 10);
    if (isdigit((unsigned char)*service) && !*end) return v < 65536 ? (int)v : -1;
    if (flags & AI_NUMERICSERV) return -1;
    struct servent *s = getservbyname(service, proto);
    return s ? ntohs((uint16_t)s->s_port) : -1;
}

struct entry {                          /* one allocation per result */
    struct addrinfo ai;
    struct sockaddr_in addr;
    char name[];
};

int getaddrinfo(const char *restrict host, const char *restrict service,
                const struct addrinfo *restrict hints, struct addrinfo **restrict result)
{
    static const struct { int type, proto; const char *name; } kinds[] = {
        { SOCK_STREAM, IPPROTO_TCP, "tcp" }, { SOCK_DGRAM, IPPROTO_UDP, "udp" }, { SOCK_RAW, 0, NULL },
    };
    static const struct addrinfo none;
    const struct addrinfo *h = hints ? hints : &none;
    int flags = h->ai_flags, port[3], usable = 0;
    *result = NULL;
    if (!host && !service) return EAI_NONAME;
    if (flags & ~(AI_PASSIVE | AI_CANONNAME | AI_NUMERICHOST | AI_V4MAPPED | AI_ALL | AI_ADDRCONFIG
                  | AI_NUMERICSERV) || (flags & AI_CANONNAME && !host)) return EAI_BADFLAGS;
    if (h->ai_family != AF_UNSPEC && h->ai_family != AF_INET) return EAI_FAMILY;
    int type = h->ai_socktype & ~(SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (type && type != SOCK_STREAM && type != SOCK_DGRAM && type != SOCK_RAW) return EAI_SOCKTYPE;
    for (size_t i = 0; i < countof(kinds); i++) {
        port[i] = -1;
        if (type && type != kinds[i].type) continue;
        if (h->ai_protocol && kinds[i].proto && h->ai_protocol != kinds[i].proto) continue;
        if (!type && kinds[i].type == SOCK_RAW && (service || h->ai_protocol)) continue;
        port[i] = !service ? 0 : find_port(service, flags, kinds[i].name);
        usable |= port[i] >= 0;
    }
    if (!usable) return service ? EAI_SERVICE : EAI_SOCKTYPE;

    struct dns_result *r = malloc(sizeof(*r));
    if (!r) return EAI_MEMORY;
    int error = 0;
    if (host) {
        error = resolve(host, flags & AI_NUMERICHOST, r);
    } else {
        r->count = 1;
        r->name[0] = 0;
        r->addr[0].s_addr = htonl(flags & AI_PASSIVE ? INADDR_ANY : INADDR_LOOPBACK);
    }
    struct addrinfo **tail = result;
    for (int k = 0; !error && k < r->count; k++)
        for (size_t i = 0; i < countof(kinds); i++) {
            if (port[i] < 0) continue;
            int named = flags & AI_CANONNAME && !k && tail == result;
            struct entry *e = calloc(1, sizeof(*e) + (named ? strlen(r->name) + 1 : 0));
            if (!e) {
                error = EAI_MEMORY;
                break;
            }
            e->addr = (struct sockaddr_in){ .sin_family = AF_INET, .sin_port = htons((uint16_t)port[i]),
                                            .sin_addr = r->addr[k] };
            e->ai = (struct addrinfo){ .ai_flags = flags, .ai_family = AF_INET, .ai_socktype = kinds[i].type,
                                       .ai_protocol = h->ai_protocol ? h->ai_protocol : kinds[i].proto,
                                       .ai_addrlen = sizeof(e->addr), .ai_addr = (struct sockaddr *)&e->addr };
            if (named) e->ai.ai_canonname = strcpy(e->name, r->name);
            *tail = &e->ai;
            tail = &e->ai.ai_next;
        }
    free(r);
    if (error && *result) freeaddrinfo(*result), *result = NULL;
    return error;
}
void freeaddrinfo(struct addrinfo *list)
{
    while (list) {
        struct addrinfo *next = list->ai_next;
        free(list);
        list = next;
    }
}
const char *gai_strerror(int code)
{
    switch (code) {
    case 0: return "Success";
    case EAI_BADFLAGS: return "Invalid flags";
    case EAI_NONAME: return "Name or service not known";
    case EAI_AGAIN: return "Temporary failure in name resolution";
    case EAI_FAIL: return "Name resolution failed";
    case EAI_NODATA: return "No address associated with the name";
    case EAI_FAMILY: return "Address family not supported";
    case EAI_SOCKTYPE: return "Socket type not supported";
    case EAI_SERVICE: return "Service not supported for this socket type";
    case EAI_MEMORY: return "Out of memory";
    case EAI_SYSTEM: return "System error";
    case EAI_OVERFLOW: return "Buffer too small";
    }
    return "Unknown error";
}

int getnameinfo(const struct sockaddr *restrict addr, socklen_t len, char *restrict host, socklen_t hostlen,
                char *restrict service, socklen_t servicelen, int flags)
{
    if (len < sizeof(struct sockaddr_in) || addr->sa_family != AF_INET) return EAI_FAMILY;
    const struct sockaddr_in *in = (const struct sockaddr_in *)addr;
    if (host && hostlen) {
        struct dns_result *r = flags & NI_NUMERICHOST ? NULL : malloc(sizeof(*r));
        char number[INET_ADDRSTRLEN];
        const char *name = NULL;
        if (r && !resolve_address(in->sin_addr, r)) name = r->name;
        if (!name && flags & NI_NAMEREQD) {
            free(r);
            return EAI_NONAME;
        }
        if (!name) name = inet_ntop(AF_INET, &in->sin_addr, number, sizeof(number));
        size_t need = strlcpy(host, name, hostlen);
        free(r);
        if (need >= hostlen) return EAI_OVERFLOW;
    }
    if (service && servicelen) {
        struct servent *s = NULL;
        if (!(flags & NI_NUMERICSERV)) s = getservbyport(in->sin_port, flags & NI_DGRAM ? "udp" : "tcp");
        size_t need = s ? strlcpy(service, s->s_name, servicelen)
                        : (size_t)snprintf(service, servicelen, "%u", ntohs(in->sin_port));
        if (need >= servicelen) return EAI_OVERFLOW;
    }
    return 0;
}

/* --- The old interface, with static results ------------------------------ */
static int to_h_errno(int error)
{
    switch (error) {
    case EAI_NONAME: return HOST_NOT_FOUND;
    case EAI_NODATA: return NO_DATA;
    case EAI_AGAIN: return TRY_AGAIN;
    default: return NO_RECOVERY;
    }
}
static struct hostent *host_result(const struct dns_result *r)
{
    static struct in_addr addr[DNS_ADDRESSES];
    static char name[DNS_NAME], *list[DNS_ADDRESSES + 1], *aliases[1];
    static struct hostent h;
    strcpy(name, r->name);
    for (int i = 0; i < r->count; i++) addr[i] = r->addr[i], list[i] = (char *)&addr[i];
    list[r->count] = NULL;
    h = (struct hostent){ name, aliases, AF_INET, 4, list };
    return &h;
}
struct hostent *gethostbyname(const char *name)
{
    static struct dns_result r;
    int error = resolve(name, 0, &r);
    if (!error) return host_result(&r);
    h_errno = to_h_errno(error);
    return NULL;
}
struct hostent *gethostbyaddr(const void *addr, socklen_t len, int type)
{
    static struct dns_result r;
    struct in_addr a;
    if (type != AF_INET || len < 4) {
        h_errno = NO_RECOVERY;
        return NULL;
    }
    memcpy(&a, addr, 4);
    int error = resolve_address(a, &r);
    if (error) {
        h_errno = to_h_errno(error);
        return NULL;
    }
    r.count = 1;
    r.addr[0] = a;
    return host_result(&r);
}
const char *hstrerror(int code)
{
    static const char *const text[] = { "Success", "Unknown host", "Temporary failure in name resolution",
                                        "Name resolution failed", "No address associated with the name" };
    return code >= 0 && code < (int)countof(text) ? text[code] : "Unknown error";
}
void herror(const char *prefix)
{
    if (prefix && *prefix) fprintf(stderr, "%s: ", prefix);
    fprintf(stderr, "%s\n", hstrerror(h_errno));
}
