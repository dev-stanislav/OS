/*
 * MiniOS system call numbers - the single source of truth shared by the
 * kernel and userspace.  See docs/SYSCALLS.md for the calling convention.
 *
 * ABI rules
 *  - Up to six register-sized arguments; the result is a register-sized
 *    signed value.  Values in [-4095, -1] are negated errno codes.
 *  - 64-bit values are ALWAYS passed as (lo32, hi32) argument pairs, on both
 *    i686 and x86_64, so that one kernel handler serves both architectures.
 *  - Structures shared with the kernel use fixed-width members and identical
 *    layouts on both architectures unless they contain pointers.
 *  - Numbers are append-only.  Never renumber or reuse an entry.
 */
#ifndef _MINIOS_SYSCALL_H
#define _MINIOS_SYSCALL_H

#define MINIOS_SYSCALL_LIST(X)                                                 \
    X(0, ping)              /* legacy probe: returns 0x4D4F5301 "MOS\1" */     \
    /* processes, threads, signals */                                         \
    X(1, exit_group)        /* (int code) */                                   \
    X(2, thread_exit)       /* (int code) */                                   \
    X(3, fork)              /* () -> child pid / 0 */                          \
    X(4, execve)            /* (path, argv, envp) */                           \
    X(5, spawn)             /* (const struct spawn_args *) -> pid */           \
    X(6, waitpid)           /* (pid, int *status, options, struct rusage *) */ \
    X(7, kill)              /* (pid, sig) */                                   \
    X(8, tkill)             /* (tid, sig) */                                   \
    X(9, getpid)                                                               \
    X(10, getppid)                                                             \
    X(11, gettid)                                                              \
    X(12, setpgid)          /* (pid, pgid) */                                  \
    X(13, getpgid)          /* (pid) */                                        \
    X(14, setsid)                                                              \
    X(15, getsid)           /* (pid) */                                        \
    X(16, sigaction)        /* (sig, const struct sigaction *, old *) */       \
    X(17, sigprocmask)      /* (how, const sigset_t *, sigset_t *old) */       \
    X(18, sigreturn)                                                           \
    X(19, sigsuspend)       /* (const sigset_t *) */                           \
    X(20, sigpending)       /* (sigset_t *) */                                 \
    X(21, thread_create)    /* (const struct thread_args *) -> tid */          \
    X(22, set_tls)          /* (uintptr_t base) */                             \
    X(23, set_tid_address)  /* (int *) cleared + futex-woken at exit */        \
    X(24, futex)            /* (u32 *, op, val, const struct timespec *rel) */ \
    X(25, sched_yield)                                                         \
    X(26, nanosleep)        /* (const struct timespec *, struct timespec *) */ \
    X(27, setpriority)      /* (which, who, nice) */                           \
    X(28, getpriority)      /* (which, who) -> 20 - nice */                    \
    X(29, getrusage)        /* (who, struct rusage *) */                       \
    X(30, set_name)         /* (const char *thread name) */                    \
    X(31, getuid)                                                              \
    X(32, geteuid)                                                             \
    X(33, getgid)                                                              \
    X(34, getegid)                                                             \
    X(35, setuid)           /* (uid) */                                        \
    X(36, setgid)           /* (gid) */                                        \
    X(37, getgroups)        /* (n, gid_t *) */                                 \
    X(38, setgroups)        /* (n, const gid_t *) */                           \
    X(39, umask)            /* (mask) -> old */                                \
    X(40, setitimer)        /* (which, const struct itimerval *, old *) */     \
    /* memory */                                                              \
    X(50, mmap)             /* (addr, len, prot, flags, fd, page offset) */    \
    X(51, munmap)           /* (addr, len) */                                  \
    X(52, mprotect)         /* (addr, len, prot) */                            \
    X(53, msync)            /* (addr, len, flags) */                           \
    X(54, shm_create)       /* (const char *name, size, flags) -> fd */        \
    /* files */                                                               \
    X(60, open)             /* (path, flags, mode) */                          \
    X(61, close)                                                               \
    X(62, read)                                                                \
    X(63, write)                                                               \
    X(64, pread)            /* (fd, buf, n, off_lo, off_hi) */                 \
    X(65, pwrite)           /* (fd, buf, n, off_lo, off_hi) */                 \
    X(66, readv)            /* (fd, const struct iovec *, n) */                \
    X(67, writev)           /* (fd, const struct iovec *, n) */                \
    X(68, lseek)            /* (fd, off_lo, off_hi, whence, int64_t *res) */   \
    X(69, stat)             /* (path, struct stat *) */                        \
    X(70, lstat)            /* (path, struct stat *) */                        \
    X(71, fstat)            /* (fd, struct stat *) */                          \
    X(72, getdents)         /* (fd, void *buf, size) */                        \
    X(73, mkdir)            /* (path, mode) */                                 \
    X(74, rmdir)                                                               \
    X(75, unlink)                                                              \
    X(76, rename)           /* (old, new) */                                   \
    X(77, link)             /* (old, new) */                                   \
    X(78, symlink)          /* (target, linkpath) */                           \
    X(79, readlink)         /* (path, buf, size) */                            \
    X(80, truncate)         /* (path, len_lo, len_hi) */                       \
    X(81, ftruncate)        /* (fd, len_lo, len_hi) */                         \
    X(82, chmod)                                                               \
    X(83, fchmod)                                                              \
    X(84, chown)                                                               \
    X(85, lchown)                                                              \
    X(86, fchown)                                                              \
    X(87, utimens)          /* (path, const struct timespec[2], flags) */      \
    X(88, access)           /* (path, amode) */                                \
    X(89, chdir)                                                               \
    X(90, fchdir)                                                              \
    X(91, getcwd)           /* (buf, size) -> length */                        \
    X(92, dup)                                                                 \
    X(93, dup3)             /* (old, new, flags) */                            \
    X(94, fcntl)            /* (fd, cmd, arg) */                               \
    X(95, ioctl)            /* (fd, cmd, arg) */                               \
    X(96, pipe2)            /* (int fds[2], flags) */                          \
    X(97, poll)             /* (struct pollfd *, n, const timespec *rel) */    \
    X(98, fsync)                                                               \
    X(99, sync)                                                                \
    X(100, mount)           /* (source, target, fstype, flags, data) */        \
    X(101, umount)          /* (target, flags) */                              \
    X(102, statfs)          /* (path, struct statfs *) */                      \
    X(103, fstatfs)                                                            \
    X(104, fs_watch)        /* (path, flags) -> fd of struct fs_event */       \
    X(105, mknod)           /* (path, mode, rdev) */                           \
    X(106, flock)           /* (fd, op) */                                     \
    /* sockets and local IPC */                                               \
    X(120, socket)          /* (domain, type, protocol) */                     \
    X(121, socketpair)      /* (domain, type, protocol, int[2]) */             \
    X(122, bind)                                                               \
    X(123, listen)                                                             \
    X(124, accept4)         /* (fd, sockaddr *, socklen_t *, flags) */         \
    X(125, connect)                                                            \
    X(126, shutdown)                                                           \
    X(127, sendto)                                                             \
    X(128, recvfrom)                                                           \
    X(129, sendmsg)                                                            \
    X(130, recvmsg)                                                            \
    X(131, getsockname)                                                        \
    X(132, getpeername)                                                        \
    X(133, setsockopt)                                                         \
    X(134, getsockopt)                                                         \
    /* time and system */                                                     \
    X(140, clock_gettime)   /* (clockid, struct timespec *) */                 \
    X(141, clock_settime)   /* root only */                                    \
    X(142, clock_getres)                                                       \
    X(143, uname)           /* (struct utsname *) */                           \
    X(144, sysinfo)         /* (what, void *buf, size, arg) -> bytes */        \
    X(145, getrandom)       /* (buf, len, flags) */                            \
    X(146, klog)            /* (op, buf, len) */                               \
    X(147, reboot)          /* (magic, cmd) root only */                       \
    X(148, sethostname)     /* (name, len) root only */

#define MINIOS_SYSCALL_MAX 160

#define X(number, name) SYS_##name = number,
enum minios_syscall_number { MINIOS_SYSCALL_LIST(X) };
#undef X

#define SYS_PING_MAGIC 0x4D4F5301u

/* reboot(2) */
#define REBOOT_MAGIC 0x4D696E69u
#define REBOOT_RESTART 1
#define REBOOT_POWEROFF 2
#define REBOOT_HALT 3

/* klog(2) operations */
#define KLOG_READ 1    /* copy the whole ring buffer, oldest first */
#define KLOG_WRITE 2   /* append one line (root) */
#define KLOG_SIZE 3    /* bytes currently stored */

#endif
