/* Line discipline and pseudo-terminals.  Job control, ioctls and system calls
 * are covered by tests/host/tty. */
#include "../../fs/test_util.h"
#include "tty_internal.h"

#include <kernel/sched.h>

/* A terminal that remembers its output. */
static struct {
    char text[8192];
    size_t n;
} screen;
static void screen_write(struct tty *tty, const char *buf, size_t n)
{
    n = MIN(n, sizeof(screen.text) - 1 - screen.n);
    memcpy(screen.text + screen.n, buf, n);
    screen.text[screen.n += n] = 0;
}
static const struct tty_ops screen_ops = {.write = screen_write};
static struct tty *tty;
static struct file *file;

static bool setup(void)
{
    tty = tty_alloc("test", &screen_ops, NULL);
    if (!tty) return false;
    file = file_alloc(&tty_file_ops, tty, O_RDWR | O_NONBLOCK);
    if (IS_ERR(file)) {
        tty_put(tty);
        return false;
    }
    tty->opens = 1;             /* the reference moves to the file */
    screen.n = 0;
    screen.text[0] = 0;
    return true;
}
static void type(const char *text) { tty_input(tty, text, strlen(text)); }
/* What was shown since the last call. */
static bool shown(const char *expected)
{
    bool same = screen.n == strlen(expected) && !memcmp(screen.text, expected, screen.n);
    screen.n = 0;
    return same;
}
static bool reads(const char *expected)
{
    char buf[128];
    ssize_t n = file_read_at(file, buf, sizeof(buf), 0);
    return n == (ssize_t)strlen(expected) && !memcmp(buf, expected, (size_t)n);
}

