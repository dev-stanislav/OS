/* <minios.h>: services without a POSIX counterpart. */
#include <minios.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include "libc.h"

ssize_t minios_sysinfo(int what, void *buf, size_t size, uintptr_t arg)
{
    return SCE(SYS_sysinfo, what, buf, size, arg);
}

void *minios_sysinfo_list(int what, size_t record, uintptr_t arg, size_t *count)
{
    *count = 0;
    size_t size = 0;
    void *buf = 0;
    /* The answer may grow between the two calls: retry with some slack. */
    for (int tries = 0; tries < 8; tries++) {
        long need = SC(SYS_sysinfo, what, buf, size, arg);
        if (is_error(need)) {
            free(buf);
            errno = (int)-need;
            return 0;
        }
        if (buf && (size_t)need <= size) {
            *count = (size_t)need / record;
            return buf;
        }
        free(buf);
        size = (size_t)need + (size_t)need / 4 + 4 * record;
        if (!(buf = calloc(1, size))) return 0;
    }
    free(buf);
    errno = EAGAIN;
    return 0;
}

pid_t minios_spawn(const struct spawn_args *args) { return SCE(SYS_spawn, args); }
int minios_shm_create(const char *name, size_t size) { return SCE(SYS_shm_create, name, size, 0); }
int minios_fs_watch(const char *path, uint32_t mask) { return SCE(SYS_fs_watch, path, mask); }
int minios_mount(const char *source, const char *target, const char *fstype, uint32_t flags,
                 const char *options)
{
    return SCE(SYS_mount, source, target, fstype, flags, options);
}
int minios_umount(const char *target, uint32_t flags) { return SCE(SYS_umount, target, flags); }

ssize_t minios_klog_read(char *buf, size_t size)
{
    long total = SCE(SYS_klog, KLOG_SIZE, 0, 0);
    if (total < 0) return -1;
    if ((size_t)total <= size) return SCE(SYS_klog, KLOG_READ, buf, size);
    /* The kernel copies the oldest part first; the caller wants the newest. */
    size_t room = (size_t)total + 4096;
    char *all = malloc(room);
    if (!all) return -1;
    ssize_t n = SCE(SYS_klog, KLOG_READ, all, room);
    if (n > 0) {
        size_t keep = (size_t)n < size ? (size_t)n : size;
        memcpy(buf, all + (size_t)n - keep, keep);
        n = (ssize_t)keep;
    }
    int saved = errno;
    free(all);
    errno = saved;
    return n;
}
int minios_klog_write(const char *line) { return SCE(SYS_klog, KLOG_WRITE, line, strlen(line)) < 0 ? -1 : 0; }
int minios_reboot(int command) { return SCE(SYS_reboot, REBOOT_MAGIC, command); }
