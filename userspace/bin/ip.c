/* ip - network interfaces, addresses and routes. */
#include <cmd.h>
#include <minios.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: ip [-s] [addr | link | route] [show] [INTERFACE]\n"
    "Show the network: addresses, interfaces or routes.\n\n"
    "  -s  with the numbers of packets and errors\n\n"
    "The settings are in /Library/Preferences/network.conf.\n";

static void print_address(const uint8_t a[4])
{
    printf("%d.%d.%d.%d", a[0], a[1], a[2], a[3]);
}

static int prefix(const uint8_t mask[4])
{
    int bits = 0;
    for (int i = 0; i < 32 && (mask[i / 8] & (0x80 >> i % 8)); i++) bits++;
    return bits;
}

static bool is_set(const uint8_t a[4])
{
    return a[0] | a[1] | a[2] | a[3];
}

int main(int argc, char **argv)
{
    static const char *const objects[] = {"address", "link", "route"};
    int c, object = 0;
    bool statistics = false, found = false;
    size_t n = 0;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "+s4", "statistics:s stats:s")) != -1) if (c == 's') statistics = true;
    if (cmd_optind < argc) {
        const char *name = argv[cmd_optind++];
        while (object < 3 && strncmp(objects[object], name, strlen(name))) object++;
        if (object == 3) cmd_usage("unknown object '%s'", name);
    }
    if (cmd_optind < argc && (!strcmp(argv[cmd_optind], "show") || !strcmp(argv[cmd_optind], "list"))) cmd_optind++;
    if (cmd_optind < argc && !strcmp(argv[cmd_optind], "dev")) cmd_optind++;
    const char *only = cmd_optind < argc ? argv[cmd_optind++] : NULL;
    if (cmd_optind < argc) cmd_usage("'%s' is not possible: this command only shows the network", argv[cmd_optind]);
    struct si_netif *nif = minios_sysinfo_list(SYSINFO_NETIFS, sizeof(*nif), 0, &n);
    if (!nif) cmd_die(1, "no information about the network");
    for (size_t i = 0; i < n; i++) {
        const struct si_netif *f = &nif[i];
        if (only && strcmp(only, f->name)) continue;
        found = true;
        if (object == 2) {
            if (!f->up || !is_set(f->ipv4)) continue;
            if (is_set(f->gateway)) {
                fputs("default via ", stdout);
                print_address(f->gateway);
                printf(" dev %s\n", f->name);
            }
            uint8_t net[4];
            for (int k = 0; k < 4; k++) net[k] = f->ipv4[k] & f->netmask[k];
            print_address(net);
            printf("/%d dev %s src ", prefix(f->netmask), f->name);
            print_address(f->ipv4);
            putchar('\n');
            continue;
        }
        printf("%zu: %s: <%s%s%s> mtu %u driver %s\n", i + 1, f->name, f->flags & 1 ? "LOOPBACK," : "", f->up ? "UP" : "DOWN",
               f->flags & 1 ? "" : f->running ? ",CABLE" : ",NO-CABLE", f->mtu, f->driver);
        if (!(f->flags & 1)) printf("    ether %02x:%02x:%02x:%02x:%02x:%02x\n", f->mac[0], f->mac[1], f->mac[2],
                                    f->mac[3], f->mac[4], f->mac[5]);
        if (object == 0 && is_set(f->ipv4)) {
            fputs("    inet ", stdout);
            print_address(f->ipv4);
            printf("/%d%s\n", prefix(f->netmask), f->flags & 2 ? " dhcp" : "");
            if (is_set(f->dns)) {
                fputs("    dns ", stdout);
                print_address(f->dns);
                putchar('\n');
            }
        }
        if (statistics)
            printf("    received %llu packets, %llu bytes, %llu errors, %llu dropped\n"
                   "    sent     %llu packets, %llu bytes, %llu errors\n",
                   (unsigned long long)f->rx_packets, (unsigned long long)f->rx_bytes, (unsigned long long)f->rx_errors,
                   (unsigned long long)f->rx_dropped, (unsigned long long)f->tx_packets, (unsigned long long)f->tx_bytes,
                   (unsigned long long)f->tx_errors);
    }
    free(nif);
    if (only && !found) cmd_errx("no interface %s", only);
    return cmd_finish();
}
