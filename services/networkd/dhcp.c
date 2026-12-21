#include "dhcp.h"

#include <string.h>

#define SECOND 1000ull
#define DISCOVER_TRIES 4        /* 2 + 4 + 8 + 16 seconds before the fallback */
#define REQUEST_TRIES 4
#define REBOOT_TRIES 2
#define RETRY_LATER (60 * SECOND)
#define NEVER UINT64_MAX

/* Offsets in the BOOTP header. */
enum { SECS = 8, FLAGS = 10, CIADDR = 12, YIADDR = 16, CHADDR = 28, SNAME = 44, BOOTFILE = 108,
       COOKIE = 236, OPTIONS = 240 };
#define SNAME_SIZE 64
#define BOOTFILE_SIZE 128
static const uint8_t cookie[4] = {99, 130, 83, 99};

enum { OPT_PAD = 0, OPT_MASK = 1, OPT_ROUTER = 3, OPT_DNS = 6, OPT_HOSTNAME = 12, OPT_REQUESTED = 50,
       OPT_LEASE = 51, OPT_OVERLOAD = 52, OPT_TYPE = 53, OPT_SERVER = 54, OPT_PARAMETERS = 55,
       OPT_MAX_SIZE = 57, OPT_T1 = 58, OPT_T2 = 59, OPT_CLIENT_ID = 61, OPT_END = 255 };

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
}
/* An address as it is stored in memory. */
static uint32_t address_at(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}
static uint32_t host_order(uint32_t address) { return get32((const uint8_t *)&address); }

static uint32_t next_random(struct dhcp_client *c)
{
    c->random ^= c->random << 13;
    c->random ^= c->random >> 17;
    c->random ^= c->random << 5;
    return c->random;
}

/* --- Packets -------------------------------------------------------------------- */
size_t dhcp_build(const struct dhcp_client *c, enum dhcp_type type, uint64_t now, uint8_t *buf,
                  size_t size)
{
    if (size < DHCP_MAX_PACKET) return 0;
    memset(buf, 0, size);
    buf[0] = 1, buf[1] = 1, buf[2] = 6;         /* request, Ethernet */
    put32(buf + 4, c->xid);
    uint64_t secs = (now - c->started) / SECOND;
    if (secs > 0xffff) secs = 0xffff;
    buf[SECS] = (uint8_t)(secs >> 8), buf[SECS + 1] = (uint8_t)secs;
    bool renewing = type == DHCP_REQUEST && (c->state == DHCP_RENEWING || c->state == DHCP_REBINDING);
    if (renewing || type == DHCP_RELEASE) memcpy(buf + CIADDR, &c->lease.address, 4);
    else buf[FLAGS] = 0x80;                     /* we have no address yet: broadcast */
    memcpy(buf + CHADDR, c->mac, 6);
    memcpy(buf + COOKIE, cookie, 4);

    uint8_t *o = buf + OPTIONS;
    *o++ = OPT_TYPE, *o++ = 1, *o++ = (uint8_t)type;
    *o++ = OPT_CLIENT_ID, *o++ = 7, *o++ = 1;
    memcpy(o, c->mac, 6), o += 6;
    if ((type == DHCP_REQUEST && !renewing) || type == DHCP_DECLINE) {
        *o++ = OPT_REQUESTED, *o++ = 4;
        memcpy(o, &c->lease.address, 4), o += 4;
    }
    /* Names the chosen offer; must be absent when the old address is reused. */
    if ((type == DHCP_REQUEST && c->state == DHCP_REQUESTING) || type == DHCP_DECLINE ||
        type == DHCP_RELEASE) {
        *o++ = OPT_SERVER, *o++ = 4;
        memcpy(o, &c->lease.server, 4), o += 4;
    }
    if (type == DHCP_DISCOVER || type == DHCP_REQUEST) {
        static const uint8_t wanted[] = {OPT_MASK, OPT_ROUTER, OPT_DNS, OPT_LEASE, OPT_T1, OPT_T2};
        *o++ = OPT_PARAMETERS, *o++ = sizeof(wanted);
        memcpy(o, wanted, sizeof(wanted)), o += sizeof(wanted);
        *o++ = OPT_MAX_SIZE, *o++ = 2, *o++ = DHCP_MAX_PACKET >> 8, *o++ = DHCP_MAX_PACKET & 255;
        size_t n = strnlen(c->hostname, sizeof(c->hostname));
        if (n) {
            *o++ = OPT_HOSTNAME, *o++ = (uint8_t)n;
            memcpy(o, c->hostname, n), o += n;
        }
    }
    *o++ = OPT_END;
    size_t length = (size_t)(o - buf);
    return length < 300 ? 300 : length;         /* the BOOTP minimum */
}

