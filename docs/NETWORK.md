# Networking

IPv4 over Ethernet: drivers, protocols and sockets live in the kernel
(`kernel/net`, `kernel/drivers/net`); addresses are managed by the service
`networkd`. TLS, HTTP and name resolution are user space libraries.

## Kernel structure

| File | Contents |
| --- | --- |
| `include/kernel/net.h` | contract with drivers: `pbuf`, `netif`, checksums |
| `net/stack.h`, `net/tcp.h` | private to `kernel/net` |
| `net/core.c` | interfaces, receive queue, timers, the `net` thread |
| `net/ether.c`, `arp.c`, `ip.c`, `icmp.c` | link, address resolution, routing, fragments, errors |
| `net/inet.c` | ports, common socket options, `NETIF_GET`/`NETIF_SET` |
| `net/dgram.c`, `packet.c` | UDP, ping and raw sockets; `AF_PACKET` |
| `net/tcp.c`, `tcp_input.c`, `tcp_output.c` | TCP: system calls, segments in, segments out |
| `drivers/net/*.c` | e1000 (also 82574L "e1000e"), RTL8139, virtio-net |

**Locking.** All protocol state belongs to a `struct net` and is protected by
its mutex, held by system calls and by the `net` thread. Interrupt handlers only
queue frames (`netif_rx`, at most 1024) and report the carrier
(`netif_set_link`); the thread does the rest. Nothing sleeps while holding the
lock. Several `struct net` may exist: the tests run whole simulated networks in
one address space.

**Packets.** A `pbuf` is one contiguous frame with 128 bytes of headroom. The
driver's `transmit` always consumes it; `-ENOBUFS` when the ring is full, which
TCP and applications see as a lost packet.

**Writing a driver.** Fill in a `struct netif` (`driver`, `mac`, `open`, `stop`,
`transmit`), call `netif_register()` from the PCI probe, then pass frames without
the FCS to `netif_rx()`. `open`/`stop`/`transmit` run in thread context under the
network lock and must not block for long.

## Protocols

* ARP: 128 entries per interface, 8 packets wait per unresolved address, entries
  are confirmed again by unicast after 60 s of use. Probes from other hosts for
  our address are answered; a conflicting announcement is defended at most every
  10 s.
* IPv4: longest prefix among the interfaces, then the gateway of the first usable
  interface that has one. Fragments are sent and reassembled (16 datagrams,
  512 KiB, 30 s). Hosts do not forward. Path MTU discovery is used by TCP.
* ICMP: echo, unreachable and time exceeded, at most 100 errors per second.
* UDP: checksums, broadcast, connected sockets that receive ICMP errors.
* TCP: windows up to 1 MiB with window scaling, out of order data kept, NewReno
  recovery with limited transmit, RFC 6298 timer (200 ms to 60 s), zero window
  probes, delayed acknowledgements (40 ms), Nagle unless `TCP_NODELAY`,
  keep-alive, half-close, simultaneous open and close, `TIME_WAIT` of 60 s,
  challenge acknowledgements against forged segments (RFC 5961), secret based
  initial sequence numbers (RFC 6528).

Not implemented: IPv6, multicast membership, IP options, forwarding, SACK and
TCP timestamps, checksum or segmentation offload.

## Sockets

| `socket(...)` | Use | Needs root |
| --- | --- | --- |
| `AF_INET, SOCK_STREAM` | TCP | ports below 1024 |
| `AF_INET, SOCK_DGRAM` | UDP | ports below 1024 |
| `AF_INET, SOCK_DGRAM, IPPROTO_ICMP` | echo requests; the kernel sets identifier and checksum, only matching replies arrive | no |
| `AF_INET, SOCK_RAW, protocol` | a copy of every datagram of the protocol, with the IPv4 header; sends payload only | yes |
| `AF_PACKET, SOCK_RAW, htons(ETH_P_...)` | whole frames, also outgoing ones with `ETH_P_ALL` | yes |
| `AF_PACKET, SOCK_DGRAM, htons(ETH_P_...)` | the same without the Ethernet header | yes |

