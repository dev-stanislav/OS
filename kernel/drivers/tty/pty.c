/* Pseudo-terminals.  Opening /dev/ptmx makes a pair: the returned master is
 * the "screen and keyboard" of the terminal /dev/pts/N. */
#include "tty_internal.h"

#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/string.h>

#define PTY_MAX 256
#define PTY_BUFFER 16384u       /* output of the slave waiting for the master */

struct pty {
    struct tty *tty;            /* the slave; owns this structure */
    unsigned index;
    bool was_open;              /* a slave file existed */
    struct waitq wait;          /* master: output arrived, slave closed */
    u32 head, tail;             /* run freely */
    char buf[PTY_BUFFER];
};
static u8 used[PTY_MAX];

static struct pty *PTY(struct tty *tty) { return tty->priv; }
static u32 pending(const struct pty *p) { return p->head - p->tail; }

/* --- Slave side hooks ----------------------------------------------------------- */
static size_t slave_room(struct tty *tty) { return PTY_BUFFER - pending(PTY(tty)); }
/* tty_write() respects the room; only echo can overflow, and is dropped. */
static void slave_write(struct tty *tty, const char *buf, size_t n)
{
    struct pty *p = PTY(tty);
    n = MIN(n, slave_room(tty));
    for (size_t i = 0; i < n; i++) p->buf[p->head++ % PTY_BUFFER] = buf[i];
    waitq_wake_all(&p->wait);
}
static void slave_closed(struct tty *tty)
{
    PTY(tty)->was_open = true;
    waitq_wake_all(&PTY(tty)->wait);
}
static void slave_destroy(struct tty *tty)
{
    struct pty *p = PTY(tty);
    used[p->index] = false;
    kfree(p);
}
static const struct tty_ops slave_ops = {.write = slave_write};
/* All slave files are closed again: the session on it is over. */
static bool slave_gone(const struct pty *p) { return p->was_open && !p->tty->opens; }

/* --- Master ------------------------------------------------------------------------- */
static void slave_name(const struct pty *p, char name[16])
{
    snprintf(name, 16, "pts/%u", p->index);
}
static int master_open(struct vnode *vn, struct file *f)
{
    unsigned index = 0;
    char name[16];
    while (index < PTY_MAX && used[index]) index++;
    if (index == PTY_MAX) return -ENOSPC;
    struct pty *p = kzalloc(sizeof(*p));
    if (!p) return -ENOMEM;
    p->index = index;
    waitq_init(&p->wait);
    slave_name(p, name);
    struct tty *tty = p->tty = tty_alloc(name, &slave_ops, p);
    if (!tty) {
        kfree(p);
        return -ENOMEM;
    }
    used[index] = true;
    tty->room = slave_room;
    tty->closed = slave_closed;
    tty->destroy = slave_destroy;
    int err = devfs_register(name, S_IFCHR | 0620, &tty_file_ops, tty);
    if (err) {
        tty_put(tty);
        return err;
    }
    devfs_set_owner(name, current_proc->cred.euid, current_proc->cred.egid, 0620);
    f->priv = p;
    return 0;
}
static void master_release(struct file *f)
{
    struct pty *p = f->priv;
    char name[16];
    slave_name(p, name);
    devfs_unregister(name);
    tty_hangup(p->tty);
    tty_put(p->tty);
}
static ssize_t master_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    struct pty *p = f->priv;
    char *out = buf;
    if (!n) return 0;
    while (!pending(p)) {
        if (slave_gone(p)) return -EIO;
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        int err = wait_event_interruptible(&p->wait, pending(p) || slave_gone(p));
        if (err) return err;
    }
    n = MIN(n, (size_t)pending(p));
    for (size_t i = 0; i < n; i++) out[i] = p->buf[p->tail++ % PTY_BUFFER];
    waitq_wake_all(&p->tty->write_wait);
    return (ssize_t)n;
}
static ssize_t master_write(struct file *f, const void *buf, size_t n, u64 *pos)
{
    struct pty *p = f->priv;
    size_t done = 0;
    while (done < n) {
        size_t room = tty_input_room(p->tty);
        if (!room) {
            int err = f->flags & O_NONBLOCK
                          ? -EAGAIN
                          : wait_event_interruptible(&p->tty->room_wait, tty_input_room(p->tty));
            if (err) return done ? (ssize_t)done : err;
            continue;
        }
        /* In small steps: a newline may turn "discard" into "wait". */
        size_t part = MIN(MIN(n - done, room), (size_t)64);
        tty_input(p->tty, (const char *)buf + done, part);
        done += part;
    }
    return (ssize_t)done;
}
static u32 master_poll(struct file *f, struct poll_table *pt)
{
    struct pty *p = f->priv;
    poll_wait(f, &p->wait, pt);
    poll_wait(f, &p->tty->room_wait, pt);
    return (pending(p) ? POLLIN : 0) | (slave_gone(p) ? POLLHUP : 0) |
           (tty_input_room(p->tty) ? POLLOUT : 0);
}
static long master_ioctl(struct file *f, u32 cmd, uintptr_t arg)
{
    struct pty *p = f->priv;
    if (cmd == TIOCGPTN) return put_user((u32)p->index, (u32 __user *)arg);
    if (cmd == FIONREAD) return put_user((int)pending(p), (int __user *)arg);
    return tty_do_ioctl(p->tty, cmd, arg, true);
}
static const struct file_ops master_ops = {
    .open = master_open,
    .release = master_release,
    .read = master_read,
    .write = master_write,
    .ioctl = master_ioctl,
    .poll = master_poll,
    .nonseekable = true,
};
static int pty_init(void) { return devfs_register("ptmx", S_IFCHR | 0666, &master_ops, NULL); }
INITCALL_FS(pty_init);
