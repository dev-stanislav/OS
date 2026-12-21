/* Network stack: packet buffers, interfaces and helpers for drivers.
 *
 * Context rules: all protocol work runs in thread context under the lock of
 * one `struct net` (system calls, and the "net" kernel thread which handles
 * received packets and timers).  Interrupt handlers only call pbuf_alloc(),
 * pbuf_free(), netif_rx() and netif_set_link(). */
#pragma once

#include <kernel/list.h>
#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/sync.h>
#include <kernel/types.h>
#include <minios/socket.h>

/* --- Byte order.  Fields and variables named *_be hold network order. ------- */
static inline u16 htons(u16 v) { return __builtin_bswap16(v); }
static inline u16 ntohs(u16 v) { return __builtin_bswap16(v); }
static inline u32 htonl(u32 v) { return __builtin_bswap32(v); }
static inline u32 ntohl(u32 v) { return __builtin_bswap32(v); }

/* --- Internet checksum ------------------------------------------------------- */
/* Adds n bytes to a running sum; only the last block may have an odd length. */
u32 csum_add(u32 sum, const void *data, size_t n);
u32 csum_pseudo(u32 src_be, u32 dst_be, u8 proto, u16 len);
static inline u16 csum_finish(u32 sum)          /* store as is: network order */
{
    sum = (sum & 0xffff) + (sum >> 16);
    sum = (sum & 0xffff) + (sum >> 16);
    return (u16)~sum;
}
static inline u16 csum(const void *data, size_t n) { return csum_finish(csum_add(0, data, n)); }

/* --- Packet buffers: one contiguous frame with room for headers in front ----- */
#define PBUF_HEADROOM 128       /* Ethernet + IPv4 + TCP with options */
struct netif;
struct pbuf {
    struct list_node node;
    struct netif *nif;          /* receiving interface */
    u8 *data;                   /* current layer */
    u32 len;
    u32 size;                   /* capacity of buf */
    u16 l2, l3;                 /* received: offsets of the headers in buf */
    u16 ethertype;              /* host order */
    u8 pkttype;                 /* PACKET_* */
    u32 src_be, dst_be;         /* received IPv4 addresses */
    u8 buf[] __aligned(16);
};
/* Uninitialised payload of len bytes; any context. */
struct pbuf *pbuf_alloc(u32 len) __must_check;
void pbuf_free(struct pbuf *p);
struct pbuf *pbuf_clone(const struct pbuf *p) __must_check;
/* Prepend n bytes (the caller knows that they fit), return the new start. */
void *pbuf_push(struct pbuf *p, u32 n);
/* Drop n leading bytes; false when the packet is shorter. */
bool pbuf_pull(struct pbuf *p, u32 n) __must_check;
/* Memory charged to a socket that queues the packet. */
static inline u32 pbuf_footprint(const struct pbuf *p) { return (u32)sizeof(*p) + p->size; }

/* --- Interfaces ---------------------------------------------------------------- */
#define ETH_HLEN 14
#define ETH_MIN_FRAME 60        /* without the frame check sequence */
#define ETH_MAX_FRAME 1514
struct ethhdr {
    u8 dst[6], src[6];
    u16 type_be;
} __packed;

struct netif_stats {
    u64 rx_packets, tx_packets, rx_bytes, tx_bytes;
    u64 rx_errors, tx_errors, rx_dropped;
};

#define NIF_LOOPBACK 1          /* no ARP, frames come back to us */
struct net;
struct route;

/* The driver fills in the first part and keeps the structure allocated. */
struct netif {
    char name[16];              /* "" = next free "ethN" */
    const char *driver;
    u8 mac[6];
    u32 mtu;                    /* 0 = 1500 */
    u32 max_mtu;                /* 0 = same as mtu */
    u32 features;               /* NIF_* */
    void *priv;
    /* Administrative state changes, thread context; both may be NULL. */
    int (*open)(struct netif *nif);
    void (*stop)(struct netif *nif);
    /* Send the Ethernet frame p->data[0..len) and always consume p.  Thread
     * context, must not block.  0 or -errno (ring full: -ENOBUFS). */
    int (*transmit)(struct netif *nif, struct pbuf *p);

    /* Owned by the stack. */
    struct net *net;
    struct list_node node;
    int index;                  /* from 1 */
    bool up;                    /* administrative */
    bool link;                  /* carrier, see netif_set_link() */
    bool link_seen;             /* state the stack last acted on */
    u32 ip_be, mask_be, gw_be, dns_be;
    u32 flags;                  /* NETIF_* of the configuration */
    struct netif_stats stats;   /* rx_errors, rx_dropped: driver may add */
    list_t arp;
    u32 arp_count;
    u64 conflict_ns;            /* last defended address conflict */
    u32 conflicts;
};

/* Adds the interface (down, no address).  Usable from INIT_DRIVER on. */
int netif_register(struct netif *nif);
void netif_unregister(struct netif *nif);
/* Received frame, starting with the Ethernet header, without FCS.  Any
 * context; always consumes p. */
void netif_rx(struct netif *nif, struct pbuf *p);
void netif_set_link(struct netif *nif, bool link);      /* any context */

/* For code inside the kernel (tests, boot): same checks as NETIF_SET. */
struct netif *netif_find(const char *name);
struct netif *netif_next(struct netif *prev);           /* NULL = first */
int netif_configure(struct netif *nif, const struct netif_config *cfg);
void netif_get_config(struct netif *nif, struct netif_config *out);
