#ifndef _NETINET_IN_H
#define _NETINET_IN_H

#include <endian.h>
#include <minios/socket.h>
#include <sys/types.h>

#define INADDR_ANY 0u
#define INADDR_BROADCAST 0xffffffffu
#define INADDR_NONE 0xffffffffu
#define INADDR_LOOPBACK 0x7f000001u
#define INET_ADDRSTRLEN 16
#define IPPORT_RESERVED 1024
#define IN_LOOPBACKNET 127
#define IN_CLASSA(a) (((a) & 0x80000000u) == 0)
#define IN_CLASSB(a) (((a) & 0xc0000000u) == 0x80000000u)
#define IN_CLASSC(a) (((a) & 0xe0000000u) == 0xc0000000u)
#define IN_CLASSD(a) (((a) & 0xf0000000u) == 0xe0000000u)
#define IN_MULTICAST(a) IN_CLASSD(a)

__BEGIN_DECLS
uint16_t htons(uint16_t v) __pure2;
uint16_t ntohs(uint16_t v) __pure2;
uint32_t htonl(uint32_t v) __pure2;
uint32_t ntohl(uint32_t v) __pure2;
__END_DECLS

#endif
