/* File system calls, driven like the dispatcher does. */
#include "shim_vfs.h"
#include "../../../kernel/fs/internal.h"

#include <kernel/string.h>
#include <minios/sysinfo.h>

static char *const BAD = (char *)8;     /* faults in the user copies */

static int enter(void)
{
    int err = vfs_mkdir("/s", 0777);
    return err == -EEXIST ? 0 : err;
}
static u32 fds(void) { return files_count(current_proc->files); }

KTEST(sys_read_write)
{
    static char big[200000], back[200000];
    char small[32] = {0};
    int64_t pos;
    KEXPECT_EQ(enter(), 0);
    u32 before = fds();
    int fd = (int)SYS(open, "/s/f", O_RDWR | O_CREAT | O_TRUNC, 0644);
    KEXPECT_EQ(fd, 0);
    for (unsigned i = 0; i < sizeof(big); i++) big[i] = (char)(i * 31 >> 3);
    KEXPECT_EQ(SYS(write, fd, "hello world", 11), 11);
    KEXPECT_EQ(SYS(lseek, fd, 6, 0, SEEK_SET, &pos), 0);
    KEXPECT_EQ(pos, 6);
    KEXPECT_EQ(SYS(read, fd, small, 32), 5);
    KEXPECT(!memcmp(small, "world", 5));
    KEXPECT_EQ(SYS(read, fd, small, 32), 0);
    KEXPECT_EQ(SYS(lseek, fd, (u32)-4, (u32)-1, SEEK_END, &pos), 0);
    KEXPECT_EQ(pos, 7);
    KEXPECT_EQ(SYS(lseek, fd, (u32)-4, (u32)-1, SEEK_SET, &pos), -EINVAL);
    KEXPECT_EQ(SYS(lseek, fd, 0, 0, 9, &pos), -EINVAL);
    KEXPECT_EQ(SYS(lseek, fd, (u32)-1, 0x7fffffff, SEEK_CUR, &pos), -EOVERFLOW);
    /* More than one kernel buffer, at an offset beyond 4 GiB. */
    KEXPECT_EQ(SYS(pwrite, fd, big, sizeof(big), 5, 1), (long)sizeof(big));
    KEXPECT_EQ(SYS(pread, fd, back, sizeof(back), 5, 1), (long)sizeof(big));
    KEXPECT(!memcmp(big, back, sizeof(big)));
    KEXPECT_EQ(SYS(pread, fd, back, 1, 0, 0x80000000u), -EINVAL);
    /* Errors, and partial success before a fault. */
    KEXPECT_EQ(SYS(read, fd, BAD, 10), -EFAULT);
    KEXPECT_EQ(SYS(write, fd, BAD, 10), -EFAULT);
    KEXPECT_EQ(SYS(read, fd, BAD, 0), 0);
    KEXPECT_EQ(SYS(read, 99, small, 1), -EBADF);
    KEXPECT_EQ(SYS(read, -1, small, 1), -EBADF);
    int ro = (int)SYS(open, "/s/f", O_RDONLY);
    KEXPECT_EQ(SYS(write, ro, "x", 1), -EBADF);
    KEXPECT_EQ(SYS(ftruncate, ro, 0, 0), -EINVAL);
    KEXPECT_EQ(SYS(open, "/s", O_RDONLY), 2);
    KEXPECT_EQ(SYS(read, 2, small, 1), -EISDIR);
    KEXPECT_EQ(SYS(open, BAD, O_RDONLY), -EFAULT);
    /* Vectors. */
    struct iovec iov[3] = {{"abc", 3}, {NULL, 0}, {"defgh", 5}};
    KEXPECT_EQ(SYS(ftruncate, fd, 0, 0), 0);
    KEXPECT_EQ(SYS(lseek, fd, 0, 0, SEEK_SET, NULL), 0);
    KEXPECT_EQ(SYS(writev, fd, iov, 3), 8);
    char a[2], b[10];
    struct iovec in[2] = {{a, 2}, {b, 10}};
    KEXPECT_EQ(SYS(readv, ro, in, 2), 8);
    KEXPECT(!memcmp(a, "ab", 2) && !memcmp(b, "cdefgh", 6));
    KEXPECT_EQ(SYS(readv, ro, in, IOV_LIMIT + 1), -EINVAL);
    in[0].iov_len = in[1].iov_len = (size_t)INTPTR_MAX;
    KEXPECT_EQ(SYS(readv, ro, in, 2), -EINVAL);
    KEXPECT_EQ(SYS(readv, ro, BAD, 1), -EFAULT);
    for (int i = 0; i < 3; i++) KEXPECT_EQ(SYS(close, i), 0);
    KEXPECT_EQ(SYS(close, 0), -EBADF);
    KEXPECT_EQ(fds(), before);
}

