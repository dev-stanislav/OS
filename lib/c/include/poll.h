#ifndef _POLL_H
#define _POLL_H

#include <minios/fs.h>
#include <minios/process.h>
#include <sys/cdefs.h>

#define POLLRDNORM POLLIN
#define POLLWRNORM POLLOUT
#define POLLRDHUP 0             /* not reported separately by MiniOS */

typedef unsigned long nfds_t;

__BEGIN_DECLS
int poll(struct pollfd *fds, nfds_t n, int timeout_ms);
/* The mask is installed around the wait but not atomically with it. */
int ppoll(struct pollfd *fds, nfds_t n, const struct timespec *timeout,
          const sigset_t *mask);
__END_DECLS

#endif
