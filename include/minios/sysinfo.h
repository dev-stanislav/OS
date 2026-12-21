/* sysinfo(2): real kernel accounting for system utilities.
 *
 * sysinfo(what, buf, size, arg) copies as many complete records as fit and
 * returns the number of bytes that WOULD be needed for the whole answer, so a
 * caller can size its buffer with (what, NULL, 0, arg). */
#ifndef _MINIOS_SYSINFO_H
#define _MINIOS_SYSINFO_H

#include <stdint.h>

enum {
    SYSINFO_SYSTEM = 1,     /* struct si_system */
    SYSINFO_MEMORY = 2,     /* struct si_memory */
    SYSINFO_CPU = 3,        /* struct si_cpu */
    SYSINFO_PROCS = 4,      /* struct si_proc[] */
    SYSINFO_THREADS = 5,    /* struct si_thread[]; arg = pid or 0 for all */
    SYSINFO_BLOCKDEVS = 6,  /* struct si_blockdev[] */
    SYSINFO_MOUNTS = 7,     /* struct si_mount[] */
    SYSINFO_NETIFS = 8,     /* struct si_netif[] */
    SYSINFO_SOCKETS = 9,    /* struct si_socket[] */
    SYSINFO_PCI = 10,       /* struct si_pci[] */
    SYSINFO_IRQS = 11,      /* struct si_irq[] */
    SYSINFO_CMDLINE = 12,   /* char[]: kernel command line */
    SYSINFO_USB = 13        /* struct si_usb[] */
};

struct si_system {
    char os_name[32];           /* "MiniOS" */
    char version[32];           /* e.g. "0.5.0" */
    char build[48];             /* source revision and date */
    char arch[16];              /* "i686" / "x86_64" */
    char hostname[64];
    char cpu_vendor[16];
    char cpu_brand[64];
    char bootloader[32];
    uint64_t uptime_ns;
    int64_t boot_time;          /* unix seconds */
    uint32_t cpu_mhz;
    uint32_t ncpu;
    uint64_t total_ram;
    uint32_t cpu_features;
    uint32_t flags;             /* SI_FLAG_* */
};
#define SI_FLAG_SAFE_MODE 1
#define SI_FLAG_RECOVERY 2
#define SI_FLAG_LIVE 4          /* root filesystem is a RAM image */
#define SI_FLAG_DEBUG_BUILD 8

struct si_memory {
    uint64_t total;             /* usable RAM, bytes */
    uint64_t free;
    uint64_t kernel_heap;       /* bytes handed out by kmalloc/vmalloc */
    uint64_t kernel_image;
    uint64_t page_tables;
    uint64_t user;              /* private + shared user pages */
    uint64_t shared;
    uint64_t cache;             /* reclaimable block cache */
    uint64_t kernel_stacks;
    uint64_t alloc_count;       /* kmalloc calls since boot */
    uint64_t free_count;
};

struct si_cpu {
    uint64_t user_ns, system_ns, idle_ns, irq_ns;
    uint64_t context_switches;
    uint64_t interrupts;
    uint64_t syscalls;
    uint64_t page_faults;
    uint32_t runnable;
    uint32_t threads;
};

struct si_proc {
    int32_t pid, ppid, pgid, sid;
    uint32_t uid, gid;
    char name[64];
    char state;                 /* 'R','S','D','T','Z' */
    int8_t nice;
    uint16_t threads;
    uint32_t fds;
    uint64_t start_ns;          /* since boot */
    uint64_t user_ns, system_ns;
    uint64_t rss, vsize, shared;/* bytes */
    uint64_t read_bytes, write_bytes;
    uint64_t net_rx, net_tx;
    uint64_t page_faults;
};

struct si_thread {
    int32_t tid, pid;
    char name[32];
    char state;
    int8_t nice;
    uint16_t __pad;
    uint32_t switches;
    uint64_t user_ns, system_ns;
};

struct si_blockdev {
    char name[16];              /* "hda", "hda1", "vda", "ram0" */
    char model[48];
    char driver[16];
    uint64_t size;              /* bytes */
    uint32_t sector_size;
    uint32_t flags;             /* 1 = read-only, 2 = partition, 4 = removable*/
    uint8_t part_type;          /* MBR type */
    uint8_t __pad[7];
    uint64_t start;             /* partition start, bytes */
    uint64_t read_bytes, write_bytes, read_ops, write_ops, errors;
    char parent[16];
};

struct si_mount {
    char source[32];
    char target[128];
    char fstype[16];
    char label[32];
    uint32_t flags;             /* MS_* */
    uint32_t block_size;
    uint64_t blocks, blocks_free, files, files_free;
};

struct si_netif {
    char name[16];
    char driver[16];
    uint8_t mac[6];
    uint8_t up, running;        /* administrative state, link state */
    uint8_t ipv4[4], netmask[4], gateway[4], dns[4];   /* network order */
    uint32_t mtu;
    uint32_t flags;             /* 1 = loopback, 2 = configured by DHCP */
    uint64_t rx_packets, tx_packets, rx_bytes, tx_bytes;
    uint64_t rx_errors, tx_errors, rx_dropped;
};

struct si_socket {
    int32_t pid;
    uint16_t family, type;
    uint8_t laddr[4], raddr[4];
    uint16_t lport, rport;      /* host order */
    uint32_t state;             /* TCP state */
    uint32_t rx_queued, tx_queued;
};

struct si_pci {
    uint8_t bus, dev, fn, irq;
    uint16_t vendor, device;
    uint8_t class_code, subclass, prog_if, revision;
    char driver[24];            /* "" when unclaimed */
    char name[48];              /* description when known */
};

struct si_irq {
    uint32_t irq;
    uint32_t masked;
    uint64_t count;
    uint64_t spurious;
    char name[48];
};

struct si_usb {
    uint8_t bus, addr, speed, class_code;
    uint16_t vendor, product;
    char name[48];
    char driver[24];
};

#endif
