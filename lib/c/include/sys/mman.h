#ifndef _SYS_MMAN_H
#define _SYS_MMAN_H

#include <minios/process.h>
#include <sys/types.h>

#define MADV_NORMAL 0
#define MADV_DONTNEED 4

__BEGIN_DECLS
void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset);
int munmap(void *addr, size_t len);
int mprotect(void *addr, size_t len, int prot);
int msync(void *addr, size_t len, int flags);
/* Names live in one system-wide table under /Temporary/.shm. */
int shm_open(const char *name, int flags, mode_t mode);
int shm_unlink(const char *name);
__END_DECLS

#endif
