/* networkd: configures network interfaces.
 *
 *   networkd [-c file]
 *
 * Reads network.conf, runs a DHCP client per interface, checks addresses for
 * conflicts before use, falls back to 169.254/16 when no server answers, and
 * follows cable and configuration changes.  Messages go to stderr, which init
 * connects to the log. */
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <minios.h>

#include "config.h"
#include "dhcp.h"

#define CONFIG_PATH "/Library/Preferences/network.conf"
#define MAX_INTERFACES 8
#define POLL_MS 1000            /* interfaces and configuration file */

struct interface {
    char name[16];
    uint8_t mac[6];
    bool present, link;
    struct net_settings settings;
    struct dhcp_client dhcp;
    int fd;                     /* DHCP socket or -1 */
    unsigned link_local_tries;
};
static struct interface interfaces[MAX_INTERFACES];
static size_t interface_count;
static const char *config_path = CONFIG_PATH;
static char *config_text;
static size_t config_size;
static struct timespec config_time;
static bool config_exists;
static volatile sig_atomic_t stopping, reload;

static void message(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void message(const char *format, ...)
{
    char text[256];
    va_list ap;
    va_start(ap, format);
    vsnprintf(text, sizeof(text), format, ap);
    va_end(ap);
    fprintf(stderr, "networkd: %s\n", text);
}
static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
static uint32_t random32(void)
{
    uint32_t v;
    if (getrandom(&v, sizeof(v), 0) != (ssize_t)sizeof(v)) v = (uint32_t)now_ms() * 2654435761u;
    return v;
}
/* Four rotating buffers, enough for one message. */
static const char *show(uint32_t address)
{
    static char text[4][16];
    static unsigned next;
    uint8_t b[4];
    char *out = text[next++ % 4];
    memcpy(b, &address, 4);
    snprintf(out, 16, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    return out;
}

/* --- Kernel interface ---------------------------------------------------------------- */
static int configure(struct interface *i, uint32_t address, uint32_t netmask, uint32_t gateway,
                     uint32_t dns, uint32_t flags)
{
    struct netif_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    snprintf(cfg.name, sizeof(cfg.name), "%s", i->name);
    /* A server named in the file always wins over the one from DHCP. */
    if (i->settings.dns) dns = i->settings.dns;
    memcpy(cfg.ipv4, &address, 4);
    memcpy(cfg.netmask, &netmask, 4);
    memcpy(cfg.gateway, &gateway, 4);
    memcpy(cfg.dns, &dns, 4);
    cfg.flags = flags;
    cfg.mtu = i->settings.mtu;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    int r = fd < 0 ? -1 : ioctl(fd, NETIF_SET, &cfg);
    if (r < 0) message("%s: cannot configure %s: %s", i->name, show(address), strerror(errno));
    if (fd >= 0) close(fd);
    return r;
}
static int open_dhcp_socket(const struct interface *i)
{
    int one = 1, fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_UDP);
    if (fd < 0) return -1;
    struct sockaddr_in any;
    memset(&any, 0, sizeof(any));
    any.sin_family = AF_INET;
    any.sin_port = htons(DHCP_CLIENT_PORT);
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one)) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, i->name, (socklen_t)strlen(i->name)) < 0 ||
        bind(fd, (struct sockaddr *)&any, sizeof(any)) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

/* ARP probes (RFC 5227): does anybody already use the address?  Takes about
 * three quarters of a second. */
