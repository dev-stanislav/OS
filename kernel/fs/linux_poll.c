/* Anonymous event counters and readiness sets for the Linux x86-64 ABI.
 * Subjects don't gain a reference from watches. Closing the last duplicate
 * removes subscriptions before the device destroys its wait queues. */
#ifdef __x86_64__
#include "internal.h"

#include <kernel/linux64.h>
#include <kernel/mm.h>
#include <kernel/string.h>

static int install(const struct file_ops *ops, void *state, u32 flags)
{
    struct file *file = file_alloc(ops, state, O_RDWR | (flags & O_NONBLOCK));
    if (IS_ERR(file)) {
        kfree(state);
        return PTR_ERR(file);
    }
    int fd = fd_install(current_proc->files, file, 0, flags & O_CLOEXEC);
    if (fd < 0) file_put(file);
    return fd;
}

struct counter {
    struct waitq wait;
    u64 value;
    bool semaphore;
};

static ssize_t counter_read(struct file *file, void *buf, size_t n, u64 *pos)
{
    struct counter *c = file->priv;
    if (n < sizeof(u64)) return -EINVAL;
    while (!c->value) {
        if (file->flags & O_NONBLOCK) return -EAGAIN;
        if (wait_event_interruptible(&c->wait, c->value)) return -EINTR;
    }
    u64 value = c->semaphore ? 1 : c->value;
    c->value -= value;
    memcpy(buf, &value, sizeof(value));
    waitq_wake_all(&c->wait);
    return sizeof(value);
}

static ssize_t counter_write(struct file *file, const void *buf, size_t n, u64 *pos)
{
    struct counter *c = file->priv;
    u64 value;
    if (n != sizeof(value)) return -EINVAL;
    memcpy(&value, buf, sizeof(value));
    if (value == UINT64_MAX) return -EINVAL;
    while (value >= UINT64_MAX - c->value) {
        if (file->flags & O_NONBLOCK) return -EAGAIN;
        if (wait_event_interruptible(&c->wait, value < UINT64_MAX - c->value)) return -EINTR;
    }
    c->value += value;
    waitq_wake_all(&c->wait);
    return sizeof(value);
}

static u32 counter_poll(struct file *file, struct poll_table *pt)
{
    struct counter *c = file->priv;
    poll_wait(file, &c->wait, pt);
    return (c->value ? POLLIN : 0) | (c->value < UINT64_MAX - 1 ? POLLOUT : 0);
}

static void counter_release(struct file *file) { kfree(file->priv); }

static const struct file_ops counter_ops = {
    .read = counter_read, .write = counter_write, .poll = counter_poll,
    .release = counter_release, .nonseekable = true,
};

long linux64_eventfd(unsigned initial, unsigned flags)
{
    if (flags & ~(u32)(O_NONBLOCK | O_CLOEXEC | 1)) return -EINVAL;
    struct counter *c = kzalloc(sizeof(*c));
    if (!c) return -ENOMEM;
    waitq_init(&c->wait);
    c->value = initial;
    c->semaphore = flags & 1;
    return install(&counter_ops, c, flags);
}

#define EPOLLONESHOT (1u << 30)
#define EPOLLET (1u << 31)
#define EPOLLRDHUP 0x2000

struct linux_event {
    u32 events;
    u64 data;
} __packed;
_Static_assert(sizeof(struct linux_event) == 12, "packed epoll_event");

struct epoll {
    struct waitq wait;
    list_t watches;
    unsigned count;
};
struct subscription {
    struct wait_entry entry;
    struct epoll_item *watch;
    struct subscription *next;
};
struct epoll_item {
    struct epoll *owner;
    struct list_node node;
    struct file *file;
    struct epoll_item *next;
    struct subscription *subscriptions;
    int fd;
    struct linux_event event;
    bool armed, pending;
};

/* No nested epolls. Notification is bounded, allocation-free, and safe to
 * run inside another device's interrupt handler. Re-poll in thread context. */
static void notify(struct wait_entry *entry)
{
    struct epoll_item *item = container_of(entry, struct subscription, entry)->watch;
    item->pending = true;
    waitq_wake_all(&item->owner->wait);
}

static int attach(void *context, struct waitq *q)
{
    struct epoll_item *item = context;
    struct subscription *sub = kzalloc(sizeof(*sub));
    if (!sub) return -ENOMEM;
    sub->entry.notify = notify;
    sub->watch = item;
    sub->next = item->subscriptions;
    item->subscriptions = sub;
    irqflags_t flags = irq_save();
    list_push_back(&q->waiters, &sub->entry.node);
    irq_restore(flags);
    return 0;
}

static void detach(struct epoll_item *item)
{
    while (item->subscriptions) {
        struct subscription *sub = item->subscriptions;
        item->subscriptions = sub->next;
        irqflags_t flags = irq_save();
        list_remove(&sub->entry.node);
        irq_restore(flags);
        kfree(sub);
    }
    struct epoll_item **link = &item->file->watches;
    while (*link != item) link = &(*link)->next;
    *link = item->next;
    list_remove(&item->node);
    item->owner->count--;
    kfree(item);
}

void linux64_unwatch(struct file *file)
{
    while (file->watches) detach(file->watches);
}