struct options {
    uint8_t type, overload;
    struct dhcp_lease lease;
    bool mask_ok;
};
static bool parse_options(const uint8_t *p, size_t n, struct options *out)
{
    for (size_t i = 0; i < n;) {
        uint8_t code = p[i++];
        if (code == OPT_PAD) continue;
        if (code == OPT_END) return true;
        if (i >= n || p[i] > n - i - 1) return false;
        uint8_t len = p[i++];
        const uint8_t *v = p + i;
        i += len;
        switch (code) {
        case OPT_TYPE: if (len == 1) out->type = v[0]; break;
        case OPT_OVERLOAD: if (len == 1) out->overload = v[0]; break;
        case OPT_MASK: if (len == 4) out->lease.netmask = address_at(v), out->mask_ok = true; break;
        case OPT_ROUTER: if (len >= 4) out->lease.gateway = address_at(v); break;
        case OPT_DNS: if (len >= 4) out->lease.dns = address_at(v); break;
        case OPT_SERVER: if (len == 4) out->lease.server = address_at(v); break;
        case OPT_LEASE: if (len == 4) out->lease.seconds = get32(v); break;
        case OPT_T1: if (len == 4) out->lease.t1 = get32(v); break;
        case OPT_T2: if (len == 4) out->lease.t2 = get32(v); break;
        }
    }
    return true;                /* some servers forget the end mark */
}
static bool host_address(uint32_t address)
{
    uint32_t v = host_order(address);
    return v >> 24 != 0 && v >> 24 != 127 && v >> 28 < 14;
}

bool dhcp_parse(const uint8_t *p, size_t n, uint32_t xid, const uint8_t mac[6],
                struct dhcp_reply *out)
{
    struct options o;
    memset(&o, 0, sizeof(o));
    if (n < OPTIONS || p[0] != 2 || p[1] != 1 || p[2] != 6) return false;
    if (get32(p + 4) != xid || memcmp(p + CHADDR, mac, 6) || memcmp(p + COOKIE, cookie, 4)) return false;
    if (!parse_options(p + OPTIONS, n - OPTIONS, &o)) return false;
    uint8_t overload = o.overload;
    if ((overload & 1) && !parse_options(p + BOOTFILE, BOOTFILE_SIZE, &o)) return false;
    if ((overload & 2) && !parse_options(p + SNAME, SNAME_SIZE, &o)) return false;

    out->type = (enum dhcp_type)o.type;
    out->lease = o.lease;
    out->lease.address = address_at(p + YIADDR);
    if (o.type == DHCP_NAK) return true;
    if (o.type != DHCP_OFFER && o.type != DHCP_ACK) return false;

    struct dhcp_lease *l = &out->lease;
    if (!host_address(l->address)) return false;
    uint32_t address = host_order(l->address), mask = host_order(l->netmask);
    if (!o.mask_ok || !mask || (~mask & (~mask + 1))) {
        mask = address >> 31 == 0 ? 0xff000000 : address >> 30 == 2 ? 0xffff0000 : 0xffffff00;
        put32((uint8_t *)&l->netmask, mask);
    }
    /* A router outside of the network could not be reached. */
    if (!host_address(l->gateway) || ((l->gateway ^ l->address) & l->netmask) || l->gateway == l->address)
        l->gateway = 0;
    if (!host_address(l->dns)) l->dns = 0;
    if (!l->seconds) l->seconds = 3600;
    if (l->seconds != UINT32_MAX && l->seconds < 60) l->seconds = 60;
    if (!l->t2 || l->t2 >= l->seconds) l->t2 = (uint32_t)((uint64_t)l->seconds * 7 / 8);
    if (!l->t1 || l->t1 >= l->t2) l->t1 = l->seconds / 2 < l->t2 ? l->seconds / 2 : l->t2 / 2;
    return true;
}