static bool address_in_use(const struct interface *i, uint32_t address)
{
    int fd = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC, htons(ETH_P_ARP));
    if (fd < 0) return false;
    bool used = false;
    uint8_t probe[28] = {0, 1, 8, 0, 6, 4, 0, 1};
    memcpy(probe + 8, i->mac, 6);
    memcpy(probe + 24, &address, 4);
    struct sockaddr_ll to;
    memset(&to, 0, sizeof(to));
    to.sll_family = AF_PACKET;
    to.sll_protocol = htons(ETH_P_ARP);
    to.sll_halen = 6;
    memset(to.sll_addr, 0xff, 6);
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, i->name, (socklen_t)strlen(i->name)) < 0) goto out;
    for (int n = 0; n < 3 && !used; n++) {
        if (sendto(fd, probe, sizeof(probe), 0, (struct sockaddr *)&to, sizeof(to)) < 0) break;
        uint64_t end = now_ms() + 250, now;
        while (!used && (now = now_ms()) < end) {
            uint8_t arp[64];
            struct pollfd p = {fd, POLLIN, 0};
            if (poll(&p, 1, (int)(end - now)) <= 0) continue;
            ssize_t got = recv(fd, arp, sizeof(arp), MSG_DONTWAIT);
            /* The owner answers, or somebody else is probing it now. */
            if (got < 28 || !memcmp(arp + 8, i->mac, 6)) continue;
            static const uint8_t nobody[4];
            used = !memcmp(arp + 14, &address, 4) ||
                   (!memcmp(arp + 14, nobody, 4) && !memcmp(arp + 24, &address, 4));
        }
    }
out:
    close(fd);
    return used;
}

/* --- Interfaces --------------------------------------------------------------------------- */
static void use_link_local(struct interface *i)
{
    for (; i->link_local_tries < 10; i->link_local_tries++) {
        uint32_t address = link_local_address(i->mac, i->link_local_tries);
        if (address_in_use(i, address)) continue;
        message("%s: no DHCP server, using %s", i->name, show(address));
        configure(i, address, htonl(0xffff0000), 0, 0, NETIF_UP | NETIF_DHCP);
        return;
    }
}
static void perform(struct interface *i, struct dhcp_action *a)
{
    struct dhcp_client *c = &i->dhcp;
    while (a->what) {
        unsigned what = a->what;
        a->what = 0;
        if (what & DHCP_ACT_UNCONFIGURE) {
            message("%s: address %s lost", i->name, show(c->lease.address));
            configure(i, 0, 0, 0, 0, NETIF_UP | NETIF_DHCP);
        }
        if (what & DHCP_ACT_SEND) {
            struct sockaddr_in to;
            memset(&to, 0, sizeof(to));
            to.sin_family = AF_INET;
            to.sin_port = htons(DHCP_SERVER_PORT);
            to.sin_addr.s_addr = a->dest_ip;
            /* A lost request is repeated like one lost on the network. */
            if (sendto(i->fd, a->packet, a->length, 0, (struct sockaddr *)&to, sizeof(to)) < 0 &&
                errno != EHOSTUNREACH && errno != ENETDOWN)
                message("%s: cannot send: %s", i->name, strerror(errno));
        }
        if (what & DHCP_ACT_CONFIGURE) {
            message("%s: %s from %s for %lu s, gateway %s", i->name, show(c->lease.address),
                    show(c->lease.server), (unsigned long)c->lease.seconds, show(c->lease.gateway));
            configure(i, c->lease.address, c->lease.netmask, c->lease.gateway, c->lease.dns,
                      NETIF_UP | NETIF_DHCP);
        }
        if (what & DHCP_ACT_FALLBACK) use_link_local(i);
        if (what & DHCP_ACT_CHECK) {
            bool used = address_in_use(i, c->lease.address);
            if (used) message("%s: %s is used by another host", i->name, show(c->lease.address));
            dhcp_checked(c, now_ms(), used, a);
        }
    }
}