KTEST(sys_descriptors)
{
    KEXPECT_EQ(enter(), 0);
    int fd = (int)SYS(open, "/s/f", O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    KEXPECT_EQ(SYS(fcntl, fd, F_GETFD), FD_CLOEXEC);
    KEXPECT_EQ(SYS(fcntl, fd, F_GETFL), O_RDWR);
    KEXPECT_EQ(SYS(fcntl, fd, F_SETFL, O_NONBLOCK | O_APPEND | O_WRONLY), 0);
    KEXPECT_EQ(SYS(fcntl, fd, F_GETFL), O_RDWR | O_NONBLOCK | O_APPEND);
    KEXPECT_EQ(SYS(fcntl, fd, 77), -EINVAL);
    KEXPECT_EQ(SYS(dup, fd), 1);
    KEXPECT_EQ(SYS(fcntl, 1, F_GETFD), 0);
    KEXPECT_EQ(SYS(fcntl, fd, F_DUPFD, 100), 100);      /* the table grows */
    KEXPECT_EQ(SYS(fcntl, fd, F_DUPFD, 100), 101);
    KEXPECT_EQ(SYS(fcntl, fd, F_DUPFD_CLOEXEC, FILES_MAX - 1), FILES_MAX - 1);
    KEXPECT_EQ(SYS(fcntl, fd, F_DUPFD, FILES_MAX - 1), -EMFILE);
    KEXPECT_EQ(SYS(fcntl, fd, F_DUPFD, FILES_MAX), -EINVAL);
    KEXPECT_EQ(SYS(fcntl, fd, F_DUPFD, -1), -EINVAL);
    KEXPECT_EQ(SYS(dup3, fd, fd, 0), -EINVAL);
    KEXPECT_EQ(SYS(dup3, fd, FILES_MAX, 0), -EBADF);
    KEXPECT_EQ(SYS(dup3, fd, 101, O_CLOEXEC), 101);
    KEXPECT_EQ(files_count(current_proc->files), 5);
    /* Duplicates share the position; a clone shares the files. */
    KEXPECT_EQ(SYS(write, fd, "12345", 5), 5);
    int64_t pos;
    KEXPECT_EQ(SYS(lseek, 1, 0, 0, SEEK_CUR, &pos), 0);
    KEXPECT_EQ(pos, 5);
    struct files *copy = files_clone(current_proc->files);
    KEXPECT_EQ(current_proc->files->slots[0]->refcount, 10);
    files_put(copy);
    files_close_on_exec(current_proc->files);           /* 0, 101 and the last */
    KEXPECT_EQ(files_count(current_proc->files), 2);
    KEXPECT_EQ(SYS(close, 1), 0);
    KEXPECT_EQ(SYS(close, 100), 0);
    KEXPECT_EQ(SYS(ioctl, 0, 1, 0), -EBADF);
}

KTEST(sys_attributes)
{
    struct stat st, st2;
    char buf[64];
    KEXPECT_EQ(enter(), 0);
    int fd = (int)SYS(open, "/s/attr", O_RDWR | O_CREAT, 0600);
    KEXPECT_EQ(SYS(symlink, "attr", "/s/sl"), 0);
    KEXPECT_EQ(SYS(fstat, fd, &st), 0);
    KEXPECT_EQ(SYS(stat, "/s/sl", &st2), 0);
    KEXPECT(st.st_ino == st2.st_ino && st.st_dev == st2.st_dev);
    KEXPECT_EQ(SYS(lstat, "/s/sl", &st2), 0);
    KEXPECT(S_ISLNK(st2.st_mode));
    KEXPECT_EQ(SYS(readlink, "/s/sl", buf, 2), 2);
    KEXPECT(!memcmp(buf, "at", 2));
    KEXPECT_EQ(SYS(readlink, "/s/attr", buf, 64), -EINVAL);
    KEXPECT_EQ(SYS(readlink, "/s/sl", buf, 0), -EINVAL);
    KEXPECT_EQ(SYS(fchmod, fd, 0640), 0);
    KEXPECT_EQ(SYS(chmod, "/s/sl", 04711), 0);
    KEXPECT_EQ(SYS(lchown, "/s/sl", 3, 4), 0);
    KEXPECT_EQ(SYS(fchown, fd, 5, -1), 0);
    KEXPECT_EQ(SYS(stat, "/s/attr", &st), 0);
    KEXPECT(st.st_mode == (S_IFREG | 0711) && st.st_uid == 5 && st.st_gid == 0);
    struct timespec ts[2] = {{1000, 5}, {0, UTIME_OMIT}};
    s64 mtime = st.st_mtime;
    KEXPECT_EQ(SYS(utimens, "/s/attr", ts, 0), 0);
    KEXPECT_EQ(SYS(stat, "/s/attr", &st), 0);
    KEXPECT(st.st_atim.tv_sec == 1000 && st.st_atim.tv_nsec == 5 && st.st_mtime == mtime);
    ts[1] = (struct timespec){-5, 1};                   /* before 1970 */
    KEXPECT_EQ(SYS(utimens, "/s/attr", ts, 0), 0);
    KEXPECT_EQ(SYS(stat, "/s/attr", &st), 0);
    KEXPECT(st.st_mtim.tv_sec == -5 && st.st_mtim.tv_nsec == 1);
    ts[1].tv_nsec = 1000000000;
    KEXPECT_EQ(SYS(utimens, "/s/attr", ts, 0), -EINVAL);
    ts[1] = (struct timespec){INT64_MAX, 0};
    KEXPECT_EQ(SYS(utimens, "/s/attr", ts, 0), -EINVAL);
    KEXPECT_EQ(SYS(utimens, "/s/attr", NULL, 0), 0);
    KEXPECT_EQ(SYS(truncate, "/s/attr", 77, 0), 0);
    KEXPECT_EQ(SYS(truncate, "/s", 0, 0), -EISDIR);
    KEXPECT_EQ(SYS(truncate, "/s/attr", 0, 0x80000000u), -EINVAL);
    KEXPECT_EQ(SYS(fstat, fd, &st), 0);
    KEXPECT_EQ(st.st_size, 77);
    KEXPECT_EQ(SYS(fstat, fd, BAD), -EFAULT);
    /* access() judges the real user, everything else the effective one. */
    struct cred saved = current_proc->cred;
    current_proc->cred = (struct cred){.uid = 5, .gid = 9, .euid = 0, .egid = 0};
    KEXPECT_EQ(SYS(access, "/s/attr", R_OK | X_OK), 0);
    current_proc->cred.uid = 6;
    KEXPECT_EQ(SYS(access, "/s/attr", R_OK), -EACCES);
    KEXPECT_EQ(SYS(access, "/s/attr", F_OK), 0);
    KEXPECT_EQ(SYS(access, "/s/none", F_OK), -ENOENT);
    KEXPECT_EQ(SYS(access, "/s/attr", 8), -EINVAL);
    current_proc->cred.euid = 6;                        /* utimens by a stranger */
    KEXPECT_EQ(SYS(utimens, "/s/attr", NULL, 0), -EACCES);
    ts[1] = ts[0];
    KEXPECT_EQ(SYS(utimens, "/s/attr", ts, 0), -EPERM);
    KEXPECT_EQ(SYS(mount, "x", "/s", "tmpfs", 0, NULL), -EPERM);
    KEXPECT_EQ(SYS(umount, "/dev", 0), -EPERM);
    current_proc->cred = saved;
    KEXPECT_EQ(SYS(close, fd), 0);
    KEXPECT_EQ(SYS(unlink, "/s/sl"), 0);
    KEXPECT_EQ(SYS(unlink, "/s/attr"), 0);
}

KTEST(sys_directories)
{
    static char buf[4096];
    char cwd[64], name[24];
    KEXPECT_EQ(enter(), 0);
    KEXPECT_EQ(SYS(mkdir, "/s/dir", 0755), 0);
    KEXPECT_EQ(SYS(chdir, "/s/dir"), 0);
    KEXPECT_EQ(SYS(getcwd, cwd, sizeof(cwd)), 7);
    KEXPECT(!strcmp(cwd, "/s/dir"));
    KEXPECT_EQ(SYS(getcwd, cwd, 6), -ERANGE);
    KEXPECT_EQ(SYS(chdir, "none"), -ENOENT);
    for (int i = 0; i < 100; i++) {
        snprintf(name, sizeof(name), "entry-%03d", i);
        int fd = (int)SYS(open, name, O_WRONLY | O_CREAT, 0644);
        KEXPECT_EQ(fd, 0);
        KEXPECT_EQ(SYS(close, fd), 0);
    }
    int fd = (int)SYS(open, ".", O_RDONLY | O_DIRECTORY);
    unsigned count = 0;
    s64 after50 = 0;
    long n;
    while ((n = SYS(getdents, fd, buf, 300)) > 0) {
        for (long at = 0; at < n;) {
            struct kdirent *d = (struct kdirent *)(buf + at);
            KEXPECT_EQ(d->d_reclen % 8, 0);
            if (count >= 2) {
                snprintf(name, sizeof(name), "entry-%03u", count - 2);
                KEXPECT(!strcmp(d->d_name, name) && d->d_type == DT_REG);
            }
            if (++count == 52) after50 = d->d_off;
            at += d->d_reclen;
        }
    }
    KEXPECT_EQ(n, 0);
    KEXPECT_EQ(count, 102);
    KEXPECT_EQ(SYS(lseek, fd, (u32)after50, 0, SEEK_SET, NULL), 0);
    KEXPECT(SYS(getdents, fd, buf, sizeof(buf)) > 0);
    KEXPECT(!strcmp(((struct kdirent *)buf)->d_name, "entry-050"));
    KEXPECT_EQ(SYS(getdents, fd, buf, 20), 0);          /* at the end */
    KEXPECT_EQ(SYS(lseek, fd, 0, 0, SEEK_SET, NULL), 0);
    KEXPECT_EQ(SYS(getdents, fd, buf, 20), -EINVAL);    /* no entry fits */
    KEXPECT_EQ(SYS(getdents, fd, BAD, 100), -EFAULT);
    KEXPECT_EQ(SYS(fchdir, fd), 0);
    KEXPECT_EQ(SYS(close, fd), 0);
    for (int i = 0; i < 100; i++) {
        snprintf(name, sizeof(name), "entry-%03d", i);
        KEXPECT_EQ(SYS(unlink, name), 0);
    }
    KEXPECT_EQ(SYS(rmdir, "/s/dir"), 0);
    KEXPECT_EQ(SYS(getcwd, cwd, sizeof(cwd)), -ENOENT);
    KEXPECT_EQ(SYS(chdir, "/"), 0);
    KEXPECT_EQ(SYS(getcwd, cwd, sizeof(cwd)), 2);
}

KTEST(sys_mounts)
{
    struct si_mount info[8];
    struct statfs fs;
    KEXPECT_EQ(enter(), 0);
    KEXPECT_EQ(SYS(mkdir, "/s/mnt", 0755), 0);
    KEXPECT_EQ(SYS(mount, "scratch", "/s/mnt", "tmpfs", MS_NOSUID, "size=1m"), 0);
    KEXPECT_EQ(host_sysinfo(SYSINFO_MOUNTS, NULL, 0), 3 * sizeof(info[0]));
    KEXPECT_EQ(host_sysinfo(SYSINFO_MOUNTS, info, sizeof(info)), 3 * sizeof(info[0]));
    KEXPECT(!strcmp(info[0].target, "/") && !strcmp(info[1].fstype, "devfs"));
    KEXPECT(!strcmp(info[2].source, "scratch") && !strcmp(info[2].target, "/s/mnt"));
    KEXPECT(info[2].blocks == 256 && info[2].flags == MS_NOSUID);
    KEXPECT_EQ(SYS(statfs, "/s/mnt", &fs), 0);
    KEXPECT(fs.f_bsize == 4096 && fs.f_bfree == 256 && fs.f_flags == MS_NOSUID);
    KEXPECT_EQ(SYS(sync), 0);
    KEXPECT_EQ(SYS(umount, "/s/mnt", 0), 0);
    KEXPECT_EQ(SYS(umount, "/s/mnt", 0), -EINVAL);
    KEXPECT_EQ(SYS(mount, NULL, BAD, "tmpfs", 0, NULL), -EFAULT);
    KEXPECT_EQ(SYS(rmdir, "/s/mnt"), 0);
}

/* The kernel probes volumes for the right root and lets go of the others. */
KTEST(sys_change_root)
{
    KEXPECT_EQ(vfs_umount("/", 0), -EBUSY);             /* /dev is mounted */
    KEXPECT_EQ(vfs_umount("/dev", 0), 0);
    int fd = (int)SYS(open, "/busy", O_RDWR | O_CREAT, 0600);
    KEXPECT_EQ(vfs_umount("/", 0), -EBUSY);
    KEXPECT_EQ(SYS(close, fd), 0);
    KEXPECT(vfs_root.dentry && current_proc->cwd.dentry);
    struct process other;
    host_process(&other, 5, 5, 5, NULL);
    KEXPECT_EQ(vfs_umount("/", 0), -EBUSY);             /* its working directory */
    host_process_end(&other);
    KEXPECT_EQ(vfs_umount("/", 0), 0);
    KEXPECT(!vfs_root.dentry && !current_proc->cwd.dentry && !vfs_mount_next(NULL));
    KEXPECT_EQ(vfs_mkdir("/x", 0755), -ENOENT);
    KEXPECT_EQ(vfs_mkdir("x", 0755), -ENOENT);
    KEXPECT_EQ(vfs_mount_root("sdz1", "none", 0, NULL), -ENODEV);
    KEXPECT_EQ(vfs_mount_root("root", "tmpfs", 0, "size=64m"), 0);
    KEXPECT_EQ(vfs_mount_root("root", "tmpfs", 0, NULL), -EBUSY);
    KEXPECT_EQ(vfs_mkdir("/dev", 0755), 0);
    KEXPECT_EQ(vfs_mount("dev", "/dev", "devfs", 0, NULL), 0);
}

/* --- flock, devices --- */
static int lock_result;
static void lock_wait(void *arg)
{
    int fd = (int)SYS(open, "/s/lock", O_RDWR);
    lock_result = (int)SYS(flock, fd, LOCK_EX);
    SYS(close, fd);
}
KTEST(sys_flock)
{
    KEXPECT_EQ(enter(), 0);
    int a = (int)SYS(open, "/s/lock", O_RDWR | O_CREAT, 0600);
    int b = (int)SYS(open, "/s/lock", O_RDONLY);
    int c = (int)SYS(dup, a);
    KEXPECT_EQ(SYS(flock, a, LOCK_SH), 0);
    KEXPECT_EQ(SYS(flock, b, LOCK_SH | LOCK_NB), 0);
    KEXPECT_EQ(SYS(flock, b, LOCK_EX | LOCK_NB), -EWOULDBLOCK);
    KEXPECT_EQ(SYS(flock, b, LOCK_UN), 0);
    KEXPECT_EQ(SYS(flock, a, LOCK_EX), 0);
    KEXPECT_EQ(SYS(flock, b, LOCK_SH | LOCK_NB), -EWOULDBLOCK);
    KEXPECT_EQ(SYS(flock, b, 0), -EINVAL);
    KEXPECT_EQ(SYS(close, a), 0);                       /* the copy still holds it */
    KEXPECT_EQ(SYS(flock, b, LOCK_SH | LOCK_NB), -EWOULDBLOCK);
    lock_result = 1;
    kthread_create("lock", lock_wait, NULL);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(lock_result, 1);
    KEXPECT_EQ(SYS(close, c), 0);                       /* released with the file */
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(lock_result, 0);
    lock_result = 1;
    KEXPECT_EQ(SYS(flock, b, LOCK_EX), 0);
    struct thread *t = kthread_create("lock", lock_wait, NULL);
    host_run_for(NSEC_PER_MSEC);
    signal_send_thread(t, SIGUSR1);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(lock_result, -EINTR);
    KEXPECT_EQ(SYS(close, b), 0);
    KEXPECT_EQ(SYS(unlink, "/s/lock"), 0);
}
KTEST(sys_devices)
{
    static char a[70000], b[70000];
    struct stat st;
    KEXPECT_EQ(enter(), 0);
    int fd = (int)SYS(open, "/dev/null", O_RDWR);
    KEXPECT_EQ(SYS(write, fd, a, sizeof(a)), sizeof(a));
    KEXPECT_EQ(SYS(read, fd, a, 10), 0);
    KEXPECT_EQ(SYS(close, fd), 0);
    fd = (int)SYS(open, "/dev/zero", O_RDWR);
    memset(a, 1, sizeof(a));
    KEXPECT_EQ(SYS(read, fd, a, sizeof(a)), sizeof(a));
    KEXPECT(!memcmp(a, b, sizeof(a)));
    KEXPECT_EQ(SYS(close, fd), 0);
    fd = (int)SYS(open, "/dev/full", O_RDWR);
    KEXPECT_EQ(SYS(write, fd, a, 1), -ENOSPC);
    KEXPECT_EQ(SYS(close, fd), 0);
    fd = (int)SYS(open, "/dev/urandom", O_RDONLY);
    KEXPECT_EQ(SYS(read, fd, a, sizeof(a)), sizeof(a));
    KEXPECT_EQ(SYS(read, fd, b, sizeof(b)), sizeof(b));
    KEXPECT(memcmp(a, b, sizeof(a)));
    KEXPECT_EQ(SYS(close, fd), 0);
    /* A device node on another file system reaches the same driver... */
    KEXPECT_EQ(SYS(stat, "/dev/zero", &st), 0);
    KEXPECT(S_ISCHR(st.st_mode));
    KEXPECT_EQ(SYS(mknod, "/s/z", S_IFCHR | 0666, (u32)st.st_rdev, (u32)(st.st_rdev >> 32)), 0);
    fd = (int)SYS(open, "/s/z", O_RDONLY);
    KEXPECT_EQ(fd, 0);
    KEXPECT_EQ(SYS(read, fd, a, 100), 100);
    KEXPECT(!a[0] && !a[99]);
    KEXPECT_EQ(SYS(close, fd), 0);
    KEXPECT_EQ(SYS(unlink, "/s/z"), 0);
    KEXPECT_EQ(SYS(unlink, "/dev/null"), -EPERM);
    KEXPECT_EQ(SYS(open, "/dev/new", O_RDWR | O_CREAT, 0600), -EPERM);
}

/* --- fs_watch ------------------------------------------------------------------- */
static struct fs_event events[8];
static int next_events(int fd)
{
    memset(events, 0, sizeof(events));
    long n = SYS(read, fd, events, sizeof(events));
    return n < 0 ? (int)n : (int)(n / (long)sizeof(events[0]));
}
static bool is_event(int i, u32 mask, const char *name)
{
    return events[i].mask == mask && events[i].name_len == strlen(name) &&
           !strcmp(events[i].name, name);
}
static void touch_later(void *arg)
{
    msleep(20);
    vfs_mkdir("/s/w/late", 0755);
}
KTEST(sys_fs_watch)
{
    char name[16];
    KEXPECT_EQ(enter(), 0);
    KEXPECT_EQ(SYS(mkdir, "/s/w", 0755), 0);
    int w = (int)SYS(fs_watch, "/s/w", O_NONBLOCK);
    KEXPECT(w >= 0);
    KEXPECT_EQ(next_events(w), -EAGAIN);
    int fd = (int)SYS(open, "/s/w/f", O_RDWR | O_CREAT, 0644);
    KEXPECT_EQ(SYS(write, fd, "x", 1), 1);
    KEXPECT_EQ(SYS(write, fd, "y", 1), 1);              /* merged with the first */
    KEXPECT_EQ(SYS(chmod, "/s/w/f", 0600), 0);
    KEXPECT_EQ(SYS(rename, "/s/w/f", "/s/w/g"), 0);
    KEXPECT_EQ(SYS(unlink, "/s/w/g"), 0);
    KEXPECT_EQ(next_events(w), 6);
    KEXPECT(is_event(0, FSW_CREATE, "f"));
    KEXPECT(is_event(1, FSW_MODIFY, "f"));
    KEXPECT(is_event(2, FSW_ATTRIB, "f"));
    KEXPECT(is_event(3, FSW_RENAME | FSW_DELETE, "f"));
    KEXPECT(is_event(4, FSW_RENAME | FSW_CREATE, "g"));
    KEXPECT(is_event(5, FSW_DELETE, "g"));
    KEXPECT_EQ(SYS(read, w, events, sizeof(events[0]) - 1), -EINVAL);
    KEXPECT_EQ(SYS(close, fd), 0);
    /* Overflow is reported once, after what was kept. */
    for (int i = 0; i < 300; i++) {
        snprintf(name, sizeof(name), "/s/w/%d", i);
        KEXPECT_EQ(vfs_mkdir(name, 0755), 0);
    }
    int total = 0, n;
    while ((n = next_events(w)) > 0) total += n;
    KEXPECT_EQ(total, 257);
    KEXPECT_EQ(n, -EAGAIN);
    for (int i = 0; i < 300; i++) {
        snprintf(name, sizeof(name), "/s/w/%d", i);
        KEXPECT_EQ(vfs_rmdir(name), 0);
    }
    while (next_events(w) > 0) {}
    /* poll() wakes up for it. */
    struct pollfd p = {w, POLLIN, 0};
    struct timespec ts = {1, 0};
    kthread_create("touch", touch_later, NULL);
    KEXPECT_EQ(SYS(poll, &p, 1, &ts), 1);
    KEXPECT_EQ(p.revents, POLLIN);
    KEXPECT_EQ(next_events(w), 1);
    KEXPECT(is_event(0, FSW_CREATE, "late"));
    KEXPECT_EQ(vfs_rmdir("/s/w/late"), 0);
    KEXPECT_EQ(vfs_rmdir("/s/w"), 0);
    KEXPECT_EQ(next_events(w), 2);
    KEXPECT(is_event(1, FSW_DELETE, ""));
    KEXPECT_EQ(SYS(close, w), 0);
    /* A watch does not keep a volume from being unmounted. */
    KEXPECT_EQ(vfs_mkdir("/s/vol", 0755), 0);
    KEXPECT_EQ(vfs_mount("v", "/s/vol", "tmpfs", 0, NULL), 0);
    KEXPECT_EQ(vfs_mkdir("/s/vol/d", 0755), 0);
    w = (int)SYS(fs_watch, "/s/vol/d", O_NONBLOCK);
    KEXPECT_EQ(vfs_umount("/s/vol", 0), 0);
    KEXPECT_EQ(next_events(w), 1);
    KEXPECT(is_event(0, FSW_DELETE, ""));
    KEXPECT_EQ(SYS(close, w), 0);
    KEXPECT_EQ(vfs_rmdir("/s/vol"), 0);
}

/* --- Allocation failures ----------------------------------------------------------- */
static size_t settled_allocations(void)
{
    dcache_shrink(1u << 20);
    vnode_reap();
    work_flush();
    return host_live_allocations();
}
static void scenario(void)
{
    static char data[10000];
    int p[2];
    vfs_mkdir("/s/m", 0755);
    SYS(mount, "x", "/s/m", "tmpfs", 0, "size=1m");
    vfs_mkdir("/s/m/d", 0755);
    vfs_symlink("d", "/s/m/l");
    int fd = (int)SYS(open, "/s/m/l/f", O_RDWR | O_CREAT, 0644);
    int w = (int)SYS(fs_watch, "/s/m/d", O_NONBLOCK);
    SYS(write, fd, data, sizeof(data));
    SYS(flock, fd, LOCK_EX);
    SYS(pread, fd, data, sizeof(data), 0, 0);
    SYS(rename, "/s/m/d/f", "/s/m/g");
    SYS(link, "/s/m/g", "/s/m/h");
    SYS(ftruncate, fd, 1u << 30, 0);
    SYS(fcntl, fd, F_DUPFD, 40);
    SYS(mount, "/s/m/d", "/s/m/d", NULL, MS_BIND, NULL);
    SYS(getdents, w, data, 100);
    if (!SYS(pipe2, p, 0)) {
        SYS(write, p[1], data, sizeof(data));
        SYS(read, p[0], data, 100);
    }
    struct files *copy = files_clone(current_proc->files);
    files_put(copy);
}
static void clean_up(void)
{
    for (int i = 0; i < 64; i++) SYS(close, i);
    vfs_umount("/s/m/d", 0);
    vfs_umount("/s/m", 0);
    /* When the mount failed, the files were created in the parent. */
    static const char *const left[] = {"/s/m/d/f", "/s/m/l", "/s/m/g", "/s/m/h"};
    for (unsigned i = 0; i < 4; i++) vfs_unlink(left[i]);
    vfs_rmdir("/s/m/d");
    vfs_rmdir("/s/m");
}
KTEST(sys_allocation_failures)
{
    KEXPECT_EQ(enter(), 0);
    for (int i = 0; i < 3; i++) {       /* tables have grown now */
        scenario();
        clean_up();
    }
    size_t base = settled_allocations();
    for (unsigned n = 1; n <= 300; n++) {
        host_fail_alloc_after(n);
        scenario();
        host_fail_alloc_after(0);
        clean_up();
        size_t now = settled_allocations();
        if (now != base) ktest_fail(__FILE__, __LINE__, "failure %u leaks %d", n, (int)(now - base));
        KEXPECT_EQ(now, base);
    }
    scenario();
    struct stat st;
    KEXPECT_EQ(SYS(stat, "/s/m/h", &st), 0);
    KEXPECT(st.st_nlink == 2 && st.st_size == 1 << 30);
    clean_up();
    KEXPECT_EQ(settled_allocations(), base);
}
