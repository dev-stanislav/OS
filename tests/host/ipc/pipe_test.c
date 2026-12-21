/* pipe2, FIFOs, poll and shared memory through the system calls. */
#include "../vfs/shim_vfs.h"
#include "../../../kernel/fs/internal.h"

#include <kernel/string.h>
#include <kernel/vm.h>
#include <minios/tty.h>

static u32 fds(void) { return files_count(current_proc->files); }
static struct timespec ms(int n) { return (struct timespec){n / 1000, n % 1000 * 1000000l}; }

KTEST(pipe_basics)
{
    static char big[70000];
    int p[2], n;
    char buf[16];
    KEXPECT_EQ(SYS(pipe2, p, O_APPEND), -EINVAL);
    KEXPECT_EQ(SYS(pipe2, 8, 0), -EFAULT);
    KEXPECT_EQ(fds(), 0);
    KEXPECT_EQ(SYS(pipe2, p, O_NONBLOCK | O_CLOEXEC), 0);
    KEXPECT_EQ(SYS(fcntl, p[0], F_GETFD), FD_CLOEXEC);
    KEXPECT_EQ(SYS(fcntl, p[1], F_GETFL), O_WRONLY | O_NONBLOCK);
    KEXPECT_EQ(SYS(read, p[0], buf, 4), -EAGAIN);
    KEXPECT_EQ(SYS(read, p[1], buf, 4), -EBADF);
    KEXPECT_EQ(SYS(write, p[0], buf, 4), -EBADF);
    KEXPECT_EQ(SYS(lseek, p[0], 0, 0, SEEK_SET, NULL), -ESPIPE);
    KEXPECT_EQ(SYS(pread, p[0], buf, 1, 0, 0), -ESPIPE);
    KEXPECT_EQ(SYS(write, p[1], "abcdef", 6), 6);
    KEXPECT_EQ(SYS(ioctl, p[0], FIONREAD, &n), 0);
    KEXPECT_EQ(n, 6);
    KEXPECT_EQ(SYS(read, p[0], buf, 4), 4);
    KEXPECT_EQ(SYS(read, p[0], buf, 4), 2);
    KEXPECT(!memcmp(buf, "ef", 2));
    /* Full: a big write is cut, a small one is refused as a whole. */
    KEXPECT_EQ(SYS(write, p[1], big, sizeof(big)), 65536);
    KEXPECT_EQ(SYS(write, p[1], big, 1), -EAGAIN);
    KEXPECT_EQ(SYS(read, p[0], big, 100), 100);
    KEXPECT_EQ(SYS(write, p[1], big, 101), -EAGAIN);
    KEXPECT_EQ(SYS(write, p[1], big, 5000), 100);
    struct stat st, st2;
    KEXPECT_EQ(SYS(fstat, p[0], &st), 0);
    KEXPECT_EQ(SYS(fstat, p[1], &st2), 0);
    KEXPECT(S_ISFIFO(st.st_mode) && st.st_ino == st2.st_ino);
    /* No reader: SIGPIPE and EPIPE. */
    KEXPECT_EQ(SYS(close, p[0]), 0);
    KEXPECT_EQ(SYS(write, p[1], "x", 1), -EPIPE);
    KEXPECT_EQ(current->sig_pending, 1ull << (SIGPIPE - 1));
    current->sig_pending = 0;
    KEXPECT_EQ(SYS(close, p[1]), 0);
    KEXPECT_EQ(fds(), 0);
}

