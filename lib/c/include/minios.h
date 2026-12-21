/* MiniOS-specific system interfaces, on top of the POSIX-style headers.
 * All return -1 and set errno on failure unless noted. */
#ifndef _MINIOS_H
#define _MINIOS_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <minios/fs.h>
#include <minios/process.h>
#include <minios/sysinfo.h>

#ifdef __cplusplus
extern "C" {
#endif

/* System accounting: returns the bytes needed for the full answer. */
ssize_t minios_sysinfo(int what, void *buf, size_t size, uintptr_t arg);
/* Same, but allocates: *count records of `record` bytes, free() them. */
void *minios_sysinfo_list(int what, size_t record, uintptr_t arg, size_t *count);

/* Start a program without fork(); see <minios/process.h>. */
pid_t minios_spawn(const struct spawn_args *args);

/* Anonymous shared memory descriptor: size it, mmap it, pass it to other
 * processes over AF_UNIX sockets. `name` is only for diagnostics. */
int minios_shm_create(const char *name, size_t size);

/* Watch a file or directory; read struct fs_event records. */
int minios_fs_watch(const char *path, uint32_t mask);

int minios_mount(const char *source, const char *target, const char *fstype,
                 uint32_t flags, const char *options);
int minios_umount(const char *target, uint32_t flags);

/* Kernel log: copies the newest `size` bytes, returns the length. */
ssize_t minios_klog_read(char *buf, size_t size);
int minios_klog_write(const char *line);

/* REBOOT_RESTART, REBOOT_POWEROFF or REBOOT_HALT; root only.  Ask init
 * (SIGTERM/SIGINT/SIGUSR2 to pid 1) for an orderly shutdown instead. */
int minios_reboot(int command);

#ifdef __cplusplus
}
#endif
#endif
