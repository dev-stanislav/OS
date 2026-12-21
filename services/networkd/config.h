/* /Library/Preferences/network.conf, see docs/NETWORK.md. */
#ifndef NETWORKD_CONFIG_H
#define NETWORKD_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum net_mode { MODE_DHCP, MODE_STATIC, MODE_OFF };
struct net_settings {
    enum net_mode mode;
    uint32_t address, netmask, gateway, dns;    /* network byte order, 0 = unset */
    uint32_t mtu;                               /* 0 = the device's */
};
/* Settings of one interface: "name.key" lines override plain "key" lines.
 * Problems are described in error (first one); the affected line is ignored,
 * and an incomplete static configuration becomes MODE_OFF. */
void config_lookup(const char *text, size_t n, const char *interface, struct net_settings *out,
                   char *error, size_t error_size);
bool config_address(const char *s, uint32_t *address);

#endif
