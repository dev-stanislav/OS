/* Simulated hosts, each with its own instance of the real stack, on one
 * Ethernet segment with configurable faults. */
#pragma once

#include "kshim.h"

#include "../../../kernel/net/test_socket.h"

#define SIM_HOSTS 4
struct sim_link {
    u32 loss, duplicate, reorder, corrupt;      /* per 1000 frames */
    u64 delay_ns, jitter_ns;
    u32 max_frame;              /* longer frames vanish; 0 = no limit */
    /* Sees every frame; true = the hook took care of it (drop, answer). */
    bool (*hook)(struct netif *from, const u8 *frame, u32 len);
};
struct sim_host {
    struct net net;
    struct netif nif;
    u32 ip_be;
};
extern struct sim_link sim_link;
extern struct sim_host *sim_hosts[SIM_HOSTS];
extern u32 sim_in_flight, sim_frames, sim_dropped;

/* n hosts 10.0.0.1 ... 10.0.0.n, /24, perfect link with 1 ms delay. */
void sim_start(unsigned n);
/* Everything must be closed; false if memory or connections are left. */
bool sim_stop(void);
void sim_seed(u32 seed);
u32 sim_random(void);
/* Deliver a frame to a host as if it came from the wire. */
void sim_inject(struct sim_host *h, const void *frame, u32 len);
void sim_capture(const char *path);     /* pcap; NULL = stop */
/* Checks lengths and checksums of a frame independently of the stack. */
bool sim_verify_frame(const u8 *frame, u32 len);
extern u32 sim_bad_frames;              /* sent by the stack, must stay 0 */

struct sim_task {
    void (*fn)(void *);
    void *arg;
    bool done;
};
void sim_spawn(struct sim_task *t, const char *name, void (*fn)(void *), void *arg);
bool sim_join(struct sim_task *t, u64 timeout_ns);
