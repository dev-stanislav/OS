/* DHCP client (RFC 2131) without any input or output: the caller delivers
 * received packets and the time, and carries out the requested actions.  That
 * makes the whole protocol testable on any machine.
 *
 * Addresses are in network byte order, times in milliseconds. */
#ifndef NETWORKD_DHCP_H
#define NETWORKD_DHCP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DHCP_CLIENT_PORT 68
#define DHCP_SERVER_PORT 67
#define DHCP_MAX_PACKET 576

enum dhcp_type {
    DHCP_DISCOVER = 1, DHCP_OFFER, DHCP_REQUEST, DHCP_DECLINE, DHCP_ACK, DHCP_NAK, DHCP_RELEASE
};
struct dhcp_lease {
    uint32_t address, netmask, gateway, dns, server;
    uint32_t seconds, t1, t2;   /* durations; seconds == UINT32_MAX: for ever */
};
struct dhcp_reply {
    enum dhcp_type type;
    struct dhcp_lease lease;
};

enum dhcp_state {
    DHCP_STOPPED,
    DHCP_INIT,                  /* waiting before the next discover */
    DHCP_SELECTING, DHCP_REQUESTING, DHCP_REBOOTING, /* asking for the old address again */
    DHCP_CHECKING,              /* the caller looks for address conflicts */
    DHCP_BOUND, DHCP_RENEWING, DHCP_REBINDING
};
enum {
    DHCP_ACT_SEND = 1,          /* send packet to dest_ip:67 */
    DHCP_ACT_CHECK = 2,         /* is lease.address in use? -> dhcp_checked() */
    DHCP_ACT_CONFIGURE = 4,     /* use the lease */
    DHCP_ACT_UNCONFIGURE = 8,   /* stop using it */
    DHCP_ACT_FALLBACK = 16      /* nobody answers: use a link-local address */
};
struct dhcp_action {
    unsigned what;              /* DHCP_ACT_* */
    uint32_t dest_ip;
    uint8_t packet[DHCP_MAX_PACKET];
    size_t length;
};

struct dhcp_client {
    enum dhcp_state state;
    uint8_t mac[6];
    char hostname[64];
    uint32_t xid, random;       /* generator state */
    uint64_t started, deadline; /* deadline UINT64_MAX = nothing to do */
    unsigned tries, failures;
    bool fallback;              /* already reported */
    bool have_lease;
    struct dhcp_lease lease;
    uint64_t t1_at, t2_at, expires_at;
};

/* Forgets everything.  seed: any random number. */
void dhcp_init(struct dhcp_client *c, const uint8_t mac[6], const char *hostname, uint32_t seed);
/* Interface came up: ask for the previous address, or discover servers. */
void dhcp_start(struct dhcp_client *c, uint64_t now);
void dhcp_stop(struct dhcp_client *c);          /* link lost; keeps the lease */
/* All of these fill *out (what = 0 when there is nothing to do). */
void dhcp_timer(struct dhcp_client *c, uint64_t now, struct dhcp_action *out);
void dhcp_receive(struct dhcp_client *c, uint64_t now, const uint8_t *packet, size_t n,
                  struct dhcp_action *out);
void dhcp_checked(struct dhcp_client *c, uint64_t now, bool in_use, struct dhcp_action *out);

/* Pure helpers, exposed for tests. */
size_t dhcp_build(const struct dhcp_client *c, enum dhcp_type type, uint64_t now, uint8_t *buf,
                  size_t size);
bool dhcp_parse(const uint8_t *packet, size_t n, uint32_t xid, const uint8_t mac[6],
                struct dhcp_reply *out);
/* 169.254.x.y derived from the hardware address; attempt = 0, 1, 2... */
uint32_t link_local_address(const uint8_t mac[6], unsigned attempt);

#endif
