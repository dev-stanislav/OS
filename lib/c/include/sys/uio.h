#ifndef _SYS_UIO_H
#define _SYS_UIO_H

#include <minios/fs.h>
#include <sys/types.h>

__BEGIN_DECLS
ssize_t readv(int fd, const struct iovec *iov, int count);
ssize_t writev(int fd, const struct iovec *iov, int count);
__END_DECLS

#endif
