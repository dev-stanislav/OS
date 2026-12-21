/* Sessions, job control and terminal ioctls through the system calls. */
#include "../vfs/shim_vfs.h"
#include "../../../kernel/fs/internal.h"
#include "../../../kernel/drivers/tty/tty_internal.h"

#include <kernel/sched.h>
#include <kernel/string.h>

#define SIGBIT(sig) (1ull << ((sig) - 1))

static struct process shell, child, stranger;
/* Runs `fn` as a thread of p and waits for it. */
static void run_as(struct process *p, void (*fn)(void *), void *arg)
{
    struct thread *t = host_thread(p, fn, arg);
    (void)t;
    host_run_for(200 * NSEC_PER_MSEC);
}
static u64 take_signals(struct process *p)
{
    u64 s = p->sig_pending;
    p->sig_pending = 0;
    return s;
}

struct call {
    int fd, result;
    u32 cmd;
    const char *path;
    char buf[64];
    int value;
    struct process *parent;
};
static struct call call;
static void do_open(void *arg) { call.fd = call.result = (int)SYS(open, call.path, O_RDWR); }
static void do_open_noctty(void *arg)
{
    call.fd = call.result = (int)SYS(open, call.path, O_RDWR | O_NOCTTY);
}
static void do_read(void *arg) { call.result = (int)SYS(read, call.fd, call.buf, 64); }
static void do_write(void *arg) { call.result = (int)SYS(write, call.fd, "out\n", 4); }
static void do_close(void *arg) { call.result = (int)SYS(close, call.fd); }
static void do_ioctl_int(void *arg)
{
    call.result = (int)SYS(ioctl, call.fd, call.cmd, &call.value);
}
static void do_ioctl_arg(void *arg)
{
    call.result = (int)SYS(ioctl, call.fd, call.cmd, (long)call.value);
}
static int as(struct process *p, void (*fn)(void *))
{
    call.result = -9999;                        /* still blocked */
    run_as(p, fn, NULL);
    return call.result;
}
static int ioctl_as(struct process *p, u32 cmd, int value)
{
    call.cmd = cmd;
    call.value = value;
    return as(p, do_ioctl_int);
}

/* A shell (session leader), its child in another group, and a stranger. */
static int master;
static char pts[24];
static int start(void)
{
    u32 n;
    master = (int)SYS(open, "/dev/ptmx", O_RDWR | O_NONBLOCK);
    if (master < 0) return master;
    if (SYS(ioctl, master, TIOCGPTN, &n)) return -EIO;
    snprintf(pts, sizeof(pts), "/dev/pts/%u", n);
    host_process(&shell, 10, 10, 10, &kernel_process);
    host_process(&child, 11, 11, 10, &shell);
    host_process(&stranger, 20, 20, 20, &kernel_process);
    call.path = pts;
    call.fd = 0;
    int err = as(&shell, do_open);              /* becomes the controlling tty */
    if (err) return err;
    child.ctty = shell.ctty;                    /* fork */
    return as(&child, do_open_noctty);
}
static void stop(void)
{
    host_process_end(&shell);
    host_process_end(&child);
    host_process_end(&stranger);
}
static ssize_t type(const char *text) { return SYS(write, master, text, strlen(text)); }

