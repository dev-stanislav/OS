/* Pipes and FIFOs: a 64 KiB ring of pages between readers and writers. */
#include "../fs/internal.h"

#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/syscall.h>
#include <minios/tty.h>

#define PIPE_PAGES (PIPE_SIZE / PAGE_SIZE)

struct pipe {
    struct page *pages[PIPE_PAGES];     /* allocated on demand */
    u32 head, count;                    /* read position, bytes stored */
    u32 readers, writers;
    u32 reader_opens, writer_opens;     /* FIFO: opens so far (rendezvous) */
    u64 ino;
    struct waitq wait;
};

static struct pipe *pipe_new(void)
{
    struct pipe *p = kzalloc(sizeof(*p));
    if (!p) return NULL;
    waitq_init(&p->wait);
    p->ino = anon_ino_next();
    return p;
}
static void free_pages(struct pipe *p, unsigned keep)
{
    for (unsigned i = keep; i < PIPE_PAGES; i++) {
        if (p->pages[i]) page_put(p->pages[i]);
        p->pages[i] = NULL;
    }
}
void pipe_free(struct pipe *p)
{
    free_pages(p, 0);
    kfree(p);
}
u64 pipe_ino(struct file *f) { return ((struct pipe *)f->priv)->ino; }

static bool can_read(const struct file *f) { return (f->flags & O_ACCMODE) != O_WRONLY; }
static bool can_write(const struct file *f) { return (f->flags & O_ACCMODE) != O_RDONLY; }

/* Moves n bytes at ring offset `at`; the pages exist. */
static void ring_copy(struct pipe *p, u32 at, void *buf, size_t n, bool store)
{
    for (size_t done = 0; done < n;) {
        u32 pos = (at + (u32)done) % PIPE_SIZE;
        size_t part = MIN(n - done, (size_t)(PAGE_SIZE - pos % PAGE_SIZE));
        char *data = (char *)page_address(p->pages[pos / PAGE_SIZE]) + pos % PAGE_SIZE;
        if (store) memcpy(data, (char *)buf + done, part);
        else memcpy((char *)buf + done, data, part);
        done += part;
    }
}
static bool ring_reserve(struct pipe *p, size_t n)
{
    u32 tail = p->head + p->count;
    for (u32 at = tail / PAGE_SIZE; at <= (tail + n - 1) / PAGE_SIZE; at++) {
        struct page **slot = &p->pages[at % PIPE_PAGES];
        if (!*slot && !(*slot = page_alloc(0, 0))) return false;
    }
    return true;
}

static ssize_t pipe_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    struct pipe *p = f->priv;
    if (!n) return 0;
    while (!p->count) {
        if (!p->writers) return 0;
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        int err = wait_event_interruptible(&p->wait, p->count || !p->writers);
        if (err) return err;
    }
    n = MIN(n, (size_t)p->count);
    ring_copy(p, p->head, buf, n, false);
    p->head = (p->head + (u32)n) % PIPE_SIZE;
    p->count -= (u32)n;
    if (!p->count) {
        p->head = 0;
        free_pages(p, 1);
    }
    waitq_wake_all(&p->wait);
    return (ssize_t)n;
}
static ssize_t pipe_write(struct file *f, const void *buf, size_t n, u64 *pos)
{
    struct pipe *p = f->priv;
    bool nonblock = f->flags & O_NONBLOCK;
    size_t done = 0;
    int err = 0;
    while (done < n) {
        if (!p->readers) {
            signal_send_thread(current, SIGPIPE);
            err = -EPIPE;
            break;
        }
        /* Small writes go in completely or not at all.  A blocked large one
         * waits for a decent piece instead of dribbling bytes. */
        size_t left = n - done, need = MIN(left, (size_t)PIPE_BUF);
        if (nonblock && n > PIPE_BUF) need = 1;
        if (PIPE_SIZE - p->count < need) {
            err = nonblock ? -EAGAIN
                           : wait_event_interruptible(&p->wait, !p->readers ||
                                                      PIPE_SIZE - p->count >= need);
            if (err) break;
            continue;
        }
        size_t part = MIN(left, (size_t)(PIPE_SIZE - p->count));
        if (!ring_reserve(p, part)) {
            part = MIN(need, part);
            if (!ring_reserve(p, part)) {
                err = -ENOMEM;
                break;
            }
        }
        ring_copy(p, p->head + p->count, (char *)buf + done, part, true);
        p->count += (u32)part;
        done += part;
        waitq_wake_all(&p->wait);
    }
    return done ? (ssize_t)done : err;
}
static u32 pipe_poll(struct file *f, struct poll_table *pt)
{
    struct pipe *p = f->priv;
    u32 events = 0;
    poll_wait(f, &p->wait, pt);
    if (can_read(f)) {
        if (p->count) events |= POLLIN;
        /* A FIFO nobody has opened for writing yet is merely quiet. */
        if (!p->writers && (!f->vnode || p->writer_opens)) events |= POLLHUP;
    }
    if (can_write(f)) {
        if (!p->readers) events |= POLLERR;
        if (PIPE_SIZE - p->count >= PIPE_BUF) events |= POLLOUT;
    }
    return events;
}
static long pipe_ioctl(struct file *f, u32 cmd, uintptr_t arg)
{
    struct pipe *p = f->priv;
    return cmd == FIONREAD ? put_user((int)p->count, (int __user *)arg) : -ENOTTY;
}
static void leave(struct file *f)
{
    struct pipe *p = f->priv;
    if (can_read(f)) p->readers--;
    if (can_write(f)) p->writers--;
    waitq_wake_all(&p->wait);
    if (p->readers || p->writers) return;
    if (f->vnode) VI(f->vnode)->pipe = NULL;
    pipe_free(p);
}
const struct file_ops pipe_ops = {
    .release = leave,
    .read = pipe_read,
    .write = pipe_write,
    .poll = pipe_poll,
    .ioctl = pipe_ioctl,
    .nonseekable = true,
};

