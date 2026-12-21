/* A stub resolver: asks the name servers of the network interfaces over UDP.
 *
 * Answers are untrusted.  Off-path attackers have to guess a random id and a
 * random port; a response only counts if it comes from the server's address,
 * repeats the question and is well-formed. */
#include "dns.h"
#include <ctype.h>
#include <minios.h>
#include <netdb.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MAX_SERVERS 4
#define MAX_ALIASES 16
#define MAX_MESSAGE 1500

int __dns_valid_name(const char *s)
{
    size_t total = strlen(s), label = 0;
    if (total && s[total - 1] == '.') total--;
    if (!total || total > 253) return 0;
    for (size_t i = 0; i < total; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '.') {
            if (!label) return 0;
            label = 0;
        } else if (!isalnum(c) && c != '-' && c != '_') {
            return 0;
        } else if (++label > 63) {
            return 0;
        }
    }
    return label > 0;
}

/* Without the final dot, and without regard to case. */
static int same_name(const char *a, const char *b)
{
    size_t n = strlen(a), m = strlen(b);
    if (n && a[n - 1] == '.') n--;
    if (m && b[m - 1] == '.') m--;
    return n == m && !strncasecmp(a, b, n);
}

/* --- Messages ------------------------------------------------------------ */
static size_t put_name(uint8_t *p, const char *name)
{
    size_t n = 0;
    while (*name) {
        size_t label = strcspn(name, ".");
        p[n++] = (uint8_t)label;
        memcpy(p + n, name, label);
        n += label, name += label;
        if (*name == '.') name++;
    }
    p[n++] = 0;
    return n;
}
static unsigned get16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }

/* Reads a compressed name at `pos`; returns the position after it, 0 if it is
 * malformed.  Pointers must point backwards, so they cannot form a loop. */
static size_t get_name(const uint8_t *msg, size_t len, size_t pos, char out[DNS_NAME])
{
    size_t after = 0, n = 0, limit = pos;
    for (;;) {
        if (pos >= len) return 0;
        unsigned c = msg[pos];
        if (c >= 0xc0) {
            if (pos + 1 >= len) return 0;
            size_t to = (c & 0x3f) << 8 | msg[pos + 1];
            if (!after) after = pos + 2;
            if (to >= limit) return 0;
            pos = limit = to;
        } else if (c > 63) {
            return 0;
        } else if (!c) {
            if (n) n--;                 /* the last dot */
            out[n] = 0;
            return after ? after : pos + 1;
        } else {
            if (pos + 1 + c > len || n + c + 1 >= DNS_NAME) return 0;
            for (unsigned i = 1; i <= c; i++) {
                if (msg[pos + i] == '.' || msg[pos + i] <= ' ' || msg[pos + i] >= 127) return 0;
                out[n++] = (char)msg[pos + i];
            }
            out[n++] = '.';
            pos += c + 1;
        }
    }
}

struct record {
    char owner[DNS_NAME];
    unsigned type, size;
    size_t data;
};
static size_t get_record(const uint8_t *msg, size_t len, size_t pos, struct record *r)
{
    if (!(pos = get_name(msg, len, pos, r->owner)) || pos + 10 > len) return 0;
    r->type = get16(msg + pos + 2) == 1 ? get16(msg + pos) : 0;         /* class IN only */
    r->size = get16(msg + pos + 8);
    r->data = pos + 10;
    return r->data + r->size <= len ? r->data + r->size : 0;
}

int __dns_parse(const uint8_t *msg, size_t len, uint16_t id, const char *name, int type,
                struct dns_result *result)
{
    char question[DNS_NAME], alias[DNS_NAME], target[DNS_NAME];
    result->count = 0;
    if (len < 12 || get16(msg) != id || !(msg[2] & 0x80) || msg[2] & 0x78 || get16(msg + 4) != 1) return 1;
    size_t start = get_name(msg, len, 12, question);
    if (!start || start + 4 > len || !same_name(question, name) || get16(msg + start) != (unsigned)type
        || get16(msg + start + 2) != 1) return 1;
    start += 4;
    int rcode = msg[3] & 15, answers = (int)get16(msg + 6), truncated = msg[2] & 2;
    if (rcode == 3) return EAI_NONAME;
    if (rcode) return EAI_AGAIN;        /* this server cannot help: ask another one */