KTEST(tty_sessions)
{
    dcache_shrink(1000);
    vnode_reap();
    size_t base = host_live_allocations();
    KEXPECT_EQ(start(), 0);
    struct tty *tty = shell.ctty;
    KEXPECT(tty && tty->sid == 10 && tty->pgrp == 10);
    KEXPECT_EQ(ioctl_as(&shell, TIOCGPGRP, 0), 0);
    KEXPECT_EQ(call.value, 10);
    KEXPECT_EQ(ioctl_as(&shell, TIOCGSID, 0), 0);
    KEXPECT_EQ(call.value, 10);
    /* Somebody else's terminal cannot be taken. */
    KEXPECT_EQ(as(&stranger, do_open), 0);
    KEXPECT(!stranger.ctty);
    KEXPECT_EQ(ioctl_as(&stranger, TIOCGPGRP, 0), -ENOTTY);
    KEXPECT_EQ(ioctl_as(&stranger, TIOCSPGRP, 20), -ENOTTY);
    call.cmd = TIOCSCTTY;
    call.value = 0;
    KEXPECT_EQ(as(&stranger, do_ioctl_arg), -EPERM);
    stranger.cred.euid = 5;
    call.value = 1;
    KEXPECT_EQ(as(&stranger, do_ioctl_arg), -EPERM);
    /* /dev/tty */
    call.path = "/dev/tty";
    KEXPECT_EQ(as(&stranger, do_open), -ENXIO);
    KEXPECT_EQ(as(&shell, do_open), 1);
    KEXPECT_EQ(as(&shell, do_write), 4);
    KEXPECT_EQ(SYS(read, master, call.buf, 64), 5);
    KEXPECT_EQ(as(&shell, do_close), 0);
    /* root may steal it. */
    stranger.cred.euid = 0;
    call.fd = 0;
    call.cmd = TIOCSCTTY;
    call.value = 1;
    KEXPECT_EQ(as(&stranger, do_ioctl_arg), 0);
    KEXPECT(stranger.ctty == tty && !shell.ctty && !child.ctty && tty->sid == 20);
    /* A leader that gives it up hangs up on the foreground. */
    take_signals(&stranger);
    call.cmd = TIOCNOTTY;
    KEXPECT_EQ(as(&stranger, do_ioctl_arg), 0);
    KEXPECT(!stranger.ctty && !tty->sid);
    KEXPECT_EQ(take_signals(&stranger), SIGBIT(SIGHUP) | SIGBIT(SIGCONT));
    stop();
    KEXPECT_EQ(SYS(close, master), 0);
    host_run_for(NSEC_PER_MSEC);
    dcache_shrink(1000);
    vnode_reap();
    KEXPECT_EQ(host_live_allocations(), base);
}

KTEST(tty_job_control)
{
    KEXPECT_EQ(start(), 0);
    struct tty *tty = shell.ctty;
    /* Keys signal the foreground group only. */
    KEXPECT_EQ(type("\x03"), 1);
    KEXPECT_EQ(take_signals(&shell), SIGBIT(SIGINT));
    KEXPECT_EQ(take_signals(&child), 0);
    call.fd = 0;
    KEXPECT_EQ(ioctl_as(&shell, TIOCSPGRP, 99), -EPERM);
    KEXPECT_EQ(ioctl_as(&shell, TIOCSPGRP, 20), -EPERM);        /* another session */
    KEXPECT_EQ(ioctl_as(&shell, TIOCSPGRP, 0), -EINVAL);
    KEXPECT_EQ(ioctl_as(&shell, TIOCSPGRP, 11), 0);
    KEXPECT_EQ(type("\x1c\x1a"), 2);
    KEXPECT_EQ(take_signals(&child), SIGBIT(SIGQUIT) | SIGBIT(SIGTSTP));
    KEXPECT_EQ(take_signals(&shell), 0);
    /* The shell is in the background now. */
    KEXPECT_EQ(type("data\n"), 5);
    KEXPECT_EQ(as(&shell, do_read), -EIO);      /* its group is orphaned */
    KEXPECT_EQ(as(&child, do_read), 5);
    KEXPECT_EQ(as(&shell, do_write), 4);        /* allowed without TOSTOP */
    KEXPECT_EQ(ioctl_as(&child, TIOCSPGRP, 10), 0);
    /* The child in the background gets stopped. */
    KEXPECT_EQ(as(&child, do_read), -EINTR);
    KEXPECT_EQ(take_signals(&child), SIGBIT(SIGTTIN));
    tty->tio.c_lflag |= TOSTOP;
    KEXPECT_EQ(as(&child, do_write), -EINTR);
    KEXPECT_EQ(take_signals(&child), SIGBIT(SIGTTOU));
    KEXPECT_EQ(ioctl_as(&child, TIOCSPGRP, 11), -EINTR);
    KEXPECT_EQ(take_signals(&child), SIGBIT(SIGTTOU));
    KEXPECT_EQ(tty->pgrp, 10);
    child.sigactions[SIGTTOU - 1].sa_handler = SIG_IGN;
    child.sigactions[SIGTTIN - 1].sa_handler = SIG_IGN;
    KEXPECT_EQ(as(&child, do_write), 4);
    KEXPECT_EQ(as(&child, do_read), -EIO);
    KEXPECT_EQ(ioctl_as(&child, TIOCSPGRP, 11), 0);
    /* NOFLSH keeps what was typed. */
    tty->tio.c_lflag |= NOFLSH;
    KEXPECT_EQ(type("keep\n\x03"), 6);
    KEXPECT_EQ(as(&child, do_read), 5);
    take_signals(&child);
    /* The window disappears: everybody concerned hears of it. */
    KEXPECT_EQ(SYS(close, master), 0);
    KEXPECT_EQ(take_signals(&shell), SIGBIT(SIGHUP) | SIGBIT(SIGCONT));
    KEXPECT_EQ(take_signals(&child), SIGBIT(SIGHUP) | SIGBIT(SIGCONT));
    KEXPECT(!shell.ctty && !child.ctty);
    KEXPECT_EQ(as(&child, do_read), 0);
    KEXPECT_EQ(as(&child, do_write), -EIO);
    KEXPECT_EQ(ioctl_as(&child, FIONREAD, 0), -EIO);
    stop();
}

