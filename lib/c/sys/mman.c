#include <sys/mman.h>
#include "libc.h"

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    if ((off & (PAGE - 1)) || off < 0 || (off >> 12) > (off_t)(SIZE_MAX >> 1)) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    return (void *)SCE(SYS_mmap, addr, len, prot, flags, fd, off >> 12);
}
int munmap(void *addr, size_t len) { return SCE(SYS_munmap, addr, len); }
int mprotect(void *addr, size_t len, int prot) { return SCE(SYS_mprotect, addr, len, prot); }
int msync(void *addr, size_t len, int flags) { return SCE(SYS_msync, addr, len, flags); }
