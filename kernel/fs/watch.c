/* fs_watch(2) change notification and flock(2) advisory locks.
 *
 * A watch references only the vnode, not the mount: it reports the umount as
 * FSW_DELETE instead of preventing it (a file manager may watch a volume). */
#include "internal.h"

#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/syscall.h>

#define EVENTS_MAX 256          /* queued per watch before FSW_OVERFLOW */

struct event {
    struct list_node node;
    u32 mask, len;
    char name[];
};
struct watch {
    struct list_node node;      /* vnode->watches */
    struct list_node all_node;
    struct vnode *vnode;        /* NULL after umount */
    list_t events;
    u32 count, interest;
    bool overflow;
    struct waitq wait;
};
static u32 watch_total;         /* lets the common case return quickly */

static void push_event(struct watch *w, u32 mask, const char *name, size_t len)
{
    if (!list_empty(&w->events)) {      /* merge repeated modifications */
        struct event *last = list_last(&w->events, struct event, node);
        if (last->mask == mask && last->len == len && (mask & (FSW_MODIFY | FSW_ATTRIB)) &&
            !memcmp(last->name, name, len))
            return;
    }
    struct event *e = w->count < EVENTS_MAX && !w->overflow ? kmalloc(sizeof(*e) + len) : NULL;
    if (!e) {
        w->overflow = true;
    } else {
        e->mask = mask;
        e->len = (u32)len;
        memcpy(e->name, name, len);
        list_push_back(&w->events, &e->node);
        w->count++;
    }
    waitq_wake_all(&w->wait);
}
void vfs_notify(struct vnode *vn, u32 mask, const char *name, size_t len)
{
    struct watch *w;
    if (!watch_total) return;
    list_for_each(w, &vn->watches, node)
        if (mask & w->interest) push_event(w, mask, name, len);
}
void notify_dentry(struct dentry *d, u32 mask)
{
    if (!watch_total || !d || !d->vnode) return;
    vfs_notify(d->vnode, mask, "", 0);
    if (d->parent != d && !d_is_dropped(d)) vfs_notify(d->parent->vnode, mask, d->name, d->len);
}
u32 watch_refs(const struct vnode *vn)
{
    u32 n = 0;
    for (const struct list_node *p = vn->watches.next; p != &vn->watches; p = p->next) n++;
    return n;
}
static void detach(struct watch *w)
{
    struct vnode *vn = w->vnode;
    list_remove(&w->node);
    w->vnode = NULL;
    vnode_put(vn);
}

/* Called once umount is certain: tell and release every watch on the mount. */
static list_t all_watches = LIST_INIT(all_watches);
void watch_detach_mount(struct mount *mnt)
{
    struct watch *w;
again:
    list_for_each(w, &all_watches, all_node)
        if (w->vnode && w->vnode->mnt == mnt) {
            push_event(w, FSW_DELETE, "", 0);
            detach(w);          /* may evict and sleep */
            goto again;
        }
}

static void watch_release(struct file *f)
{
    struct watch *w = f->priv;
    while (!list_empty(&w->events))
        kfree(list_entry(list_pop_front(&w->events), struct event, node));
    if (w->vnode) detach(w);
    list_remove(&w->all_node);
    kfree(w);
    watch_total--;
}
static ssize_t watch_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    struct watch *w = f->priv;
    struct fs_event *out = buf;
    size_t done = 0;
    if (n < sizeof(*out)) return -EINVAL;
    if (list_empty(&w->events) && !w->overflow) {
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        int err = wait_event_interruptible(&w->wait, !list_empty(&w->events) || w->overflow);
        if (err) return err;
    }
    for (; done + sizeof(*out) <= n; done += sizeof(*out), out++) {
        if (list_empty(&w->events)) {
            if (!w->overflow) break;
            memset(out, 0, sizeof(*out));
            out->mask = FSW_OVERFLOW;
            w->overflow = false;
            continue;
        }
        struct event *e = list_entry(list_pop_front(&w->events), struct event, node);
        w->count--;
        memset(out, 0, sizeof(*out));
        out->mask = e->mask;
        out->name_len = e->len;
        memcpy(out->name, e->name, e->len);
        kfree(e);
    }
    return (ssize_t)done;
}
static u32 watch_poll(struct file *f, struct poll_table *pt)
{
    struct watch *w = f->priv;
    poll_wait(f, &w->wait, pt);
    return !list_empty(&w->events) || w->overflow ? POLLIN : 0;
}
static const struct file_ops watch_ops = {
    .release = watch_release,
    .read = watch_read,
    .poll = watch_poll,
    .nonseekable = true,
};

