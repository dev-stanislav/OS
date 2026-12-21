/* Files, directories and mounts: structures shared by kernel and userspace. */
#ifndef _MINIOS_FS_H
#define _MINIOS_FS_H

#include <stddef.h>
#include <stdint.h>
#include <minios/time.h>

/* open(2) flags */
#define O_RDONLY 0x0000
#define O_WRONLY 0x0001
#define O_RDWR 0x0002
#define O_ACCMODE 0x0003
#define O_CREAT 0x0040
#define O_EXCL 0x0080
#define O_NOCTTY 0x0100
#define O_TRUNC 0x0200
#define O_APPEND 0x0400
#define O_NONBLOCK 0x0800
#define O_SYNC 0x1000
#define O_DIRECTORY 0x10000
#define O_NOFOLLOW 0x20000
#define O_CLOEXEC 0x80000

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

/* st_mode */
#define S_IFMT 0170000
#define S_IFSOCK 0140000
#define S_IFLNK 0120000
#define S_IFREG 0100000
#define S_IFBLK 0060000
#define S_IFDIR 0040000
#define S_IFCHR 0020000
#define S_IFIFO 0010000
#define S_ISUID 04000
#define S_ISGID 02000
#define S_ISVTX 01000
#define S_IRWXU 0700
#define S_IRUSR 0400
#define S_IWUSR 0200
#define S_IXUSR 0100
#define S_IRWXG 0070
#define S_IRGRP 0040
#define S_IWGRP 0020
#define S_IXGRP 0010
#define S_IRWXO 0007
#define S_IROTH 0004
#define S_IWOTH 0002
#define S_IXOTH 0001
#define S_ISLNK(m) (((m) & S_IFMT) == S_IFLNK)
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISCHR(m) (((m) & S_IFMT) == S_IFCHR)
#define S_ISBLK(m) (((m) & S_IFMT) == S_IFBLK)
#define S_ISFIFO(m) (((m) & S_IFMT) == S_IFIFO)
#define S_ISSOCK(m) (((m) & S_IFMT) == S_IFSOCK)

struct stat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint32_t st_mode;
    uint32_t st_nlink;
    uint32_t st_uid;
    uint32_t st_gid;
    uint64_t st_rdev;
    int64_t st_size;
    int64_t st_blocks;          /* 512-byte units */
    uint32_t st_blksize;
    uint32_t __pad;
    struct timespec st_atim;
    struct timespec st_mtim;
    struct timespec st_ctim;
    struct timespec st_birthtim;
};
#define st_atime st_atim.tv_sec
#define st_mtime st_mtim.tv_sec
#define st_ctime st_ctim.tv_sec

/* getdents(2) record; records are 8-byte aligned and d_reclen long. */
struct kdirent {
    uint64_t d_ino;
    int64_t d_off;              /* opaque cookie of the NEXT entry */
    uint16_t d_reclen;
    uint8_t d_type;             /* DT_* */
    char d_name[];              /* NUL terminated */
};
#define DT_UNKNOWN 0
#define DT_FIFO 1
#define DT_CHR 2
#define DT_DIR 4
#define DT_BLK 6
#define DT_REG 8
#define DT_LNK 10
#define DT_SOCK 12
#define IFTODT(mode) (((mode) & S_IFMT) >> 12)

#define MINIOS_NAME_MAX 255
#define MINIOS_PATH_MAX 1024

struct statfs {
    char f_fstype[16];
    uint64_t f_blocks;
    uint64_t f_bfree;
    uint64_t f_bavail;
    uint64_t f_files;
    uint64_t f_ffree;
    uint32_t f_bsize;
    uint32_t f_flags;           /* MS_* */
    uint32_t f_namelen;
    uint32_t __pad;
    uint64_t f_fsid;
    char f_label[32];
};

/* mount(2) flags */
#define MS_RDONLY 0x01
#define MS_NOSUID 0x02
#define MS_NODEV 0x04
#define MS_NOEXEC 0x08
#define MS_REMOUNT 0x20
#define MS_BIND 0x1000

/* fcntl(2) */
#define F_DUPFD 0
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_SETFL 4
#define F_DUPFD_CLOEXEC 1030
#define FD_CLOEXEC 1

/* access(2) */
#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4

/* flock(2) */
#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_NB 4
#define LOCK_UN 8

/* utimens(2) special tv_nsec values and flags */
#define UTIME_NOW 0x3fffffff
#define UTIME_OMIT 0x3ffffffe
#define AT_SYMLINK_NOFOLLOW 0x100

/* fs_watch(2): directory (or file) change notification.  The descriptor
 * becomes readable when something changed; read() returns whole records. */
#define FSW_CREATE 0x01
#define FSW_DELETE 0x02
#define FSW_MODIFY 0x04
#define FSW_ATTRIB 0x08
#define FSW_RENAME 0x10
#define FSW_OVERFLOW 0x8000
struct fs_event {
    uint32_t mask;              /* FSW_* */
    uint32_t name_len;
    char name[256];             /* entry affected, "" for the object itself */
};

struct iovec {
    void *iov_base;
    size_t iov_len;
};

/* poll(2) */
struct pollfd {
    int fd;
    short events;
    short revents;
};
#define POLLIN 0x001
#define POLLPRI 0x002
#define POLLOUT 0x004
#define POLLERR 0x008
#define POLLHUP 0x010
#define POLLNVAL 0x020

#endif