KTEST(tty_canonical)
{
    char buf[8];
    KEXPECT(setup());
    KEXPECT_EQ(file_read_at(file, buf, 8, 0), -EAGAIN);
    type("hel");
    KEXPECT_EQ(file_read_at(file, buf, 8, 0), -EAGAIN);         /* no line yet */
    KEXPECT(!(file_poll(file, NULL) & POLLIN));
    type("lo\rnext\n");
    KEXPECT(shown("hello\r\nnext\r\n"));
    KEXPECT(file_poll(file, NULL) & POLLIN);
    KEXPECT_EQ(file_read_at(file, buf, 3, 0), 3);
    KEXPECT(reads("lo\n"));                     /* one line per read */
    KEXPECT(reads("next\n"));
    /* ^D: ends a read without a newline, or the file on an empty line. */
    type("ab\x04");
    KEXPECT(reads("ab"));
    type("\x04");
    KEXPECT_EQ(file_read_at(file, buf, 8, 0), 0);
    KEXPECT_EQ(file_read_at(file, buf, 8, 0), -EAGAIN);
    type("abc\x04");
    KEXPECT_EQ(file_read_at(file, buf, 3, 0), 3);
    KEXPECT_EQ(file_read_at(file, buf, 8, 0), -EAGAIN);         /* not an end */
    shown("");
    /* ^V makes the next byte ordinary; control characters show as ^X. */
    type("\x16\x03\x16\x04\n");
    KEXPECT(shown("^\b^C^\b^D\r\n"));
    KEXPECT(reads("\x03\x04\n"));
    file_put(file);
}
KTEST(tty_editing)
{
    KEXPECT(setup());
    type("abx\x7f\x7f" "c\n");
    KEXPECT(shown("abx\b \b\b \bc\r\n"));
    KEXPECT(reads("ac\n"));
    type("\x7f\x15\x17\n");                     /* nothing to erase */
    KEXPECT(shown("\r\n"));
    KEXPECT(reads("\n"));
    type("\xd1\x8f\xe6\xbc\xa2\x7f\x7f!\n");    /* one and two columns wide */
    KEXPECT(shown("\xd1\x8f\xe6\xbc\xa2\b \b\b \b\b \b!\r\n"));
    KEXPECT(reads("!\n"));
    type("a\x01\x7f\x7f\n");                    /* ^A takes two */
    KEXPECT(shown("a^A\b \b\b \b\b \b\r\n"));
    KEXPECT(reads("\n"));
    /* A tab is as wide as it was on the screen, prompt included. */
    KEXPECT_EQ(file_write_at(file, "$ ", 2, 0), 2);
    type("ab\t\x7f\x7f\x7f\n");
    KEXPECT(shown("$ ab\t\b \b\b \b\b \b\b \b\b \b\b \b\r\n"));
    KEXPECT(reads("\n"));
    type("one (two)!  \x17x\n");
    KEXPECT(reads("one x\n"));
    type("gone\x15ok\n");
    KEXPECT(reads("ok\n"));
    /* Without IUTF8 every byte counts. */
    tty->tio.c_iflag &= ~IUTF8;
    type("\xd1\x8f\x7f\n");
    KEXPECT(reads("\xd1\n"));
    tty->tio.c_lflag &= ~ECHO;
    screen.n = 0;
    type("secret\x7f\n");
    KEXPECT(shown(""));
    KEXPECT(reads("secre\n"));
    file_put(file);
}
KTEST(tty_raw)
{
    char buf[16];
    KEXPECT(setup());
    tty->tio.c_lflag = 0;
    tty->tio.c_iflag = 0;
    tty->tio.c_oflag = 0;
    type("\x03\r\x7f\x04");
    KEXPECT(shown(""));
    KEXPECT(reads("\x03\r\x7f\x04"));
    KEXPECT_EQ(file_write_at(file, "a\nb", 3, 0), 3);
    KEXPECT(shown("a\nb"));
    /* VMIN and VTIME */
    file->flags &= ~O_NONBLOCK;
    tty->tio.c_cc[VMIN] = 0;
    KEXPECT_EQ(file_read_at(file, buf, 16, 0), 0);              /* does not wait */
    tty->tio.c_cc[VTIME] = 1;
    u64 t0 = ktime_ns();
    KEXPECT_EQ(file_read_at(file, buf, 16, 0), 0);
    KEXPECT(ktime_ns() - t0 >= 90 * NSEC_PER_MSEC);
    tty->tio.c_cc[VMIN] = 5;
    type("abc");                                /* the gap after a byte ends it */
    KEXPECT_EQ(file_read_at(file, buf, 16, 0), 3);
    type("abcdef");
    KEXPECT_EQ(file_read_at(file, buf, 5, 0), 5);
    KEXPECT_EQ(file_read_at(file, buf, 1, 0), 1);
    tty->tio.c_iflag = ISTRIP | INLCR;
    type("\xe1\n");
    KEXPECT_EQ(file_read_at(file, buf, 16, 0), 2);
    KEXPECT(buf[0] == 'a' && buf[1] == '\r');
    file_put(file);
}
KTEST(tty_overflow_and_flow)
{
    static char line[5000];
    KEXPECT(setup());
    memset(line, 'x', sizeof(line));
    tty->tio.c_lflag &= ~ECHO;
    tty_input(tty, line, sizeof(line));         /* longer than the buffer */
    type("\n");
    KEXPECT_EQ(file_read_at(file, line, sizeof(line), 0), TTY_RING);
    KEXPECT(line[TTY_RING - 2] == 'x' && line[TTY_RING - 1] == '\n');
    type("ok\n");
    KEXPECT(reads("ok\n"));
    /* ^S stops the output, ^Q continues. */
    KEXPECT(file_poll(file, NULL) & POLLOUT);
    type("\x13");
    KEXPECT_EQ(file_write_at(file, "x", 1, 0), -EAGAIN);
    KEXPECT(!(file_poll(file, NULL) & POLLOUT));
    type("\x11");
    KEXPECT_EQ(file_write_at(file, "x\n", 2, 0), 2);
    KEXPECT(shown("x\r\n"));
    /* ^C throws the unfinished and unread input away. */
    type("line\nrest\x03");
    KEXPECT_EQ(file_read_at(file, line, 8, 0), -EAGAIN);
    /* Input from interrupt context arrives in order. */
    irqflags_t flags = irq_save();
    tty_input(tty, "in", 2);
    tty_input(tty, "terrupt\n", 8);
    irq_restore(flags);
    KEXPECT_EQ(tty->head, tty->tail);
    work_flush();
    KEXPECT(reads("interrupt\n"));
    flags = irq_save();
    tty_input(tty, "first ", 6);
    irq_restore(flags);
    type("second\n");
    KEXPECT(reads("first second\n"));
    work_flush();
    file_put(file);
}

