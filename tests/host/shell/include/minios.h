/* Stand-in for lib/c/include/minios.h on the build machine.  <minios/fs.h>
 * and friends would collide with the system headers of the host, so only the
 * few names the programs use are repeated here; fake.c implements them. */
#ifndef FAKE_MINIOS_H
#define FAKE_MINIOS_H

#include <minios/sysinfo.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

ssize_t minios_sysinfo(int what, void *buf, size_t size, uintptr_t arg);
void *minios_sysinfo_list(int what, size_t record, uintptr_t arg, size_t *count);
int minios_mount(const char *source, const char *target, const char *fstype, uint32_t flags,
                 const char *options);
int minios_umount(const char *target, uint32_t flags);
ssize_t minios_klog_read(char *buf, size_t size);
int minios_klog_write(const char *line);
int minios_reboot(int command);

#define REBOOT_RESTART 1
#define REBOOT_POWEROFF 2
#define REBOOT_HALT 3

#undef MS_RDONLY
#undef MS_NOSUID
#undef MS_NODEV
#undef MS_NOEXEC
#undef MS_REMOUNT
#undef MS_BIND
#define MS_RDONLY 0x01
#define MS_NOSUID 0x02
#define MS_NODEV 0x04
#define MS_NOEXEC 0x08
#define MS_REMOUNT 0x20
#define MS_BIND 0x1000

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

#endif
