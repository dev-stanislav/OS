/* Disks: ioctl(2) requests of /dev/<disk>, and image files as disks. */
#ifndef _MINIOS_BLOCK_H
#define _MINIOS_BLOCK_H

#include <stdint.h>

/* Read the partition table again after changing it, and replace the
 * /dev/<partition> nodes.  Whole disks opened for writing only; EBUSY while the
 * disk or one of its partitions is mounted.  Closing a disk that was open for
 * writing does the same, but cannot report the result. */
#define BLKRESCAN 0x1201
/* Write everything that is cached and empty the cache of the drive. */
#define BLKFLUSH 0x1202

/* Loop devices: a regular file becomes the disk /dev/loop<n>, partitions
 * included.  Requests of /dev/loop-control, which only root can open. */
#define LOOP_ATTACH 0x1210      /* const struct loop_attach *; returns n */
#define LOOP_DETACH 0x1211      /* n; EBUSY while mounted, ENXIO when not attached */
#define LOOP_INFO 0x1212        /* struct loop_info *, in: number */
#define LOOP_MAX 16             /* n = 0 ... LOOP_MAX - 1 */

#define LOOP_READONLY 1
struct loop_attach {
    int32_t fd;                 /* the file; must be open for writing unless ... */
    uint32_t flags;             /* ... LOOP_READONLY is given */
};
struct loop_info {
    uint32_t number;
    uint32_t flags;
    uint64_t size;              /* bytes */
    char path[256];             /* of the file, as seen now; "" when too long */
};

#endif
