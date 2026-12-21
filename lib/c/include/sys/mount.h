#ifndef _SYS_MOUNT_H
#define _SYS_MOUNT_H

#include <minios/fs.h>
#include <sys/types.h>

__BEGIN_DECLS
int mount(const char *source, const char *target, const char *fstype,
          unsigned long flags, const void *options);
int umount(const char *target);
int umount2(const char *target, int flags);
int statfs(const char *path, struct statfs *buf);
int fstatfs(int fd, struct statfs *buf);
__END_DECLS

#endif
