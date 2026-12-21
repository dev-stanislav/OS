#ifndef _NETINET_IP_ICMP_H
#define _NETINET_IP_ICMP_H

#include <stdint.h>

#define ICMP_ECHOREPLY 0
#define ICMP_UNREACH 3
#define ICMP_DEST_UNREACH ICMP_UNREACH
#define ICMP_ECHO 8
#define ICMP_TIME_EXCEEDED 11
#define ICMP_TIMXCEED ICMP_TIME_EXCEEDED

struct icmphdr {
    uint8_t type, code;
    uint16_t checksum;
    union {
        struct { uint16_t id, sequence; } echo;
        uint32_t gateway;
    } un;
};

#endif
