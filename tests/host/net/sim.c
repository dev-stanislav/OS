#include "sim.h"

#include <kernel/ktest.h>
#include <kernel/sysinfo.h>

struct sim_link sim_link;
struct sim_host *sim_hosts[SIM_HOSTS];
u32 sim_in_flight, sim_frames, sim_dropped, sim_bad_frames;
static u32 rng = 1;
static size_t live_before;
static void *pcap;
static u64 pcap_pos;

/* --- Kernel services the shim does not have -------------------------------------- */
int proto_register(struct proto_ops *ops) { (void)ops; return 0; }
int sysinfo_register(int what, sysinfo_fn fn) { (void)what; (void)fn; return 0; }
void poll_wait(struct file *f, struct waitq *q, struct poll_table *pt) { (void)f; (void)q; (void)pt; }
__weak void thread_set_priority(struct thread *t, enum sched_class c, int nice) { (void)t; (void)c; (void)nice; }

void host_setup(void)
{
    extern int host_net_ready;
    host_net_ready = net_init(net_current);
}
int host_net_ready = -1;

void sim_seed(u32 seed) { rng = seed ? seed : 1; }
u32 sim_random(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
static bool chance(u32 per_mille) { return per_mille && sim_random() % 1000 < per_mille; }

/* --- Capture and verification ------------------------------------------------------- */
int creat(const char *path, unsigned mode);     /* from the C library */
int close(int fd);
void sim_capture(const char *path)
{
    if (pcap) host_file_close(pcap);
    if (path) close(creat(path, 0644));
    pcap = path ? host_file_open(path, true) : NULL;
    pcap_pos = 0;
    if (!pcap) return;
    struct { u32 magic; u16 major, minor; u32 zone, sigfigs, snaplen, network; } h =
        {0xa1b2c3d4, 2, 4, 0, 0, 65535, 1};
    host_file_pwrite(pcap, &h, sizeof(h), 0);
    pcap_pos = sizeof(h);
}
static void record(const u8 *frame, u32 len)
{
    if (!pcap) return;
    u64 now = ktime_ns();
    u32 h[4] = {(u32)(now / NSEC_PER_SEC), (u32)(now % NSEC_PER_SEC / 1000), len, len};
    host_file_pwrite(pcap, h, sizeof(h), pcap_pos);
    host_file_pwrite(pcap, frame, len, pcap_pos + sizeof(h));
    pcap_pos += sizeof(h) + len;
}

/* Deliberately a different, plain implementation. */
static u16 slow_sum(const u8 *p, u32 n, u32 sum)
{
    for (u32 i = 0; i < n; i++) sum += i & 1 ? p[i] : (u32)p[i] << 8;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (u16)sum;
}
static u32 be16(const u8 *p) { return (u32)p[0] << 8 | p[1]; }
bool sim_verify_frame(const u8 *f, u32 len)
{
    if (len < 14) return false;
    if (be16(f + 12) == 0x0806) return len >= 60 && be16(f + 14) == 1 && be16(f + 16) == 0x800;
    if (be16(f + 12) != 0x0800) return true;
    const u8 *ip = f + 14;
    if (len < 34 || ip[0] >> 4 != 4) return false;
    u32 hlen = (ip[0] & 15) * 4u, total = be16(ip + 2);
    if (total > len - 14 || total < hlen || slow_sum(ip, hlen, 0) != 0xffff) return false;
    if (be16(ip + 6) & 0x3fff) return true;             /* fragments carry no full L4 */
    const u8 *l4 = ip + hlen;
    u32 n = total - hlen;
    if (ip[9] == 1) return n >= 8 && slow_sum(l4, n, 0) == 0xffff;
    u32 pseudo = slow_sum(ip + 12, 8, ip[9] + n);
    if (ip[9] == 17) return n >= 8 && be16(l4 + 4) == n && be16(l4 + 6) && slow_sum(l4, n, pseudo) == 0xffff;
    if (ip[9] == 6) return n >= 20 && (l4[12] >> 4) >= 5 && (l4[12] >> 4) * 4u <= n &&
                           slow_sum(l4, n, pseudo) == 0xffff;
    return true;
}

/* --- The wire --------------------------------------------------------------------------- */
struct flight {
    struct ktimer timer;
    struct netif *to;
    struct pbuf *p;
};
static void arrive(struct ktimer *timer)
{
    struct flight *f = container_of(timer, struct flight, timer);
    netif_rx(f->to, f->p);
    sim_in_flight--;
    kfree(f);
}
static void send_to(struct netif *to, const u8 *frame, u32 len, bool reorder)
{
    struct flight *f = kmalloc(sizeof(*f));
    struct pbuf *p = pbuf_alloc(len);
    if (!f || !p) {
        kfree(f);
        pbuf_free(p);
        return;
    }
    memcpy(p->data, frame, len);
    /* ARP has no checksum of its own; real networks have the frame check. */
    if (be16(frame + 12) != ETH_P_ARP && chance(sim_link.corrupt))
        p->data[sim_random() % len] ^= (u8)(1u << sim_random() % 8);
    f->to = to;
    f->p = p;
    ktimer_init(&f->timer, arrive);
    u64 delay = sim_link.delay_ns + (sim_link.jitter_ns ? sim_random() % sim_link.jitter_ns : 0);
    if (reorder) delay += 3 * sim_link.delay_ns + 200000;
    sim_in_flight++;
    ktimer_start(&f->timer, ktime_ns() + delay);
}
static int sim_transmit(struct netif *nif, struct pbuf *p)
{
    sim_frames++;
    record(p->data, p->len);
    if (!sim_verify_frame(p->data, p->len)) sim_bad_frames++;
    bool taken = sim_link.hook && sim_link.hook(nif, p->data, p->len);
    if (taken || (sim_link.max_frame && p->len > sim_link.max_frame) || chance(sim_link.loss)) {
        sim_dropped++;
    } else {
        int copies = chance(sim_link.duplicate) ? 2 : 1;
        bool reorder = chance(sim_link.reorder);
        for (unsigned i = 0; i < SIM_HOSTS; i++)
            for (int c = 0; sim_hosts[i] && &sim_hosts[i]->nif != nif && c < copies; c++)
                send_to(&sim_hosts[i]->nif, p->data, p->len, reorder);
    }
    pbuf_free(p);
    return 0;
}
void sim_inject(struct sim_host *h, const void *frame, u32 len)
{
    struct pbuf *p = pbuf_alloc(len);
    memcpy(p->data, frame, len);
    netif_rx(&h->nif, p);
}

void sim_start(unsigned n)
{
    ASSERT(host_net_ready == 0);
    /* Connections of earlier loopback tests would disturb the leak check. */
    while (net_current->tcp_count) host_run_for(NSEC_PER_SEC);
    host_run_for(NSEC_PER_MSEC);
    live_before = host_live_allocations();
    memset(&sim_link, 0, sizeof(sim_link));
    sim_link.delay_ns = NSEC_PER_MSEC;
    sim_frames = sim_dropped = sim_bad_frames = 0;
    sim_seed(12345);
    struct net *saved = net_current;
    for (unsigned i = 0; i < n; i++) {
        struct sim_host *h = kzalloc(sizeof(*h));
        ASSERT(h && !net_init(&h->net));
        h->nif.driver = "sim";
        memcpy(h->nif.mac, (u8[]){2, 0, 0, 0, 0, (u8)(i + 1)}, 6);
        h->nif.transmit = sim_transmit;
        h->nif.link = true;
        net_current = &h->net;
        ASSERT(!netif_register(&h->nif));
        net_current = saved;
        sim_hosts[i] = h;
        struct netif_config cfg = {.ipv4 = {10, 0, 0, (u8)(i + 1)}, .netmask = {255, 255, 255, 0},
                                   .flags = NETIF_UP};
        h->ip_be = t_ip(10, 0, 0, (u8)(i + 1));
        ASSERT(!netif_configure(&h->nif, &cfg));
    }
    host_run_for(10 * NSEC_PER_MSEC);
}
bool sim_stop(void)
{
    sim_link.loss = 1000;
    sim_link.hook = NULL;
    while (sim_in_flight) host_run_for(NSEC_PER_MSEC);
    for (unsigned i = 0; i < SIM_HOSTS; i++) {
        if (!sim_hosts[i]) continue;
        net_destroy(&sim_hosts[i]->net);
        kfree(sim_hosts[i]);
        sim_hosts[i] = NULL;
    }
    sim_capture(NULL);
    host_run_for(NSEC_PER_MSEC);
    if (host_live_allocations() != live_before)
        klog(LOG_WARN, "sim", "%lld allocations leaked",
             (long long)(host_live_allocations() - live_before));
    return host_live_allocations() == live_before;
}

/* --- Tasks --------------------------------------------------------------------------------- */
static void task_entry(void *arg)
{
    struct sim_task *t = arg;
    t->fn(t->arg);
    t->done = true;
}
void sim_spawn(struct sim_task *t, const char *name, void (*fn)(void *), void *arg)
{
    *t = (struct sim_task){fn, arg, false};
    kthread_create(name, task_entry, t);
}
bool sim_join(struct sim_task *t, u64 timeout_ns)
{
    u64 end = ktime_ns() + timeout_ns;
    while (!t->done && ktime_ns() < end) host_run_for(NSEC_PER_MSEC);
    return t->done;
}