SYSCALL2(fs_watch, const char __user *, upath, u32, flags)
{
    struct path p;
    /* minios_fs_watch takes an event mask. A flags-only call retains the
     * original all-events behaviour, including for old CLI binaries. */
    const u32 events = FSW_CREATE | FSW_DELETE | FSW_MODIFY | FSW_ATTRIB | FSW_RENAME;
    if (flags & ~(events | O_CLOEXEC | O_NONBLOCK)) return -EINVAL;
    char *path = path_from_user(upath);
    if (IS_ERR(path)) return PTR_ERR(path);
    int err = path_lookup(path, LOOKUP_FOLLOW, &p);
    kfree(path);
    if (err) return err;
    struct watch *w = NULL;
    struct file *f = ERR_PTR(vfs_permission(p.dentry->vnode, R_OK));
    if (!f) {
        w = kzalloc(sizeof(*w));
        f = w ? file_alloc(&watch_ops, w, O_RDONLY | (flags & O_NONBLOCK)) : ERR_PTR(-ENOMEM);
    }
    if (IS_ERR(f)) {
        kfree(w);
        path_put(&p);
        return PTR_ERR(f);
    }
    w->interest = (flags & events) ? (flags & events) : events;
    waitq_init(&w->wait);
    list_init(&w->events);
    w->vnode = p.dentry->vnode;
    vnode_get(w->vnode);
    list_push_back(&w->vnode->watches, &w->node);
    list_push_back(&all_watches, &w->all_node);
    watch_total++;
    path_put(&p);
    int fd = fd_install(current_proc->files, f, 0, flags & O_CLOEXEC);
    if (fd < 0) file_put(f);
    return fd;
}

/* --- flock: locks belong to the open file, not to the process --------------------- */
struct flock {
    struct list_node node;
    struct file *file;
    int type;                   /* LOCK_SH or LOCK_EX */
};
static struct flock *held_by(struct vnode_int *vi, const struct file *f)
{
    struct flock *l;
    list_for_each(l, &vi->flocks, node)
        if (l->file == f) return l;
    return NULL;
}
static bool conflicts(struct vnode_int *vi, const struct file *f, int type)
{
    struct flock *l;
    list_for_each(l, &vi->flocks, node)
        if (l->file != f && (type == LOCK_EX || l->type == LOCK_EX)) return true;
    return false;
}
void flock_release(struct file *f)
{
    struct vnode_int *vi = VI(f->vnode);
    struct flock *l = held_by(vi, f);
    if (!l) return;
    list_remove(&l->node);
    kfree(l);
    waitq_wake_all(&vi->flock_wait);
}
int vfs_flock(struct file *f, int op)
{
    bool nonblock = op & LOCK_NB;
    op &= ~LOCK_NB;
    if (!f->vnode || (op != LOCK_SH && op != LOCK_EX && op != LOCK_UN)) return -EINVAL;
    struct vnode_int *vi = VI(f->vnode);
    if (op == LOCK_UN) {
        flock_release(f);
        return 0;
    }
    struct flock *l = held_by(vi, f);
    if (l && l->type == op) return 0;
    /* A conversion gives the old lock up first, as everywhere: two shared
     * holders upgrading at the same time would otherwise deadlock. */
    flock_release(f);
    if (conflicts(vi, f, op)) {
        if (nonblock) return -EWOULDBLOCK;
        int err = wait_event_interruptible(&vi->flock_wait, !conflicts(vi, f, op));
        if (err) return err;
    }
    l = held_by(vi, f);         /* a thread sharing the file may have come first */
    if (!l) {
        l = kzalloc(sizeof(*l));
        if (!l) return -ENOLCK;
        l->file = f;
        list_push_back(&vi->flocks, &l->node);
    }
    l->type = op;
    waitq_wake_all(&vi->flock_wait);
    return 0;
}