`struct sockaddr_ll.sll_ifindex` is the position of the interface in
`SYSINFO_NETIFS`, counted from 1 (`lo` is 1). Numbers are never reused, so this
simple rule stops being exact once an adapter has been removed; programs that care
use `SO_BINDTODEVICE` with the name instead.

| Level | Options |
| --- | --- |
| `SOL_SOCKET` | `SO_REUSEADDR`, `SO_BROADCAST`, `SO_SNDBUF`, `SO_RCVBUF` (4 KiB to 1 MiB), `SO_KEEPALIVE`, `SO_BINDTODEVICE`, `SO_RCVTIMEO`, `SO_SNDTIMEO`, `SO_ERROR`, `SO_TYPE` |
| `IPPROTO_IP` | `IP_TTL` |
| `IPPROTO_TCP` | `TCP_NODELAY`, `TCP_KEEPIDLE`, `TCP_KEEPINTVL`, `TCP_KEEPCNT` |

`ioctl(any AF_INET socket, NETIF_GET or NETIF_SET, struct netif_config *)` reads
and changes one interface; changing needs root. A socket bound to an interface
with `SO_BINDTODEVICE` may send broadcasts before the interface has an address,
which is what DHCP needs. `SYSINFO_NETIFS` lists interfaces with their counters,
`SYSINFO_SOCKETS` all sockets; the state of a TCP socket is a `TCP_*` constant
from `<minios/socket.h>`.

## networkd and `/Library/Preferences/network.conf`

`networkd [-c file]` runs as root. Without a configuration file every Ethernet
interface uses DHCP. The file is read again when it changes and on `SIGHUP`.

```ini
# key = value; "eth0.key" applies to one interface and wins over a plain key
dns = 9.9.9.9               # used instead of the server's

eth0.mode = static          # dhcp (default), static, off
eth0.address = 192.168.1.20/24
eth0.gateway = 192.168.1.1
eth0.mtu = 1400             # at least 576, limited by the driver

eth1.mode = off
```

| Key | Value |
| --- | --- |
| `mode` | `dhcp`, `static` or `off` |
| `address` | `a.b.c.d/bits`, or `a.b.c.d` together with `netmask` |
| `netmask` | `255.255.255.0`; ones followed by zeros |
| `gateway`, `dns` | IPv4 address |
| `mtu` | bytes |

An invalid line is reported on stderr (the system log) with its number and
ignored. An interface in static mode without an address stays off.

DHCP (RFC 2131): the offered address is probed with ARP before use and declined
when another host answers. The lease is renewed at half its time with its server,
at 7/8 with any server, and given up at its end. After 30 seconds without a
server the interface takes a probed link-local address (169.254/16, RFC 3927)
while the client keeps asking once a minute. When a cable is plugged in again the
old address is requested first. The DNS server is stored in the interface
(`netif_config.dns`), where the resolver finds it.

## Tests

```sh
make -C tests/host SUITE=net        # stack: loopback, simulated hosts and links
make -C tests/host SUITE=networkd   # DHCP state machine, configuration parser
```

The `net` suite runs the kernel sources in virtual time on simulated Ethernet
segments with delay, loss, duplication, reordering and damaged frames, both 64
and 32 bit, with address and undefined behaviour sanitizers. A test can write its
traffic with `sim_capture()` for Wireshark.

In the kernel, `ktest=net` runs the loopback tests and `ktest=nic` the tests of
real cards against QEMU's user network. They cover every card of the machine:
ARP, pings of all sizes including fragments, more frames than the rings hold, and
a DHCP exchange. With `nictcp=PORT` they also send 2 MiB through a TCP echo server
on the host:

```sh
qemu-system-i386 -kernel build/i686-debug/kernel -append "panic=exit ktest=nic nictcp=7007" \
  -netdev user,id=n0 -device e1000,netdev=n0 \
  -netdev user,id=n1 -device rtl8139,netdev=n1 \
  -netdev user,id=n2 -device virtio-net-pci,netdev=n2 \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 -display none -serial stdio
```
