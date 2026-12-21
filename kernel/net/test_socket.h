/* Sockets for tests, driven through struct proto_ops without descriptors. */
#pragma once

#include <kernel/mm.h>
#include <kernel/sched.h>

#include "tcp.h"

static inline struct socket *t_socket(struct net *net, struct proto_ops *ops, int protocol)
{
    struct socket *s = kzalloc(sizeof(*s));
    if (!s) return NULL;
    s->family = ops->family;
    s->type = ops->type;
    s->protocol = protocol;
    s->ops = ops;
    waitq_init(&s->wait);
    s->rcv_timeout = s->snd_timeout = WAIT_FOREVER;
    struct net *saved = net_current;
    net_current = net;
    int err = ops->create(s, protocol);
    net_current = saved;
    if (!err) return s;
    kfree(s);
    return NULL;
}
static inline void t_close(struct socket *s)
{
    if (!s) return;
    if (s->sk) s->ops->release(s);
    kfree(s);
}
static inline u32 t_ip(u8 a, u8 b, u8 c, u8 d) { return htonl((u32)a << 24 | b << 16 | c << 8 | d); }

static inline int t_bind(struct socket *s, u32 ip_be, u16 port)
{
    struct sockaddr_storage a;
    socklen_t n = sockaddr_in_put(&a, ip_be, htons(port));
    return s->ops->bind(s, (struct sockaddr *)&a, n);
}
static inline int t_connect(struct socket *s, u32 ip_be, u16 port, u32 flags)
{
    struct sockaddr_storage a;
    socklen_t n = sockaddr_in_put(&a, ip_be, htons(port));
    return s->ops->connect(s, (struct sockaddr *)&a, n, flags);
}
static inline struct socket *t_listen(struct net *net, u16 port, int backlog)
{
    struct socket *s = t_socket(net, &tcp_proto_ops, 0);
    int one = 1;
    if (!s) return NULL;
    s->ops->setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (!t_bind(s, 0, port) && !s->ops->listen(s, backlog)) return s;
    t_close(s);
    return NULL;
}
static inline struct socket *t_accept(struct socket *l, u32 flags, int *err)
{
    struct socket *c = kzalloc(sizeof(*c));
    if (!c) return NULL;
    c->family = l->family;
    c->type = l->type;
    c->ops = l->ops;
    waitq_init(&c->wait);
    c->rcv_timeout = c->snd_timeout = WAIT_FOREVER;
    int e = l->ops->accept(l, c, flags);
    if (err) *err = e;
    if (!e) return c;
    kfree(c);
    return NULL;
}
static inline ssize_t t_sendto(struct socket *s, const void *buf, size_t n, u32 ip_be, u16 port, u32 flags)
{
    struct kmsg m = {.buf = (void *)buf, .len = n};
    if (ip_be) m.namelen = sockaddr_in_put(&m.name, ip_be, htons(port));
    return s->ops->sendmsg(s, &m, flags);
}
static inline ssize_t t_send(struct socket *s, const void *buf, size_t n, u32 flags)
{
    return t_sendto(s, buf, n, 0, 0, flags);
}
static inline ssize_t t_recv(struct socket *s, void *buf, size_t n, u32 flags)
{
    struct kmsg m = {.buf = buf, .len = n};
    return s->ops->recvmsg(s, &m, flags);
}
static inline ssize_t t_recvfrom(struct socket *s, void *buf, size_t n, u32 flags, u32 *ip_be, u16 *port)
{
    struct kmsg m = {.buf = buf, .len = n};
    ssize_t r = s->ops->recvmsg(s, &m, flags);
    const struct sockaddr_in *in = (const void *)&m.name;
    if (ip_be) *ip_be = in->sin_addr.s_addr;
    if (port) *port = ntohs(in->sin_port);
    return r;
}