uint32_t link_local_address(const uint8_t mac[6], unsigned attempt)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) h = (h ^ mac[i]) * 16777619u;
    for (unsigned i = 0; i <= attempt; i++) h = (h ^ (h >> 13)) * 16777619u + 0x9e3779b9u;
    /* 169.254.1.0 - 169.254.254.255, RFC 3927 */
    uint32_t host = 256 + (h >> 8) % (254 * 256), address;
    put32((uint8_t *)&address, 0xa9fe0000u | host);
    return address;
}

/* --- State machine ---------------------------------------------------------------------- */
/* seconds +- up to one second, so that a building full of machines does not
 * answer a power failure with synchronous requests. */
static uint64_t jitter(struct dhcp_client *c, uint64_t ms)
{
    return ms - SECOND + next_random(c) % (2 * SECOND);
}
static void send(struct dhcp_client *c, enum dhcp_type type, uint64_t now, struct dhcp_action *out)
{
    out->length = dhcp_build(c, type, now, out->packet, sizeof(out->packet));
    out->dest_ip = c->state == DHCP_RENEWING ? c->lease.server : 0xffffffffu;
    out->what |= DHCP_ACT_SEND;
}
static void restart(struct dhcp_client *c, uint64_t now, uint64_t delay)
{
    c->state = DHCP_INIT;
    c->tries = 0;
    c->have_lease = false;
    c->deadline = now + delay;
}

void dhcp_init(struct dhcp_client *c, const uint8_t mac[6], const char *hostname, uint32_t seed)
{
    memset(c, 0, sizeof(*c));
    memcpy(c->mac, mac, 6);
    size_t n = strnlen(hostname, sizeof(c->hostname) - 1);
    memcpy(c->hostname, hostname, n);
    c->random = seed ? seed : 1;
    c->deadline = NEVER;
}
void dhcp_start(struct dhcp_client *c, uint64_t now)
{
    c->started = now;
    c->xid = next_random(c);
    c->tries = 0;
    c->fallback = false;
    c->failures = 0;
    c->deadline = now;
    c->state = c->have_lease && now < c->expires_at ? DHCP_REBOOTING : DHCP_INIT;
    if (c->state == DHCP_INIT) c->have_lease = false;
}
void dhcp_stop(struct dhcp_client *c)
{
    c->state = DHCP_STOPPED;
    c->deadline = NEVER;
}

void dhcp_timer(struct dhcp_client *c, uint64_t now, struct dhcp_action *out)
{
    memset(out, 0, sizeof(*out));
    if (now < c->deadline) return;
    switch (c->state) {
    case DHCP_STOPPED:
    case DHCP_CHECKING:
        c->deadline = NEVER;
        return;
    case DHCP_INIT:
        c->started = now;
        c->xid = next_random(c);
        c->state = DHCP_SELECTING;
        c->tries = 0;
        /* fall through */
    case DHCP_SELECTING:
        if (c->tries == DISCOVER_TRIES) {
            restart(c, now, RETRY_LATER);
            if (!c->fallback) out->what |= DHCP_ACT_FALLBACK;
            c->fallback = true;
            return;
        }
        send(c, DHCP_DISCOVER, now, out);
        c->deadline = now + jitter(c, (2 * SECOND) << c->tries++);
        return;
    case DHCP_REQUESTING:
    case DHCP_REBOOTING:
        if (c->tries == (c->state == DHCP_REBOOTING ? REBOOT_TRIES : REQUEST_TRIES)) {
            restart(c, now, 0);
            return;
        }
        send(c, DHCP_REQUEST, now, out);
        c->deadline = now + jitter(c, (2 * SECOND) << c->tries++);
        return;
    case DHCP_BOUND:
        c->state = DHCP_RENEWING;
        c->started = now;
        c->xid = next_random(c);
        /* fall through */
    case DHCP_RENEWING:
    case DHCP_REBINDING:
        if (now >= c->expires_at) {
            restart(c, now, 0);
            out->what |= DHCP_ACT_UNCONFIGURE;
            return;
        }
        if (now >= c->t2_at) c->state = DHCP_REBINDING;
        send(c, DHCP_REQUEST, now, out);
        /* Half of the remaining time, but at least a minute (4.4.5). */
        uint64_t end = c->state == DHCP_RENEWING ? c->t2_at : c->expires_at;
        uint64_t wait = (end - now) / 2;
        if (wait < 60 * SECOND) wait = 60 * SECOND;
        c->deadline = now + wait < end ? now + wait : end;
        return;
    }
}