KTEST(tty_ioctls)
{
    struct termios t;
    struct winsize ws = {30, 100, 800, 600}, out;
    int n;
    KEXPECT_EQ(start(), 0);
    call.path = pts;
    KEXPECT_EQ(as(&kernel_process, do_open_noctty), 1);
    int s = call.fd;
    KEXPECT_EQ(SYS(ioctl, s, TCGETS, &t), 0);
    KEXPECT((t.c_lflag & (ICANON | ECHO | ISIG)) == (ICANON | ECHO | ISIG));
    KEXPECT_EQ(SYS(ioctl, s, TCGETS, 8), -EFAULT);
    KEXPECT_EQ(SYS(ioctl, s, TCSETS, 8), -EFAULT);
    KEXPECT_EQ(SYS(ioctl, s, 0x1234, 0), -ENOTTY);
    KEXPECT_EQ(SYS(ioctl, master, TIOCSCTTY, 0), -ENOTTY);
    /* The size: SIGWINCH only for a real change. */
    KEXPECT_EQ(SYS(ioctl, master, TIOCSWINSZ, &ws), 0);
    KEXPECT_EQ(take_signals(&shell), SIGBIT(SIGWINCH));
    KEXPECT_EQ(SYS(ioctl, master, TIOCSWINSZ, &ws), 0);
    KEXPECT_EQ(take_signals(&shell), 0);
    KEXPECT_EQ(SYS(ioctl, s, TIOCGWINSZ, &out), 0);
    KEXPECT(!memcmp(&ws, &out, sizeof(ws)));
    /* Leaving canonical mode releases the unfinished line; TCSETSF drops it. */
    KEXPECT_EQ(type("abc"), 3);
    KEXPECT_EQ(SYS(ioctl, s, FIONREAD, &n), 0);
    KEXPECT_EQ(n, 0);
    t.c_lflag &= ~(ICANON | ECHO);
    KEXPECT_EQ(SYS(ioctl, s, TCSETS, &t), 0);
    KEXPECT_EQ(SYS(ioctl, s, FIONREAD, &n), 0);
    KEXPECT_EQ(n, 3);
    KEXPECT_EQ(SYS(ioctl, master, FIONREAD, &n), 0);
    KEXPECT_EQ(n, 3);                           /* the echo */
    KEXPECT_EQ(SYS(ioctl, s, TCSETSF, &t), 0);
    KEXPECT_EQ(SYS(ioctl, s, FIONREAD, &n), 0);
    KEXPECT_EQ(n, 0);
    /* A raw reader that is slow holds the master back. */
    static char big[6000];
    KEXPECT_EQ(SYS(write, master, big, sizeof(big)), TTY_RING - 1);
    KEXPECT_EQ(SYS(write, master, big, 1), -EAGAIN);
    KEXPECT_EQ(SYS(read, s, big, sizeof(big)), TTY_RING - 1);
    KEXPECT_EQ(SYS(write, master, big, 10), 10);
    KEXPECT_EQ(SYS(close, s), 0);
    KEXPECT_EQ(SYS(close, master), 0);
    stop();
}

