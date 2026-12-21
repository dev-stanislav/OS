/* Pipes, FIFOs and local sockets between kernel threads.  The system call
 * layer above them is covered by tests/host/ipc. */
#include "../fs/test_util.h"

#include <kernel/sched.h>
#include <kernel/socket.h>

/* A writer sends a byte sequence, readers check what they get. */
#define STREAM_BYTES 300000u
static u8 pattern(u32 i) { return (u8)(i * 7 + (i >> 8)); }

struct job {
    struct file *file;
    u32 total;                  /* bytes to send, or bytes received */
    u32 step;
    int error;
    bool done;
    struct waitq *wait;
};
static void stream_writer(void *arg)
{
    struct job *j = arg;
    u8 *buf = kmalloc(j->step);
    for (u32 at = 0; buf && at < j->total;) {
        u32 n = MIN(j->step, j->total - at);
        for (u32 i = 0; i < n; i++) buf[i] = pattern(at + i);
        for (u32 off = 0; off < n;) {
            ssize_t r = file_write_at(j->file, buf + off, n - off, 0);
            if (r <= 0) {
                j->error = r ? (int)r : -EIO;
                goto out;
            }
            off += (u32)r;
        }
        at += n;
    }
out:
    if (!buf) j->error = -ENOMEM;
    kfree(buf);
    file_put(j->file);          /* the reader sees the end */
    j->done = true;
    waitq_wake_all(j->wait);
}
/* Reads until the end with changing sizes; number of bytes, or an error. */
static ssize_t check_stream(struct file *f)
{
    u32 at = 0;
    ssize_t r = -ENOMEM;
    u8 *buf = kmalloc(20000);
    while (buf && (r = file_read_at(f, buf, 1 + at * 13 % 20000, 0)) > 0)
        for (ssize_t i = 0; i < r; i++)
            if (buf[i] != pattern(at++)) {
                kfree(buf);
                return -EILSEQ;
            }
    kfree(buf);
    return r < 0 ? r : (ssize_t)at;
}
static void check_pair(struct file *reader, struct file *writer, u32 step)
{
    struct waitq wait = WAITQ_INIT(wait);
    struct job j = {.file = writer, .total = STREAM_BYTES, .step = step, .wait = &wait};
    KEXPECT(!IS_ERR(kthread_create("writer", stream_writer, &j)));
    ssize_t got = check_stream(reader);
    wait_event(&wait, j.done);
    file_put(reader);
    KEXPECT_EQ(j.error, 0);
    KEXPECT_EQ(got, STREAM_BYTES);
}
KTEST(ipc_pipe_stream)
{
    static const u32 steps[] = {1000, 4096, 4097, 100000};
    for (unsigned i = 0; i < ARRAY_SIZE(steps); i++) {
        struct file *f[2];
        KEXPECT_EQ(pipe_create(f, 0), 0);
        check_pair(f[0], f[1], steps[i]);
    }
}
KTEST(ipc_unix_stream)
{
    static const u32 steps[] = {3, 5000, 100000};
    for (unsigned i = 0; i < ARRAY_SIZE(steps); i++) {
        struct file *a = socket_open(AF_UNIX, SOCK_STREAM, 0);
        struct file *b = socket_open(AF_UNIX, SOCK_STREAM, 0);
        KEXPECT(!IS_ERR(a) && !IS_ERR(b));
        struct socket *s = socket_from_file(a);
        KEXPECT_EQ(s->ops->pair(s, socket_from_file(b)), 0);
        check_pair(a, b, steps[i]);
    }
}

/* Writes of up to PIPE_BUF bytes never mix with those of other writers. */
#define RECORD 500u
#define RECORDS 200u
static void record_writer(void *arg)
{
    struct job *j = arg;
    u8 buf[RECORD];
    memset(buf, (int)j->step, sizeof(buf));
    for (u32 i = 0; i < RECORDS && !j->error; i++) {
        ssize_t r = file_write_at(j->file, buf, sizeof(buf), 0);
        if (r != (ssize_t)sizeof(buf)) j->error = r < 0 ? (int)r : -EIO;
    }
    file_put(j->file);
    j->done = true;
    waitq_wake_all(j->wait);
}
KTEST(ipc_pipe_atomic_writes)
{
    struct waitq wait = WAITQ_INIT(wait);
    struct file *f[2];
    struct job jobs[4];
    u32 seen[4] = {0};
    u8 buf[RECORD];
    bool mixed = false;
    KEXPECT_EQ(pipe_create(f, 0), 0);
    for (u32 i = 0; i < 4; i++) {
        file_get(f[1]);
        jobs[i] = (struct job){.file = f[1], .step = i, .wait = &wait};
        KEXPECT(!IS_ERR(kthread_create("records", record_writer, &jobs[i])));
    }
    file_put(f[1]);
    for (;;) {
        u32 have = 0;
        ssize_t r = 1;
        while (have < RECORD && (r = file_read_at(f[0], buf + have, RECORD - have, 0)) > 0)
            have += (u32)r;
        if (!have) break;
        for (u32 i = 0; i < RECORD; i++) mixed |= buf[i] != buf[0];
        if (buf[0] < 4) seen[buf[0]]++;
    }
    file_put(f[0]);
    for (u32 i = 0; i < 4; i++) {
        wait_event(&wait, jobs[i].done);
        KEXPECT_EQ(jobs[i].error, 0);
        KEXPECT_EQ(seen[i], RECORDS);
    }
    KEXPECT(!mixed);
}

