/* Sockets: AF_UNIX (local IPC with descriptor passing) and AF_INET. */
#ifndef _MINIOS_SOCKET_H
#define _MINIOS_SOCKET_H

#include <stddef.h>
#include <stdint.h>
#include <minios/fs.h>

typedef uint32_t socklen_t;
typedef uint16_t sa_family_t;

#define AF_UNSPEC 0
#define AF_UNIX 1
#define AF_LOCAL AF_UNIX
#define AF_INET 2
#define AF_PACKET 17
#define PF_UNIX AF_UNIX
#define PF_INET AF_INET

#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_RAW 3
#define SOCK_SEQPACKET 5        /* AF_UNIX: reliable, message boundaries */
#define SOCK_CLOEXEC O_CLOEXEC
#define SOCK_NONBLOCK O_NONBLOCK

#define IPPROTO_IP 0
#define IPPROTO_ICMP 1
#define IPPROTO_TCP 6
#define IPPROTO_UDP 17

struct sockaddr {
    sa_family_t sa_family;
    char sa_data[14];
};
struct sockaddr_un {
    sa_family_t sun_family;
    char sun_path[108];         /* filesystem path, or "\0name" (abstract) */
};
struct in_addr {
    uint32_t s_addr;            /* network byte order */
};
struct sockaddr_in {
    sa_family_t sin_family;
    uint16_t sin_port;          /* network byte order */
    struct in_addr sin_addr;
    uint8_t sin_zero[8];
};
/* AF_PACKET: whole frames (SOCK_RAW) or their payload (SOCK_DGRAM). */
struct sockaddr_ll {
    sa_family_t sll_family;
    uint16_t sll_protocol;      /* ETH_P_*, network byte order */
    int32_t sll_ifindex;        /* 0 = any, or the device bound by name */
    uint16_t sll_hatype;        /* 1 = Ethernet */
    uint8_t sll_pkttype;        /* PACKET_* */
    uint8_t sll_halen;
    uint8_t sll_addr[8];
};
#define ETH_P_ALL 0x0003
#define ETH_P_IP 0x0800
#define ETH_P_ARP 0x0806
#define PACKET_HOST 0
#define PACKET_BROADCAST 1
#define PACKET_MULTICAST 2
#define PACKET_OTHERHOST 3
#define PACKET_OUTGOING 4

struct sockaddr_storage {
    sa_family_t ss_family;
    char __data[126];
};

struct msghdr {
    void *msg_name;
    socklen_t msg_namelen;
    struct iovec *msg_iov;
    size_t msg_iovlen;
    void *msg_control;
    size_t msg_controllen;
    int msg_flags;
};
struct cmsghdr {
    size_t cmsg_len;
    int cmsg_level;
    int cmsg_type;
};
#define CMSG_ALIGN(n) (((n) + sizeof(size_t) - 1) & ~(sizeof(size_t) - 1))
#define CMSG_DATA(c) ((unsigned char *)((struct cmsghdr *)(c) + 1))
#define CMSG_SPACE(n) (CMSG_ALIGN(n) + CMSG_ALIGN(sizeof(struct cmsghdr)))
#define CMSG_LEN(n) (CMSG_ALIGN(sizeof(struct cmsghdr)) + (n))
#define CMSG_FIRSTHDR(m)                                                       \
    ((m)->msg_controllen >= sizeof(struct cmsghdr)                             \
         ? (struct cmsghdr *)(m)->msg_control                                  \
         : (struct cmsghdr *)0)
#define CMSG_NXTHDR(m, c)                                                      \
    ((char *)(c) + CMSG_ALIGN((c)->cmsg_len) + sizeof(struct cmsghdr) >        \
             (char *)(m)->msg_control + (m)->msg_controllen                    \
         ? (struct cmsghdr *)0                                                 \
         : (struct cmsghdr *)((char *)(c) + CMSG_ALIGN((c)->cmsg_len)))
#define SCM_RIGHTS 1            /* int fds[]; at most SCM_MAX_FD */
#define SCM_MAX_FD 16

#define MSG_PEEK 0x02
#define MSG_CTRUNC 0x08
#define MSG_TRUNC 0x20
#define MSG_DONTWAIT 0x40
#define MSG_WAITALL 0x100
#define MSG_NOSIGNAL 0x4000
#define MSG_CMSG_CLOEXEC 0x40000000

#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2

#define SOL_SOCKET 1
#define SO_REUSEADDR 2
#define SO_TYPE 3
#define SO_ERROR 4
#define SO_BROADCAST 6
#define SO_SNDBUF 7
#define SO_RCVBUF 8
#define SO_KEEPALIVE 9
#define SO_PEERCRED 17          /* AF_UNIX: struct ucred of the peer */
#define SO_RCVTIMEO 20          /* struct timeval */
#define SO_SNDTIMEO 21
#define SO_BINDTODEVICE 25
#define TCP_NODELAY 1
#define TCP_KEEPIDLE 4          /* seconds before the first probe */
#define TCP_KEEPINTVL 5         /* seconds between probes */
#define TCP_KEEPCNT 6           /* unanswered probes before giving up */
#define IP_TTL 2

/* si_socket.state of TCP sockets */
enum {
    TCP_ESTABLISHED = 1, TCP_SYN_SENT, TCP_SYN_RECV, TCP_FIN_WAIT1, TCP_FIN_WAIT2,
    TCP_TIME_WAIT, TCP_CLOSE, TCP_CLOSE_WAIT, TCP_LAST_ACK, TCP_LISTEN, TCP_CLOSING
};

struct ucred {
    int32_t pid;
    uint32_t uid;
    uint32_t gid;
};

/* Interface configuration: ioctl(any AF_INET socket, NETIF_SET, ...) root */
struct netif_config {
    char name[16];
    uint8_t ipv4[4], netmask[4], gateway[4], dns[4];
    uint32_t flags;             /* NETIF_* */
    uint32_t mtu;               /* 0 = keep */
};
#define NETIF_UP 1
#define NETIF_DHCP 2
#define NETIF_SET 0x8901
#define NETIF_GET 0x8902

#endif
