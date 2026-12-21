/* Sockets: the generic layer (kernel/ipc/socket.c) owns descriptors, user
 * copies and system calls; protocols implement struct proto_ops with kernel
 * buffers.  AF_UNIX lives in kernel/ipc/unix.c, AF_INET in kernel/net. */
#pragma once

#include <kernel/file.h>
#include <kernel/sync.h>
#include <kernel/types.h>
#include <minios/socket.h>
#include <minios/sysinfo.h>

/* One send or receive.  `buf` is kernel memory.  Descriptors travel as
 * referenced files (AF_UNIX only). */
struct kmsg {
    struct sockaddr_storage name;       /* send: destination; recv: source */
    socklen_t namelen;                  /* 0 = none */
    void *buf;
    size_t len;
    struct file *files[SCM_MAX_FD];
    unsigned nfiles;
    u32 out_flags;                      /* recv: MSG_TRUNC, MSG_CTRUNC */
};

struct socket {
    int family, type, protocol;
    const struct proto_ops *ops;
    void *sk;                   /* protocol state */
    struct file *file;          /* back pointer, not a reference */
    struct waitq wait;          /* readers, writers, accept, connect, poll */
    int error;                  /* pending asynchronous error (positive) */
    u64 rcv_timeout, snd_timeout;       /* ns, WAIT_FOREVER by default */
    bool listening;
};

/* Blocking operations honour O_NONBLOCK / MSG_DONTWAIT (flags) and return
 * -EINTR on signals.  sendmsg returns bytes queued; recvmsg 0 at end. */
struct proto_ops {
    int family, type;           /* matched by socket(2) */
    int (*create)(struct socket *s, int protocol);
    void (*release)(struct socket *s);
    int (*pair)(struct socket *a, struct socket *b);            /* socketpair */
    int (*bind)(struct socket *s, const struct sockaddr *addr, socklen_t len);
    int (*listen)(struct socket *s, int backlog);
    /* `child` is a fresh socket of the same kind to be connected. */
    int (*accept)(struct socket *s, struct socket *child, u32 flags);
    int (*connect)(struct socket *s, const struct sockaddr *addr, socklen_t len, u32 flags);
    int (*shutdown)(struct socket *s, int how);
    ssize_t (*sendmsg)(struct socket *s, struct kmsg *msg, u32 flags);
    ssize_t (*recvmsg)(struct socket *s, struct kmsg *msg, u32 flags);
    int (*getname)(struct socket *s, struct sockaddr_storage *out, bool peer);  /* length */
    int (*setsockopt)(struct socket *s, int level, int opt, const void *val, size_t len);
    int (*getsockopt)(struct socket *s, int level, int opt, void *val, size_t *len);
    long (*ioctl)(struct socket *s, u32 cmd, uintptr_t arg);    /* raw user value */
    u32 (*poll)(struct socket *s, struct poll_table *pt);
    void (*info)(struct socket *s, struct si_socket *out);      /* netstat */
    struct proto_ops *next;
};
int proto_register(struct proto_ops *ops);
/* The socket behind a descriptor's file, or NULL. */
struct socket *socket_from_file(struct file *f);
