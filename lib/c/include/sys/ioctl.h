#ifndef _SYS_IOCTL_H
#define _SYS_IOCTL_H

#include <minios/tty.h>
#include <sys/cdefs.h>

__BEGIN_DECLS
int ioctl(int fd, unsigned long request, ...);
__END_DECLS

#endif