    strlcpy(target, name, sizeof(target));
    int followed = 0;
    for (;;) {
        size_t pos = start;
        int found = 0;
        for (int i = 0; i < answers; i++) {
            struct record r;
            if (!(pos = get_record(msg, len, pos, &r))) {
                if (truncated) break;
                return 1;
            }
            if (!same_name(r.owner, target)) continue;
            if (r.type == DNS_CNAME && type != DNS_CNAME && !found) {
                if (!get_name(msg, len, r.data, alias) || !__dns_valid_name(alias)) return 1;
                found = 1;
            } else if (r.type == DNS_A && type == DNS_A) {
                if (r.size != 4) return 1;
                if (result->count < DNS_ADDRESSES) memcpy(&result->addr[result->count++], msg + r.data, 4);
            } else if (r.type == DNS_PTR && type == DNS_PTR && !result->count) {
                if (!get_name(msg, len, r.data, result->name) || !__dns_valid_name(result->name)) return 1;
                result->count = 1;
            }
        }
        if (result->count || !found) break;
        if (++followed > MAX_ALIASES) return EAI_FAIL;
        strcpy(target, alias);
    }
    if (type != DNS_PTR) strcpy(result->name, target);
    if (result->count) return 0;
    if (followed) return 2;
    return truncated ? EAI_FAIL : EAI_NODATA;
}

/* --- Transport ----------------------------------------------------------- */
static int find_servers(struct in_addr *server)
{
    size_t n;
    int count = 0;
    struct si_netif *v = minios_sysinfo_list(SYSINFO_NETIFS, sizeof(*v), 0, &n);
    if (!v) return 0;
    for (size_t i = 0; i < n && count < MAX_SERVERS; i++) {
        struct in_addr a;
        memcpy(&a, v[i].dns, 4);
        int known = !a.s_addr || !v[i].up;
        for (int k = 0; k < count; k++) known |= server[k].s_addr == a.s_addr;
        if (!known) server[count++] = a;
    }
    free(v);
    return count;
}
static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int open_socket(struct in_addr server)
{
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_in a = { .sin_family = AF_INET };
    for (int i = 0; i < 10; i++) {      /* a port that nobody can predict */
        a.sin_port = htons((uint16_t)(1024 + arc4random_uniform(65536 - 1024)));
        if (!bind(fd, (struct sockaddr *)&a, sizeof(a))) break;
    }
    a = (struct sockaddr_in){ .sin_family = AF_INET, .sin_port = htons(53), .sin_addr = server };
    if (!connect(fd, (struct sockaddr *)&a, sizeof(a))) return fd;
    close(fd);
    return -1;
}

/* One question to one server. */
static int ask(struct in_addr server, const char *name, int type, int timeout, struct dns_result *result)
{
    uint8_t query[12 + DNS_NAME + 8] = { 0 }, msg[MAX_MESSAGE];
    uint16_t id = (uint16_t)arc4random();
    query[0] = (uint8_t)(id >> 8), query[1] = (uint8_t)id;
    query[2] = 1;                       /* recursion desired */
    query[5] = 1;                       /* one question */
    size_t n = 12 + put_name(query + 12, name);
    query[n + 1] = (uint8_t)type, query[n + 3] = 1;
    n += 4;

    int r = EAI_AGAIN, fd = open_socket(server);
    if (fd < 0) return r;
    if (send(fd, query, n, MSG_NOSIGNAL) == (ssize_t)n) {
        int64_t end = now_ms() + timeout, left;
        while ((left = end - now_ms()) > 0) {
            struct pollfd p = { .fd = fd, .events = POLLIN };
            int ready = poll(&p, 1, (int)left);
            if (ready < 0 && errno == EINTR) continue;
            if (ready <= 0) break;
            struct sockaddr_in from = { 0 };
            socklen_t fromlen = sizeof(from);
            ssize_t got = recvfrom(fd, msg, sizeof(msg), MSG_DONTWAIT, (struct sockaddr *)&from, &fromlen);
            if (got < 0) {
                if (errno == EINTR || errno == EAGAIN) continue;
                break;                  /* e.g. ECONNREFUSED */
            }
            if (from.sin_addr.s_addr != server.s_addr || from.sin_port != htons(53)) continue;
            int parsed = __dns_parse(msg, (size_t)got, id, name, type, result);
            if (parsed == 1) continue;  /* forged or broken: the real one may follow */
            r = parsed;
            break;
        }
    }
    close(fd);
    return r;
}

int __dns_lookup(const char *name, int type, struct dns_result *result)
{
    static const int timeout[] = { 1500, 3000, 5000 };
    struct in_addr server[MAX_SERVERS];
    char asked[DNS_NAME];
    int count = find_servers(server);
    if (strlcpy(asked, name, sizeof(asked)) >= sizeof(asked)) return EAI_NONAME;
    if (!count) return EAI_AGAIN;
    for (int aliases = 0; aliases < 8; aliases++) {
        int r = EAI_AGAIN;
        for (size_t round = 0; round < countof(timeout) && r == EAI_AGAIN; round++)
            for (int i = 0; i < count && r == EAI_AGAIN; i++)
                r = ask(server[i], asked, type, timeout[round], result);
        if (r != 2) return r;
        strcpy(asked, result->name);
    }
    return EAI_FAIL;
}