/* --- Pseudo-terminals ------------------------------------------------------------ */
static struct file *master, *slave;
static int open_pair(u32 flags)
{
    int err = kt_enter();
    if (!err) err = vfs_mkdir("dev", 0755);
    if (!err) err = vfs_mount("dev", "/kt/dev", "devfs", 0, NULL);
    if (err) return err;
    master = file_open("dev/ptmx", O_RDWR | flags, 0);
    if (IS_ERR(master)) return (int)PTR_ERR(master);
    slave = file_open("dev/pts/0", O_RDWR | O_NOCTTY | flags, 0);
    return IS_ERR(slave) ? (int)PTR_ERR(slave) : 0;
}
static int close_devices(void)
{
    int err = vfs_umount("/kt/dev", 0);
    return err ? err : kt_leave();
}
KTEST(tty_pty_pair)
{
    char buf[64];
    struct stat st;
    KEXPECT_EQ(open_pair(O_NONBLOCK), 0);
    KEXPECT_EQ(kt_stat("dev/pts/0", &st), 0);
    KEXPECT(S_ISCHR(st.st_mode) && (st.st_mode & 0777) == 0620);
    KEXPECT_EQ(file_poll(master, NULL), POLLOUT);
    KEXPECT_EQ(file_read_at(master, buf, 64, 0), -EAGAIN);
    KEXPECT_EQ(file_write_at(master, "ls\r", 3, 0), 3);
    KEXPECT_EQ(file_read_at(slave, buf, 64, 0), 3);
    KEXPECT(!memcmp(buf, "ls\n", 3));
    KEXPECT_EQ(file_write_at(slave, "file\n", 5, 0), 5);
    KEXPECT_EQ(file_read_at(master, buf, 64, 0), 10);           /* echo and output */
    KEXPECT(!memcmp(buf, "ls\r\nfile\r\n", 10));
    /* The last slave file ends the session for the master... */
    KEXPECT_EQ(file_write_at(slave, "bye", 3, 0), 3);
    file_put(slave);
    KEXPECT_EQ(file_poll(master, NULL), POLLIN | POLLOUT | POLLHUP);
    KEXPECT_EQ(file_read_at(master, buf, 64, 0), 3);
    KEXPECT_EQ(file_read_at(master, buf, 64, 0), -EIO);
    /* ...until somebody opens it again. */
    slave = file_open("dev/pts/0", O_RDWR | O_NOCTTY, 0);
    KEXPECT(!IS_ERR(slave));
    KEXPECT_EQ(file_read_at(master, buf, 64, 0), -EAGAIN);
    /* The master goes away. */
    KEXPECT_EQ(file_write_at(master, "last\n", 5, 0), 5);
    file_put(master);
    KEXPECT_EQ(kt_stat("dev/pts/0", &st), -ENOENT);
    KEXPECT_EQ(file_poll(slave, NULL), POLLIN | POLLERR | POLLHUP);
    KEXPECT_EQ(file_read_at(slave, buf, 64, 0), 5);
    KEXPECT_EQ(file_read_at(slave, buf, 64, 0), 0);
    KEXPECT_EQ(file_write_at(slave, "x", 1, 0), -EIO);
    file_put(slave);
    KEXPECT_EQ(close_devices(), 0);
}

struct job {
    struct file *file;
    bool done, failed;
    struct waitq wait;
};
#define LINES 3000u
static void line_writer(void *arg)
{
    struct job *j = arg;
    char text[32];
    for (u32 i = 0; i < LINES && !j->failed; i++) {
        size_t n = (size_t)snprintf(text, sizeof(text), "line %u\n", i);
        j->failed = file_write_at(j->file, text, n, 0) != (ssize_t)n;
    }
    file_put(j->file);
    j->done = true;
    waitq_wake_all(&j->wait);
}
/* More data than any buffer holds, in both directions. */
KTEST(tty_pty_throughput)
{
    char buf[512], text[32];
    KEXPECT_EQ(open_pair(0), 0);
    struct job j = {.file = slave, .wait = WAITQ_INIT(j.wait)};
    KEXPECT(!IS_ERR(kthread_create("slave", line_writer, &j)));
    u32 line = 0;
    size_t at = 0, len = (size_t)snprintf(text, sizeof(text), "line 0\r\n");
    ssize_t n;
    bool wrong = false;
    while ((n = file_read_at(master, buf, sizeof(buf), 0)) > 0)
        for (ssize_t i = 0; i < n; i++) {
            wrong |= buf[i] != text[at++];
            if (at < len) continue;
            len = (size_t)snprintf(text, sizeof(text), "line %u\r\n", ++line);
            at = 0;
        }
    KEXPECT_EQ(n, -EIO);
    wait_event(&j.wait, j.done);
    KEXPECT(!wrong && !j.failed);
    KEXPECT_EQ(line, LINES);

    slave = file_open("dev/pts/0", O_RDWR | O_NOCTTY, 0);
    KEXPECT(!IS_ERR(slave));
    ((struct tty *)slave->priv)->tio.c_lflag &= ~ECHO;
    j.file = master;
    j.done = false;
    KEXPECT(!IS_ERR(kthread_create("master", line_writer, &j)));
    for (line = 0; line < LINES; line++) {
        len = (size_t)snprintf(text, sizeof(text), "line %u\n", line);
        n = file_read_at(slave, buf, sizeof(buf), 0);
        wrong |= n != (ssize_t)len || memcmp(buf, text, len);
        if (wrong) break;
    }
    KEXPECT(!wrong);
    KEXPECT_EQ(file_read_at(slave, buf, sizeof(buf), 0), 0);
    wait_event(&j.wait, j.done);
    KEXPECT(!j.failed);
    file_put(slave);
    KEXPECT_EQ(close_devices(), 0);
}
