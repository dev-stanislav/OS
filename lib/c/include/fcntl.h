#ifndef _FCNTL_H
#define _FCNTL_H

#include <minios/fs.h>
#include <sys/types.h>

#define O_NDELAY O_NONBLOCK
#define O_DSYNC O_SYNC
#define O_LARGEFILE 0           /* off_t always has 64 bits */

/* There are no *at() system calls: these exist for utimensat(). */
#define AT_FDCWD (-100)

__BEGIN_DECLS
int open(const char *path, int flags, ...);
int creat(const char *path, mode_t mode);
int fcntl(int fd, int cmd, ...);
int posix_fallocate(int fd, off_t offset, off_t len);
__END_DECLS

#endif