static void bind_lease(struct dhcp_client *c, uint64_t now)
{
    const struct dhcp_lease *l = &c->lease;
    bool forever = l->seconds == UINT32_MAX;
    c->state = DHCP_BOUND;
    c->have_lease = true;
    c->fallback = false;
    c->failures = 0;
    c->tries = 0;
    c->t1_at = forever ? NEVER : c->started + l->t1 * SECOND;
    c->t2_at = forever ? NEVER : c->started + l->t2 * SECOND;
    c->expires_at = forever ? NEVER : c->started + l->seconds * SECOND;
    c->deadline = c->t1_at > now ? c->t1_at : now + 60 * SECOND;
}

void dhcp_receive(struct dhcp_client *c, uint64_t now, const uint8_t *packet, size_t n,
                  struct dhcp_action *out)
{
    struct dhcp_reply r;
    memset(out, 0, sizeof(*out));
    if (!dhcp_parse(packet, n, c->xid, c->mac, &r)) return;
    if (c->state == DHCP_SELECTING) {
        if (r.type != DHCP_OFFER || !r.lease.server) return;
        c->lease = r.lease;
        c->state = DHCP_REQUESTING;
        c->tries = 0;
        c->deadline = now;
        dhcp_timer(c, now, out);
        return;
    }
    bool renewal = c->state == DHCP_RENEWING || c->state == DHCP_REBINDING;
    if (c->state != DHCP_REQUESTING && c->state != DHCP_REBOOTING && !renewal) return;
    if (r.type == DHCP_NAK) {
        /* Only the server we asked may refuse the offer. */
        if (c->state == DHCP_REQUESTING && r.lease.server && r.lease.server != c->lease.server) return;
        bool in_use = renewal || c->state == DHCP_REBOOTING;
        restart(c, now, ++c->failures > 3 ? 10 * SECOND : SECOND);
        if (in_use) out->what |= DHCP_ACT_UNCONFIGURE;
        return;
    }
    if (r.type != DHCP_ACK) return;
    if (!r.lease.server) r.lease.server = c->lease.server;
    if (renewal) {
        bool changed = memcmp(&r.lease, &c->lease, offsetof(struct dhcp_lease, server)) != 0;
        c->lease = r.lease;
        bind_lease(c, now);
        if (changed) out->what |= DHCP_ACT_CONFIGURE;
        return;
    }
    c->lease = r.lease;
    c->state = DHCP_CHECKING;
    c->deadline = NEVER;
    out->what |= DHCP_ACT_CHECK;
}

void dhcp_checked(struct dhcp_client *c, uint64_t now, bool in_use, struct dhcp_action *out)
{
    memset(out, 0, sizeof(*out));
    if (c->state != DHCP_CHECKING) return;
    if (in_use) {
        send(c, DHCP_DECLINE, now, out);
        restart(c, now, 10 * SECOND);           /* RFC 2131 3.1.5 */
        return;
    }
    bind_lease(c, now);
    out->what |= DHCP_ACT_CONFIGURE;
}
