/* POSIX file byte-range locks. Locks belong to the descriptor table and
 * inode, independent of flock. Closing ANY alias drops all of that owner's
 * locks on this inode. The single CPU executes list edits without sleeping. */
#ifdef __x86_64__
#include "internal.h"

#include <kernel/linux64.h>
#include <kernel/mm.h>

enum { READ_LOCK, WRITE_LOCK, UNLOCK };
struct linux_flock {
    s16 type, whence;
    u32 pad;
    s64 start, length;
    int pid, reserved;
};
_Static_assert(sizeof(struct linux_flock) == 32, "x86-64 struct flock");

struct record_lock {
    struct record_lock *next;
    struct files *owner;
    s64 lo, hi; /* inclusive, INT64_MAX for an unbounded lock */
    int pid, type;
};

static int bounds(const struct file *file, const struct linux_flock *in, struct record_lock *r)
{
    u64 base;
    switch (in->whence) {
    case SEEK_SET: base = 0; break;
    case SEEK_CUR: base = file->pos; break;
    case SEEK_END: base = file->vnode->size; break;
    default: return -EINVAL;
    }
    if (base > INT64_MAX || __builtin_add_overflow((s64)base, in->start, &r->lo))
        return -EOVERFLOW;
    if (r->lo < 0) return -EINVAL;
    if (in->length < 0) {
        r->hi = r->lo - 1;
        r->lo += in->length;
        if (r->lo < 0) return -EINVAL;
    } else if (!in->length) r->hi = INT64_MAX;
    else if (__builtin_add_overflow(r->lo, in->length - 1, &r->hi)) return -EOVERFLOW;
    return 0;
}

static struct record_lock *conflict(struct vnode_int *vi, const struct record_lock *r)
{
    struct record_lock *first = NULL;
    for (struct record_lock *l = vi->records; l; l = l->next) {
        if (l->owner == r->owner || l->hi < r->lo || l->lo > r->hi) continue;
        if (l->type == READ_LOCK && r->type == READ_LOCK) continue;
        if (!first || l->lo < first->lo) first = l;
    }
    return first;
}

static void remove_lock(struct record_lock **link)
{
    struct record_lock *old = *link;
    *link = old->next;
    kfree(old);
}

void record_close(struct files *owner, struct vnode *vn)
{
    struct vnode_int *vi = VI(vn);
    struct record_lock **link = &vi->records;
    while (*link) {
        if ((*link)->owner == owner) remove_lock(link);
        else link = &(*link)->next;
    }
    waitq_wake_all(&vi->flock_wait);
}

/* An owner's intervals never overlap. At most one old interval needs a
 * split. Reserve both allocations before modifying any existing locks. */
static int replace(struct vnode_int *vi, struct record_lock r)
{
    bool split = false;
    for (struct record_lock *l = vi->records; l; l = l->next) {
        if (l->owner != r.owner) continue;
        if (l->lo < r.lo && l->hi > r.hi) split = true;
    }
    struct record_lock *extra = split ? kmalloc(sizeof(*extra)) : NULL;
    if (split && !extra) return -ENOMEM;
    struct record_lock *add = r.type == UNLOCK ? NULL : kmalloc(sizeof(*add));
    if (r.type != UNLOCK && !add) {
        kfree(extra);
        return -ENOMEM;
    }
    struct record_lock **link = &vi->records;
    while (*link) {
        struct record_lock *l = *link;
        if (l->owner != r.owner || l->hi < r.lo || l->lo > r.hi) {
            link = &l->next;
            continue;
        }
        if (l->lo < r.lo) {
            if (l->hi > r.hi) {
                *extra = *l;
                extra->lo = r.hi + 1;
                l->next = extra;
            }
            l->hi = r.lo - 1;
        } else if (l->hi > r.hi) l->lo = r.hi + 1;
        else {
            remove_lock(link);
            continue;
        }
        link = &l->next;
    }
    if (add) {
        link = &vi->records;
        while (*link) {
            struct record_lock *l = *link;
            if (l->owner == r.owner && l->type == r.type &&
                (l->lo - 1 == r.hi || r.lo - 1 == l->hi)) {
                r.lo = MIN(l->lo, r.lo);
                r.hi = MAX(l->hi, r.hi);
                remove_lock(link);
            } else link = &l->next;
        }
        *add = r;
        add->next = vi->records;
        vi->records = add;
    }
    waitq_wake_all(&vi->flock_wait);
    return 0;
}

static int operate(struct file *file, int fd, unsigned cmd, struct linux_flock *in,
                   void __user *user)
{
    if (!file->vnode || !S_ISREG(file->vnode->mode)) return -EINVAL;
    if (in->type < READ_LOCK || in->type > UNLOCK) return -EINVAL;
    struct record_lock r = {.owner = current_proc->files, .pid = current_proc->pid, .type = in->type};
    int err = bounds(file, in, &r);
    if (err) return err;
    struct vnode_int *vi = VI(file->vnode);
    if (cmd == 5) {
        if (r.type == UNLOCK) return -EINVAL;
        struct record_lock *l = conflict(vi, &r);
        if (!l) in->type = UNLOCK;
        else {
            in->whence = SEEK_SET;
            in->type = l->type;
            in->start = l->lo;
            in->length = l->hi == INT64_MAX ? 0 : l->hi - l->lo + 1;
            in->pid = l->pid;
        }
        return copy_to_user(user, in, sizeof(*in)) ? -EFAULT : 0;
    }
    u32 mode = file->flags & O_ACCMODE;
    if ((r.type == WRITE_LOCK && mode == O_RDONLY) || (r.type == READ_LOCK && mode == O_WRONLY))
        return -EBADF;
    if (r.type != UNLOCK && conflict(vi, &r)) {
        if (cmd != 7) return -EAGAIN;
        err = wait_event_interruptible(&vi->flock_wait,
                                       r.owner->slots[fd] != file || !conflict(vi, &r));
        if (err) return err;
        if (r.owner->slots[fd] != file) return -EBADF;
    }
    return replace(vi, r);
}

long linux64_record_lock(int fd, unsigned cmd, void __user *user)
{
    struct linux_flock input;
    if (copy_from_user(&input, user, sizeof(input))) return -EFAULT;
    struct file *file = fd_get(fd);
    if (!file) return -EBADF;
    int r = operate(file, fd, cmd, &input, user);
    file_put(file);
    return r;
}
#endif