static int fd_arg;
static void write_later(void *arg)
{
    msleep(50);
    SYS(write, fd_arg, arg, 1);
}
static void interrupt_later(void *arg)
{
    msleep(50);
    signal_send_thread(arg, SIGUSR1);
}
static void close_later(void *arg)
{
    msleep(50);
    SYS(close, fd_arg);
}
KTEST(pipe_blocking)
{
    static char full[65536];
    int p[2];
    char c = 0;
    KEXPECT_EQ(SYS(pipe2, p, 0), 0);
    fd_arg = p[1];
    kthread_create("w", write_later, "q");
    KEXPECT_EQ(SYS(read, p[0], &c, 1), 1);
    KEXPECT_EQ(c, 'q');
    kthread_create("s", interrupt_later, current);
    KEXPECT_EQ(SYS(read, p[0], &c, 1), -EINTR);
    current->sig_pending = 0;
    /* An interrupted write reports what is already in the pipe. */
    KEXPECT_EQ(SYS(write, p[1], full, 60000), 60000);
    kthread_create("s", interrupt_later, current);
    KEXPECT_EQ(SYS(write, p[1], full, 10000), 5536);
    current->sig_pending = 0;
    /* A reader that goes away ends a blocked write. */
    fd_arg = p[0];
    kthread_create("c", close_later, NULL);
    KEXPECT_EQ(SYS(write, p[1], full, 10), -EPIPE);
    current->sig_pending = 0;
    KEXPECT_EQ(SYS(close, p[1]), 0);
    /* A writer that goes away ends a blocked read. */
    KEXPECT_EQ(SYS(pipe2, p, 0), 0);
    fd_arg = p[1];
    kthread_create("c", close_later, NULL);
    KEXPECT_EQ(SYS(read, p[0], &c, 1), 0);
    KEXPECT_EQ(SYS(close, p[0]), 0);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(fds(), 0);
}

KTEST(poll_basics)
{
    int p[2];
    struct timespec zero = ms(0), some = ms(100);
    KEXPECT_EQ(SYS(pipe2, p, 0), 0);
    struct pollfd f[3] = {{p[0], POLLIN, 0}, {-1, POLLIN, 7}, {p[1], POLLOUT, 0}};
    KEXPECT_EQ(SYS(poll, f, 3, NULL), 1);
    KEXPECT(!f[0].revents && !f[1].revents && f[2].revents == POLLOUT);
    KEXPECT_EQ(SYS(poll, f, 1, &zero), 0);
    u64 t0 = ktime_ns();
    KEXPECT_EQ(SYS(poll, f, 1, &some), 0);
    KEXPECT(ktime_ns() - t0 >= 100 * NSEC_PER_MSEC && ktime_ns() - t0 < 110 * NSEC_PER_MSEC);
    fd_arg = p[1];
    kthread_create("w", write_later, "z");
    t0 = ktime_ns();
    KEXPECT_EQ(SYS(poll, f, 1, NULL), 1);
    KEXPECT_EQ(f[0].revents, POLLIN);
    KEXPECT(ktime_ns() - t0 >= 50 * NSEC_PER_MSEC);
    char c;
    KEXPECT_EQ(SYS(read, p[0], &c, 1), 1);
    kthread_create("s", interrupt_later, current);
    KEXPECT_EQ(SYS(poll, f, 1, NULL), -EINTR);
    KEXPECT_EQ(SYS(poll, f, 1, &zero), -EINTR);
    current->sig_pending = 0;
    KEXPECT_EQ(SYS(poll, NULL, 0, &some), 0);           /* a plain sleep */
    f[1].fd = 77;
    KEXPECT_EQ(SYS(poll, f, 2, NULL), 1);
    KEXPECT_EQ(f[1].revents, POLLNVAL);
    KEXPECT_EQ(SYS(poll, 8, 1, NULL), -EFAULT);
    KEXPECT_EQ(SYS(poll, f, FILES_MAX + 1, NULL), -EINVAL);
    some.tv_nsec = -1;
    KEXPECT_EQ(SYS(poll, f, 1, &some), -EINVAL);
    KEXPECT_EQ(SYS(close, p[1]), 0);
    KEXPECT_EQ(SYS(poll, f, 1, NULL), 1);
    KEXPECT_EQ(f[0].revents, POLLHUP);
    KEXPECT_EQ(SYS(close, p[0]), 0);
}
/* More files than fit the preallocated wait entries, all polled at once. */
KTEST(poll_many)
{
    enum { N = 200 };
    static struct pollfd f[N];
    static int w[N];
    struct timespec some = ms(10);
    KEXPECT_EQ(fds(), 0);
    for (int i = 0; i < N; i++) {
        int p[2];
        KEXPECT_EQ(SYS(pipe2, p, 0), 0);
        f[i] = (struct pollfd){p[0], POLLIN, 0};
        w[i] = p[1];
    }
    size_t base = host_live_allocations();
    KEXPECT_EQ(SYS(poll, f, N, &some), 0);
    fd_arg = w[N - 1];
    kthread_create("w", write_later, "z");
    KEXPECT_EQ(SYS(poll, f, N, NULL), 1);
    KEXPECT_EQ(f[N - 1].revents, POLLIN);
    for (unsigned n = 1; n <= 4; n++) {                 /* pollfds, files, blocks */
        host_fail_alloc_after(n);
        f[N - 1].fd = -1;
        KEXPECT_EQ(SYS(poll, f, N, &some), -ENOMEM);
        host_fail_alloc_after(0);
    }
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(host_live_allocations(), base + 1);      /* the page with the "z" */
    for (int i = 0; i < 2 * N; i++) KEXPECT_EQ(SYS(close, i), 0);
}

