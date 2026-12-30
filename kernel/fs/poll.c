/* poll(2): sleep on any number of files at once. */
#include "internal.h"

#include <kernel/string.h>
#include <kernel/syscall.h>

/* Wait entries are allocated in blocks that never move while linked. */
#define POLL_FAST 8
struct poll_block {
    struct poll_block *next;
    unsigned used, size;
    struct wait_entry entries[];
};
struct poll_table {
    struct wait_entry fast[POLL_FAST];
    unsigned nfast;
    struct poll_block *blocks;
    int error;
    int (*attach)(void *, struct waitq *);
    void *context;
};

int poll_subscribe(struct file *f, int (*attach)(void *, struct waitq *), void *context)
{
    struct poll_table pt = {.attach = attach, .context = context};
    file_poll(f, &pt);
    return pt.error;
}

void poll_wait(struct file *f, struct waitq *q, struct poll_table *pt)
{
    struct wait_entry *e;
    if (!pt || pt->error) return;
    if (pt->attach) {
        pt->error = pt->attach(pt->context, q);
        return;
    }
    if (pt->nfast < POLL_FAST) {
        e = &pt->fast[pt->nfast++];
    } else {
        struct poll_block *b = pt->blocks;
        if (!b || b->used == b->size) {
            unsigned size = b ? b->size * 2 : 32;
            b = kmalloc(sizeof(*b) + size * sizeof(b->entries[0]));
            if (!b) {
                pt->error = -ENOMEM;
                return;
            }
            *b = (struct poll_block){pt->blocks, 0, size};
            pt->blocks = b;
        }
        e = &b->entries[b->used++];
    }
    wait_entry_init(e);
    wait_prepare(q, e, true);
}
static void unregister(struct poll_table *pt)
{
    for (unsigned i = 0; i < pt->nfast; i++) wait_finish(&pt->fast[i]);
    pt->nfast = 0;
    while (pt->blocks) {
        struct poll_block *b = pt->blocks;
        for (unsigned i = 0; i < b->used; i++) wait_finish(&b->entries[i]);
        pt->blocks = b->next;
        kfree(b);
    }
}

static int scan(struct pollfd *fds, struct file **files, unsigned n, struct poll_table *pt)
{
    int ready = 0;
    for (unsigned i = 0; i < n; i++) {
        u32 events = 0;
        if (fds[i].fd >= 0) {
            events = files[i] ? file_poll(files[i], ready ? NULL : pt) : POLLNVAL;
            events &= (u32)(u16)fds[i].events | POLLERR | POLLHUP | POLLNVAL;
        }
        fds[i].revents = (short)events;
        ready += events != 0;
    }
    return ready;
}
static int poll_files(struct pollfd *fds, struct file **files, unsigned n, u64 timeout)
{
    struct waitq nobody = WAITQ_INIT(nobody);
    u64 deadline = wait_deadline(timeout);
    struct poll_table pt = {.nfast = 0};
    for (;;) {
        /* Register before looking, so that a wake-up in between is not lost.
         * Registering anew every round lets files switch queues. */
        poll_wait(NULL, &nobody, &pt);
        int result = scan(fds, files, n, &pt);
        if (!result) result = pt.error;
        if (!result && wait_signalled()) result = -EINTR;
        bool done = result || wait_expired(deadline);
        if (!done) schedule_until(deadline);
        unregister(&pt);
        if (done) return result;
    }
}

SYSCALL3(poll, struct pollfd __user *, ufds, unsigned, n, const struct timespec __user *, uts)
{
    struct timespec ts;
    u64 timeout = WAIT_FOREVER;
    if (n > FILES_MAX) return -EINVAL;
    if (uts) {
        if (copy_from_user(&ts, uts, sizeof(ts))) return -EFAULT;
        if (!timespec_valid(&ts)) return -EINVAL;
        if (ts.tv_sec < INT64_MAX / (s64)NSEC_PER_SEC) timeout = (u64)timespec_to_ns(&ts);
    }
    return poll_user(ufds, n, timeout);
}
long poll_user(struct pollfd __user *ufds, unsigned n, u64 timeout)
{
    struct pollfd fast[8], *fds = fast;
    struct file *fast_files[8], **files = fast_files;
    int result = -ENOMEM;
    if (n > FILES_MAX) return -EINVAL;
    if (n > ARRAY_SIZE(fast)) {
        fds = kcalloc(n, sizeof(*fds));
        files = kcalloc(n, sizeof(*files));
        if (!fds || !files) goto out;
    }
    if (copy_from_user(fds, ufds, n * sizeof(*fds))) {
        result = -EFAULT;
        goto out;
    }
    for (unsigned i = 0; i < n; i++) files[i] = fd_get(fds[i].fd);
    result = poll_files(fds, files, n, timeout);
    for (unsigned i = 0; i < n; i++) file_put(files[i]);
    if (result >= 0 && copy_to_user(ufds, fds, n * sizeof(*fds))) result = -EFAULT;
out:
    if (fds != fast) kfree(fds);
    if (files != fast_files) kfree(files);
    return result;
}