static void fifo_writer(void *arg)
{
    struct job *j = arg;
    struct file *f = file_open("/kt/fifo", O_WRONLY, 0);
    if (IS_ERR(f)) {
        j->error = (int)PTR_ERR(f);
    } else {
        if (file_write_at(f, "through", 7, 0) != 7) j->error = -EIO;
        file_put(f);
    }
    j->done = true;
    waitq_wake_all(j->wait);
}
KTEST(ipc_fifo)
{
    struct waitq wait = WAITQ_INIT(wait);
    struct job j = {.wait = &wait};
    char buf[16];
    KEXPECT_EQ(kt_enter(), 0);
    KEXPECT_EQ(vfs_mknod("fifo", S_IFIFO | 0600, 0), 0);
    KEXPECT_EQ(kt_open("fifo", O_WRONLY | O_NONBLOCK), -ENXIO);
    KEXPECT(!IS_ERR(kthread_create("fifo", fifo_writer, &j)));
    struct file *r = file_open("fifo", O_RDONLY, 0);    /* waits for the writer */
    KEXPECT(!IS_ERR(r));
    KEXPECT_EQ(file_read_at(r, buf, sizeof(buf), 0), 7);
    KEXPECT(!memcmp(buf, "through", 7));
    KEXPECT_EQ(file_read_at(r, buf, sizeof(buf), 0), 0);
    wait_event(&wait, j.done);
    KEXPECT_EQ(j.error, 0);
    /* Non-blocking readers may come first; hang-up only after a writer. */
    file_put(r);
    r = file_open("fifo", O_RDONLY | O_NONBLOCK, 0);
    KEXPECT(!IS_ERR(r));
    KEXPECT_EQ(file_poll(r, NULL), 0);
    struct file *w = file_open("fifo", O_WRONLY | O_NONBLOCK, 0);
    KEXPECT(!IS_ERR(w));
    KEXPECT_EQ(file_poll(w, NULL), POLLOUT);
    KEXPECT_EQ(file_read_at(r, buf, sizeof(buf), 0), -EAGAIN);
    KEXPECT_EQ(file_write_at(w, "x", 1, 0), 1);
    file_put(w);
    KEXPECT_EQ(file_poll(r, NULL), POLLIN | POLLHUP);
    KEXPECT_EQ(file_read_at(r, buf, sizeof(buf), 0), 1);
    file_put(r);
    KEXPECT_EQ(vfs_unlink("fifo"), 0);
    KEXPECT_EQ(kt_leave(), 0);
}

/* An open file travels through a socket and survives its sender. */
KTEST(ipc_unix_pass_file)
{
    struct file *a = socket_open(AF_UNIX, SOCK_SEQPACKET, 0);
    struct file *b = socket_open(AF_UNIX, SOCK_SEQPACKET, 0);
    struct file *p[2];
    char buf[8] = {0};
    KEXPECT(!IS_ERR(a) && !IS_ERR(b));
    struct socket *sa = socket_from_file(a), *sb = socket_from_file(b);
    KEXPECT_EQ(sa->ops->pair(sa, sb), 0);
    KEXPECT_EQ(pipe_create(p, 0), 0);
    struct kmsg *msg = kzalloc(sizeof(*msg));
    KEXPECT(msg);
    msg->buf = "fd";
    msg->len = 2;
    msg->files[0] = p[0];
    msg->nfiles = 1;
    KEXPECT_EQ(sa->ops->sendmsg(sa, msg, 0), 2);
    KEXPECT_EQ(msg->nfiles, 0);                 /* the queue owns it now */
    KEXPECT_EQ(file_write_at(p[1], "ok", 2, 0), 2);
    file_put(p[1]);
    file_put(a);                                /* delivered data survives */
    memset(msg, 0, sizeof(*msg));
    msg->buf = buf;
    msg->len = sizeof(buf);
    KEXPECT_EQ(sb->ops->recvmsg(sb, msg, 0), 2);
    KEXPECT_EQ(msg->nfiles, 1);
    KEXPECT_EQ(file_read_at(msg->files[0], buf, sizeof(buf), 0), 2);
    KEXPECT(!memcmp(buf, "ok", 2));
    file_put(msg->files[0]);
    msg->nfiles = 0;
    KEXPECT_EQ(sb->ops->recvmsg(sb, msg, 0), 0);
    kfree(msg);
    file_put(b);
}