/* Opening a FIFO waits for the other side, except read-write or O_NONBLOCK. */
static int fifo_open(struct vnode *vn, struct file *f)
{
    struct pipe *p = VI(vn)->pipe;
    if (!p && !(p = VI(vn)->pipe = pipe_new())) return -ENOMEM;
    int err = 0;
    f->priv = p;
    if (can_read(f)) p->readers++, p->reader_opens++;
    if (can_write(f)) p->writers++, p->writer_opens++;
    waitq_wake_all(&p->wait);
    bool nonblock = f->flags & O_NONBLOCK;
    if (!can_write(f) && !p->writers && !nonblock) {
        /* The counter also catches a writer that came and went meanwhile. */
        u32 seen = p->writer_opens;
        err = wait_event_interruptible(&p->wait, p->writer_opens != seen);
    } else if (!can_read(f) && !p->readers) {
        u32 seen = p->reader_opens;
        err = nonblock ? -ENXIO : wait_event_interruptible(&p->wait, p->reader_opens != seen);
    }
    if (err) leave(f);
    return err;
}
const struct file_ops fifo_ops = {
    .open = fifo_open,
    .release = leave,
    .read = pipe_read,
    .write = pipe_write,
    .poll = pipe_poll,
    .ioctl = pipe_ioctl,
    .nonseekable = true,
};

int pipe_create(struct file *out[2], u32 flags)
{
    struct pipe *p = pipe_new();
    if (!p) return -ENOMEM;
    p->readers = p->writers = 1;
    out[0] = file_alloc(&pipe_ops, p, O_RDONLY | (flags & O_NONBLOCK));
    out[1] = file_alloc(&pipe_ops, p, O_WRONLY | (flags & O_NONBLOCK));
    if (!IS_ERR(out[0]) && !IS_ERR(out[1])) return 0;
    for (int i = 0; i < 2; i++)
        if (!IS_ERR(out[i])) kfree(out[i]);
    pipe_free(p);
    return -ENOMEM;
}
SYSCALL2(pipe2, int __user *, ufds, u32, flags)
{
    struct file *f[2];
    int fds[2];
    if (flags & ~(u32)(O_CLOEXEC | O_NONBLOCK)) return -EINVAL;
    int err = pipe_create(f, flags);
    if (err) return err;
    fds[0] = fd_install(current_proc->files, f[0], 0, flags & O_CLOEXEC);
    fds[1] = fds[0] < 0 ? fds[0] : fd_install(current_proc->files, f[1], 0, flags & O_CLOEXEC);
    if (fds[1] < 0) {
        if (fds[0] < 0) file_put(f[0]);
        else fd_close(fds[0]);
        file_put(f[1]);
        return fds[1];
    }
    err = copy_to_user(ufds, fds, sizeof(fds));
    if (err) {
        fd_close(fds[0]);
        fd_close(fds[1]);
    }
    return err;
}
