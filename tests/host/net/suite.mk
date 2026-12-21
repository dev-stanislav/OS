KERNEL_SUITES += net
net_SRC := kernel/net/core.c kernel/net/ether.c kernel/net/arp.c kernel/net/ip.c \
  kernel/net/icmp.c kernel/net/inet.c kernel/net/dgram.c kernel/net/packet.c \
  kernel/net/tcp.c kernel/net/tcp_input.c kernel/net/tcp_output.c kernel/net/net_test.c \
  tests/host/net/sim.c tests/host/net/ip_sim_test.c tests/host/net/tcp_sim_test.c
net_M32 := 1

HOST_SUITES += networkd
networkd_SRC := services/networkd/dhcp.c services/networkd/config.c \
  tests/host/net/networkd/networkd_test.c
