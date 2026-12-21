/* Native replacement for <minios.h>: lets MiniOS userspace code (window
 * server, MiniKit, applications, services) run on the Linux build machine for
 * fast testing.  Implemented by tests/host/platform/platform.c.
 *
 * Environment:
 *   MINIOS_ROOT    directory that plays the root of the MiniOS filesystem;
 *                  base::rootPath() prefixes system paths with it
 *   LUMA_DISPLAY   socket path of the window server instead of LUMA_SOCKET */
#ifndef _MINIOS_H
#define _MINIOS_H

#include <minios/fs.h>
#include <minios/process.h>
#include <minios/sysinfo.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define REBOOT_RESTART 1
#define REBOOT_POWEROFF 2
#define REBOOT_HALT 3

#ifdef __cplusplus
extern "C" {
#endif
ssize_t minios_sysinfo(int what, void *buf, size_t size, uintptr_t arg);
void *minios_sysinfo_list(int what, size_t record, uintptr_t arg, size_t *count);
pid_t minios_spawn(const struct spawn_args *args);
int minios_shm_create(const char *name, size_t size);
int minios_fs_watch(const char *path, uint32_t mask);
int minios_mount(const char *source, const char *target, const char *fstype,
                 uint32_t flags, const char *options);
int minios_umount(const char *target, uint32_t flags);
ssize_t minios_klog_read(char *buf, size_t size);
int minios_klog_write(const char *line);
int minios_reboot(int command);
#ifdef __cplusplus
}
#endif
#endif