static void epoll_release(struct file *file)
{
    struct epoll *ep = file->priv;
    while (ep->count) detach(list_first(&ep->watches, struct epoll_item, node));
    kfree(ep);
}

static u32 ready(struct epoll_item *item, bool consume)
{
    if (!item->armed) return 0;
    if (item->event.events & EPOLLET) {
        irqflags_t flags = irq_save();
        bool pending = item->pending;
        if (consume) item->pending = false;
        irq_restore(flags);
        if (!pending) return 0;
    }
    u32 events = file_poll(item->file, NULL);
    if (events & POLLHUP) events |= EPOLLRDHUP;
    events &= (item->event.events | POLLHUP | POLLERR);
    if (events && consume && (item->event.events & EPOLLONESHOT)) item->armed = false;
    return events;
}

static u32 epoll_poll(struct file *file, struct poll_table *pt)
{
    struct epoll *ep = file->priv;
    poll_wait(file, &ep->wait, pt);
    struct epoll_item *item;
    list_for_each(item, &ep->watches, node)
        if (ready(item, false)) return POLLIN;
    return 0;
}

static const struct file_ops epoll_ops = {
    .release = epoll_release, .poll = epoll_poll, .nonseekable = true,
};

long linux64_epoll_create(unsigned flags)
{
    if (flags & ~(u32)O_CLOEXEC) return -EINVAL;
    struct epoll *ep = kzalloc(sizeof(*ep));
    if (!ep) return -ENOMEM;
    waitq_init(&ep->wait);
    list_init(&ep->watches);
    return install(&epoll_ops, ep, flags);
}

static int update(struct epoll *ep, int op, int fd, struct file *file, struct linux_event event)
{
    if (file->ops == &epoll_ops) return -EINVAL;
    if (!file->ops->poll) return -EPERM;
    struct epoll_item *item = file->watches;
    while (item && (item->owner != ep || item->fd != fd)) item = item->next;
    if (op == 2) {
        if (!item) return -ENOENT;
        detach(item);
        return 0;
    }
    if (op == 1) {
        if (item) return -EEXIST;
        if (ep->count >= FILES_MAX) return -ENOSPC;
        item = kzalloc(sizeof(*item));
        if (!item) return -ENOMEM;
        item->owner = ep;
        item->file = file;
        item->fd = fd;
        item->next = file->watches;
        file->watches = item;
        list_push_back(&ep->watches, &item->node);
        ep->count++;
        int r = poll_subscribe(file, attach, item);
        if (r) {
            detach(item);
            return r;
        }
    } else if (op != 3) return -EINVAL;
    else if (!item) return -ENOENT;
    item->event = event;
    item->armed = item->pending = true;
    waitq_wake_all(&ep->wait);
    return 0;
}

long linux64_epoll_ctl(int epfd, int op, int fd, void __user *event)
{
    struct linux_event ev = {0};
    if (op != 2 && copy_from_user(&ev, event, sizeof(ev))) return -EFAULT;
    struct file *file = fd_get(epfd), *target = fd_get(fd);
    int r = !file || !target ? -EBADF : file->ops != &epoll_ops ? -EINVAL :
            update(file->priv, op, fd, target, ev);
    file_put(file);
    file_put(target);
    return r;
}

/* Rotate scanned entries for fair delivery with small userspace buffers.
 * Copying to a user page can sleep. Finish traversing the set first. */
static int collect(struct epoll *ep, struct linux_event *out, int max, u64 deadline)
{
    struct wait_entry w;
    wait_entry_init(&w);
    for (;;) {
        int n = 0;
        wait_prepare(&ep->wait, &w, true);
        for (unsigned i = ep->count; i && n < max; i--) {
            struct epoll_item *item = list_first(&ep->watches, struct epoll_item, node);
            list_remove(&item->node);
            list_push_back(&ep->watches, &item->node);
            u32 events = ready(item, true);
            if (events) out[n++] = (struct linux_event){events, item->event.data};
        }
        if (!n && wait_signalled()) n = -EINTR;
        bool done = n || wait_expired(deadline);
        if (!done) schedule_until(deadline);
        wait_finish(&w);
        if (done) return n;
    }
}

long linux64_epoll_wait(int epfd, void __user *events, int max, int timeout)
{
    if (max < 1 || max > (int)(INT32_MAX / sizeof(struct linux_event))) return -EINVAL;
    max = MIN(max, FILES_MAX);
    if (!access_ok(events, max * sizeof(struct linux_event))) return -EFAULT;
    struct file *file = fd_get(epfd);
    if (!file) return -EBADF;
    long n = -EINVAL;
    if (file->ops == &epoll_ops) {
        struct linux_event local[16];
        struct linux_event *out = max <= 16 ? local : kcalloc(max, sizeof(*out));
        if (out) {
            u64 ns = timeout < 0 ? WAIT_FOREVER : (u64)timeout * NSEC_PER_MSEC;
            n = collect(file->priv, out, max, wait_deadline(ns));
            if (n > 0 && copy_to_user(events, out, (size_t)n * sizeof(*out))) n = -EFAULT;
            if (out != local) kfree(out);
        } else n = -ENOMEM;
    }
    file_put(file);
    return n;
}
#endif
