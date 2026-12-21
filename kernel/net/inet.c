/* What all Internet sockets share: addresses, options, configuration ioctls. */
#include <kernel/dev.h>
#include <kernel/mm.h>
#include <kernel/process.h>
#include <kernel/vm.h>
#include <minios/tty.h>

#include "stack.h"

#define PORT_FIRST 49152u       /* dynamic range, RFC 6335 */
#define PORT_COUNT 16384u

void isock_init(struct isock *sk, struct socket *so, enum sock_kind kind)
{
    memset(sk, 0, sizeof(*sk));
    list_init(&sk->node);
    list_init(&sk->rxq);
    sk->net = net_current;
    sk->so = so;
    sk->kind = kind;
    sk->pid = current_proc->pid;
    sk->rcvbuf = 256 * 1024;
    sk->sndbuf = 128 * 1024;
}
void sock_wake(struct isock *sk)
{
    if (sk->so) waitq_wake_all(&sk->so->wait);
}
void sock_error(struct isock *sk, int error)
{
    if (!sk->so) return;
    sk->so->error = error;
    waitq_wake_all(&sk->so->wait);
}
int sock_take_error(struct isock *sk)
{
    int error = sk->so->error;
    sk->so->error = 0;
    return -error;
}

int sockaddr_in_get(const struct sockaddr *addr, socklen_t len, u32 *ip_be, u16 *port_be)
{
    const struct sockaddr_in *in = (const void *)addr;
    if (len < offsetof(struct sockaddr_in, sin_zero)) return -EINVAL;
    if (in->sin_family != AF_INET) return -EAFNOSUPPORT;
    *ip_be = in->sin_addr.s_addr;
    *port_be = in->sin_port;
    return 0;
}
socklen_t sockaddr_in_put(struct sockaddr_storage *out, u32 ip_be, u16 port_be)
{
    struct sockaddr_in *in = (void *)out;
    memset(in, 0, sizeof(*in));
    in->sin_family = AF_INET;
    in->sin_addr.s_addr = ip_be;
    in->sin_port = port_be;
    return sizeof(*in);
}

u16 ephemeral_port(struct isock *sk, bool (*usable)(struct isock *sk, u16 port_be))
{
    u32 start = random_u32();
    for (u32 i = 0; i < PORT_COUNT; i++) {
        u16 port_be = htons((u16)(PORT_FIRST + (start + i) % PORT_COUNT));
        if (usable(sk, port_be)) return port_be;
    }
    return 0;
}

/* --- Options --------------------------------------------------------------------- */
static int bind_to_device(struct isock *sk, const char *val, size_t len)
{
    char name[16] = "";
    struct netif *nif;
    if (len >= sizeof(name)) len = sizeof(name) - 1;
    memcpy(name, val, len);
    if (!name[0]) {
        sk->ifindex = 0;
        return 0;
    }
    list_for_each(nif, &sk->net->netifs, node)
        if (!strcmp(nif->name, name)) {
            sk->ifindex = nif->index;
            return 0;
        }
    return -ENODEV;
}
int isock_setsockopt(struct isock *sk, int level, int opt, const void *val, size_t len)
{
    if (level == SOL_SOCKET && opt == SO_BINDTODEVICE) return bind_to_device(sk, val, len);
    int v;
    if (len < sizeof(v)) return -EINVAL;
    memcpy(&v, val, sizeof(v));
    if (level == SOL_SOCKET) {
        switch (opt) {
        case SO_REUSEADDR: sk->reuse = v != 0; return 0;
        case SO_BROADCAST: sk->broadcast = v != 0; return 0;
        case SO_SNDBUF: sk->sndbuf = v < 0 ? SOCKBUF_MAX : CLAMP((u32)v, SOCKBUF_MIN, SOCKBUF_MAX); return 0;
        case SO_RCVBUF: sk->rcvbuf = v < 0 ? SOCKBUF_MAX : CLAMP((u32)v, SOCKBUF_MIN, SOCKBUF_MAX); return 0;
        }
    } else if (level == IPPROTO_IP && opt == IP_TTL) {
        if (v == -1) v = 0;
        else if (v < 1 || v > 255) return -EINVAL;
        sk->ttl = (u8)v;
        return 0;
    }
    return -ENOPROTOOPT;
}
int isock_getsockopt(struct isock *sk, int level, int opt, void *val, size_t *len)
{
    int v;
    if (level == SOL_SOCKET) {
        switch (opt) {
        case SO_REUSEADDR: v = sk->reuse; break;
        case SO_BROADCAST: v = sk->broadcast; break;
        case SO_SNDBUF: v = (int)sk->sndbuf; break;
        case SO_RCVBUF: v = (int)sk->rcvbuf; break;
        case SO_TYPE: v = sk->so->type; break;
        case SO_ERROR: v = -sock_take_error(sk); break;
        default: return -ENOPROTOOPT;
        }
    } else if (level == IPPROTO_IP && opt == IP_TTL) {
        v = sk->ttl ? sk->ttl : IP_DEFAULT_TTL;
    } else {
        return -ENOPROTOOPT;
    }
    if (*len > sizeof(v)) *len = sizeof(v);
    memcpy(val, &v, *len);
    return 0;
}

int inet_getname(struct isock *sk, struct sockaddr_storage *out, bool peer)
{
    if (peer && !sk->raddr_be) return -ENOTCONN;
    return (int)(peer ? sockaddr_in_put(out, sk->raddr_be, sk->rport_be)
                      : sockaddr_in_put(out, sk->laddr_be, sk->lport_be));
}
void inet_info(struct isock *sk, struct si_socket *out)
{
    out->pid = sk->pid;
    memcpy(out->laddr, &sk->laddr_be, 4);
    memcpy(out->raddr, &sk->raddr_be, 4);
    out->lport = ntohs(sk->lport_be);
    out->rport = ntohs(sk->rport_be);
    out->rx_queued = sk->rxq_bytes;
}

long inet_ioctl(struct net *net, u32 cmd, uintptr_t arg)
{
    struct netif_config cfg;
    struct netif *nif, *found = NULL;
    if (cmd != NETIF_SET && cmd != NETIF_GET) return -ENOTTY;
    if (cmd == NETIF_SET && !capable()) return -EPERM;
    if (copy_from_user(&cfg, (const void __user *)arg, sizeof(cfg))) return -EFAULT;
    cfg.name[sizeof(cfg.name) - 1] = 0;
    list_for_each(nif, &net->netifs, node)
        if (!strcmp(nif->name, cfg.name)) found = nif;
    if (!found) return -ENODEV;
    if (cmd == NETIF_SET) return netif_configure(found, &cfg);
    netif_get_config(found, &cfg);
    return copy_to_user((void __user *)arg, &cfg, sizeof(cfg)) ? -EFAULT : 0;
}