/* Blocked readers wake up for input, signals and a hang-up. */
static void reader(void *arg) { do_read(arg); }
KTEST(tty_wakeups)
{
    KEXPECT_EQ(start(), 0);
    call.fd = 0;
    call.result = -9999;
    struct thread *t = host_thread(&shell, reader, NULL);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(call.result, -9999);
    KEXPECT_EQ(type("hi\n"), 3);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(call.result, 3);
    call.result = -9999;
    t = host_thread(&shell, reader, NULL);
    host_run_for(NSEC_PER_MSEC);
    signal_send_thread(t, SIGUSR1);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(call.result, -EINTR);
    call.result = -9999;
    host_thread(&stranger, do_open_noctty, NULL);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(call.result, 0);
    call.result = -9999;
    host_thread(&stranger, reader, NULL);       /* not its terminal: may read */
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(call.result, -9999);
    KEXPECT_EQ(SYS(close, master), 0);
    host_run_for(NSEC_PER_MSEC);
    KEXPECT_EQ(call.result, 0);
    stop();
}

KTEST(tty_many_and_failures)
{
    static int fds[256];
    char name[24];
    struct stat st;
    for (int i = 0; i < 256; i++) {
        fds[i] = (int)SYS(open, "/dev/ptmx", O_RDWR);
        KEXPECT(fds[i] >= 0);
    }
    KEXPECT_EQ(SYS(open, "/dev/ptmx", O_RDWR), -ENOSPC);
    KEXPECT_EQ(SYS(stat, "/dev/pts/255", &st), 0);
    KEXPECT_EQ(SYS(close, fds[7]), 0);
    fds[7] = (int)SYS(open, "/dev/ptmx", O_RDWR);       /* the number is reused */
    u32 n = 0;
    KEXPECT_EQ(SYS(ioctl, fds[7], TIOCGPTN, &n), 0);
    KEXPECT_EQ(n, 7);
    for (int i = 0; i < 256; i++) KEXPECT_EQ(SYS(close, fds[i]), 0);
    KEXPECT_EQ(SYS(stat, "/dev/pts/7", &st), -ENOENT);
    dcache_shrink(1000);
    vnode_reap();
    size_t base = host_live_allocations();
    for (unsigned k = 1; k <= 30; k++) {
        host_fail_alloc_after(k);
        int m = (int)SYS(open, "/dev/ptmx", O_RDWR | O_NOCTTY), s = -1;
        if (m >= 0 && !SYS(ioctl, m, TIOCGPTN, &n)) {
            snprintf(name, sizeof(name), "/dev/pts/%u", n);
            s = (int)SYS(open, name, O_RDWR | O_NOCTTY);
            SYS(write, m, "text\n", 5);
            SYS(read, s, name, 5);
        }
        host_fail_alloc_after(0);
        SYS(close, m);
        SYS(close, s);
        dcache_shrink(1000);
        vnode_reap();
        KEXPECT_EQ(host_live_allocations(), base);
    }
}