static void link_changed(struct interface *i)
{
    message("%s: link %s", i->name, i->link ? "up" : "down");
    if (i->settings.mode != MODE_DHCP || i->fd < 0) return;
    if (i->link) dhcp_start(&i->dhcp, now_ms());
    else dhcp_stop(&i->dhcp);
}
/* Bring the interface into the state the configuration asks for. */
static void apply_settings(struct interface *i)
{
    if (i->fd >= 0) close(i->fd);
    i->fd = -1;
    dhcp_stop(&i->dhcp);
    const struct net_settings *s = &i->settings;
    if (s->mode == MODE_OFF) {
        configure(i, 0, 0, 0, 0, 0);
        message("%s: off", i->name);
        return;
    }
    if (s->mode == MODE_STATIC) {
        if (configure(i, 0, 0, 0, 0, NETIF_UP)) return;
        if (i->link && address_in_use(i, s->address))
            message("%s: warning: %s is used by another host", i->name, show(s->address));
        if (!configure(i, s->address, s->netmask, s->gateway, s->dns, NETIF_UP))
            message("%s: static address %s, gateway %s", i->name, show(s->address), show(s->gateway));
        return;
    }
    char hostname[64] = "";
    gethostname(hostname, sizeof(hostname) - 1);
    dhcp_init(&i->dhcp, i->mac, hostname, random32());
    if (configure(i, 0, 0, 0, 0, NETIF_UP | NETIF_DHCP)) return;
    i->fd = open_dhcp_socket(i);
    if (i->fd < 0) message("%s: cannot open the DHCP socket: %s", i->name, strerror(errno));
    else if (i->link) dhcp_start(&i->dhcp, now_ms());
}
static void load_settings(struct interface *i, struct net_settings *out)
{
    char error[128];
    config_lookup(config_text ? config_text : "", config_size, i->name, out, error, sizeof(error));
    if (error[0]) message("%s: %s", config_path, error);
}