KTEST(shm_basics)
{
    struct stat st;
    static char buf[10000];
    size_t base = host_live_allocations();
    KEXPECT_EQ(SYS(shm_create, "name that is too long for the object", 1, 0), -ENAMETOOLONG);
    KEXPECT_EQ(SYS(shm_create, NULL, SIZE_MAX, 0), -ENOMEM);
    KEXPECT_EQ(SYS(shm_create, NULL, 1, O_NONBLOCK), -EINVAL);
    int fd = (int)SYS(shm_create, "surface", 10000, O_CLOEXEC);
    KEXPECT_EQ(fd, 0);
    KEXPECT_EQ(SYS(fcntl, fd, F_GETFD), FD_CLOEXEC);
    KEXPECT_EQ(SYS(fstat, fd, &st), 0);
    KEXPECT_EQ(st.st_size, 10000);
    memset(buf, 1, sizeof(buf));
    KEXPECT_EQ(SYS(read, fd, buf, sizeof(buf)), 10000);
    for (unsigned i = 0; i < sizeof(buf); i++) KEXPECT_EQ(buf[i], 0);
    memset(buf, 5, sizeof(buf));
    KEXPECT_EQ(SYS(pwrite, fd, buf, 5000, 4000, 0), 5000);
    KEXPECT_EQ(SYS(pwrite, fd, buf, 500, 9900, 0), 100);
    KEXPECT_EQ(SYS(pwrite, fd, buf, 1, 10000, 0), -EFBIG);
    /* The cut off part reads as zeroes after growing again. */
    KEXPECT_EQ(SYS(ftruncate, fd, 4100, 0), 0);
    KEXPECT_EQ(SYS(ftruncate, fd, 20000, 0), 0);
    KEXPECT_EQ(SYS(pread, fd, buf, 1000, 4000, 0), 1000);
    KEXPECT(buf[99] == 5 && !buf[100] && !buf[999]);
    struct file *f = fd_get(fd);
    vaddr_t at = 0;
    KEXPECT_EQ(f->ops->mmap(f, NULL, &at, 20000, PROT_READ, MAP_PRIVATE, 0), -EINVAL);
    KEXPECT_EQ(f->ops->mmap(f, NULL, &at, 20481, PROT_READ, MAP_SHARED, 0), -EINVAL);
    KEXPECT_EQ(f->ops->mmap(f, NULL, &at, 4096, PROT_READ, MAP_SHARED, 20480), -EINVAL);
    KEXPECT_EQ(f->ops->mmap(f, NULL, &at, 20480, PROT_READ, MAP_SHARED, 0), 0);
    KEXPECT(host_mapped && !strcmp(host_mapped->name, "surface"));
    file_put(f);
    KEXPECT_EQ(SYS(close, fd), 0);
    KEXPECT_EQ(host_live_allocations(), base);
    for (unsigned n = 1; n <= 4; n++) {
        host_fail_alloc_after(n);
        KEXPECT_EQ(SYS(shm_create, NULL, 100, 0), -ENOMEM);
        host_fail_alloc_after(0);
        KEXPECT_EQ(host_live_allocations(), base);
    }
}
