#pragma once
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/un.h>
#define SCM_MAX_FD 16
struct netif_config {
    char name[16];
    uint8_t ipv4[4], netmask[4], gateway[4], dns[4];
    uint32_t flags;
    uint32_t mtu;
};
#define NETIF_UP 1
#define NETIF_DHCP 2
#define NETIF_SET 0x8901
#define NETIF_GET 0x8902