/* False when nothing changed.  A missing file means "DHCP everywhere". */
static bool read_config(void)
{
    struct stat st;
    int fd = open(config_path, O_RDONLY | O_CLOEXEC);
    bool exists = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size <= 65536;
    bool same = exists == config_exists &&
                (!exists || (st.st_mtim.tv_sec == config_time.tv_sec && (uint64_t)st.st_size == config_size &&
                             st.st_mtim.tv_nsec == config_time.tv_nsec));
    if (same && !reload) {
        if (fd >= 0) close(fd);
        return false;
    }
    char *text = exists ? malloc((size_t)st.st_size + 1) : NULL;
    size_t n = 0;
    while (text && n < (size_t)st.st_size) {
        ssize_t r = read(fd, text + n, (size_t)st.st_size - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    if (fd >= 0) close(fd);
    free(config_text);
    config_text = text;
    config_size = n;
    config_exists = exists;
    if (exists) config_time = st.st_mtim;
    reload = 0;
    return true;
}

static struct interface *find_interface(const char *name)
{
    for (size_t k = 0; k < interface_count; k++)
        if (!strcmp(interfaces[k].name, name)) return &interfaces[k];
    return NULL;
}
/* Native musl programs read /etc/resolv.conf. Only the optional image
 * installs this root-owned path and symlink. Leave other images untouched. */
static void publish_dns(const struct si_netif *list, size_t count)
{
    static uint32_t last;
    static int enabled = -1;
    const char *path = "/System/Linux/resolv.conf";
    const char *temp = "/System/Linux/.resolv.new";
    if (enabled < 0) enabled = access(path, F_OK) == 0;
    if (!enabled) return;
    uint32_t dns = 0;
    for (size_t i = 0; i < count; i++) {
        if (!list[i].running || !list[i].up || (list[i].flags & 1)) continue;
        memcpy(&dns, list[i].dns, sizeof(dns));
        if (dns) break;
    }
    if (last == dns) return;
    char line[64];
    int n = dns ? snprintf(line, sizeof(line), "nameserver %s\n", show(dns)) : 0;
    int fd = open(temp, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (fd < 0) return;
    int ok = !n || write(fd, line, (size_t)n) == n;
    if (close(fd) || !ok || rename(temp, path)) unlink(temp);
    else last = dns;
}

static void scan_interfaces(void)
{
    size_t count = 0;
    struct si_netif *list = minios_sysinfo_list(SYSINFO_NETIFS, sizeof(*list), 0, &count);
    if (!list) return;
    publish_dns(list, count);
    for (size_t k = 0; k < interface_count; k++) interfaces[k].present = false;
    for (size_t k = 0; k < count; k++) {
        const struct si_netif *si = &list[k];
        if (si->flags & 1) continue;            /* loopback */
        struct interface *i = find_interface(si->name);
        bool link = si->running;
        if (!i) {
            if (interface_count == MAX_INTERFACES) continue;
            i = &interfaces[interface_count++];
            memset(i, 0, sizeof(*i));
            snprintf(i->name, sizeof(i->name), "%s", si->name);
            memcpy(i->mac, si->mac, 6);
            i->fd = -1;
            i->link = link;
            i->present = true;
            load_settings(i, &i->settings);
            apply_settings(i);
        } else if (link != i->link) {
            i->link = link;
            link_changed(i);
        }
        i->present = true;
    }
    free(list);
    /* Unplugged adapters. */
    for (size_t k = 0; k < interface_count;) {
        if (interfaces[k].present) {
            k++;
            continue;
        }
        message("%s: removed", interfaces[k].name);
        if (interfaces[k].fd >= 0) close(interfaces[k].fd);
        interfaces[k] = interfaces[--interface_count];
    }
}
static void config_changed(void)
{
    for (size_t k = 0; k < interface_count; k++) {
        struct interface *i = &interfaces[k];
        struct net_settings s;
        load_settings(i, &s);
        if (!memcmp(&s, &i->settings, sizeof(s))) continue;
        i->settings = s;
        message("%s: configuration changed", i->name);
        apply_settings(i);
    }
}

static void receive(struct interface *i)
{
    uint8_t packet[1500];
    struct dhcp_action action;
    for (int n = 0; n < 16 && i->fd >= 0; n++) {
        struct sockaddr_in from;
        socklen_t len = sizeof(from);
        ssize_t r = recvfrom(i->fd, packet, sizeof(packet), 0, (struct sockaddr *)&from, &len);
        if (r < 0) return;
        if (from.sin_port != htons(DHCP_SERVER_PORT)) continue;
        dhcp_receive(&i->dhcp, now_ms(), packet, (size_t)r, &action);
        perform(i, &action);
    }
}

static void on_signal(int sig)
{
    if (sig == SIGHUP) reload = 1;
    else stopping = 1;
}

int main(int argc, char **argv)
{
    int option;
    while ((option = getopt(argc, argv, "c:")) != -1) {
        if (option != 'c') {
            fprintf(stderr, "usage: networkd [-c file]\n");
            return 2;
        }
        config_path = optarg;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGHUP, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    read_config();
    uint64_t next_scan = 0;
    while (!stopping) {
        uint64_t now = now_ms();
        if (now >= next_scan || reload) {
            if (read_config()) config_changed();
            scan_interfaces();
            next_scan = now_ms() + POLL_MS;
        }
        struct pollfd fds[MAX_INTERFACES];
        uint64_t wake = next_scan;
        for (size_t k = 0; k < interface_count; k++) {
            struct interface *i = &interfaces[k];
            struct dhcp_action action;
            if (i->fd >= 0) {
                dhcp_timer(&i->dhcp, now_ms(), &action);
                perform(i, &action);
                if (i->dhcp.deadline < wake) wake = i->dhcp.deadline;
            }
            fds[k] = (struct pollfd){i->fd, POLLIN, 0};
        }
        now = now_ms();
        int ready = poll(fds, interface_count, wake > now ? (int)(wake - now) : 0);
        for (size_t k = 0; ready > 0 && k < interface_count; k++)
            if (fds[k].fd >= 0 && fds[k].revents) receive(&interfaces[k]);
    }
    /* The configuration stays: a restarted daemon or a clean shutdown must not
     * cut connections that are still in use. */
    return 0;
}
