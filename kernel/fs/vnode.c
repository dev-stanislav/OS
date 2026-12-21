/* Vnodes: the in-memory objects behind names.  A vnode lives as long as
 * something references it; unused dentries do, so they are the real cache. */
#include "internal.h"

#include <kernel/log.h>
#include <kernel/string.h>

#define VHASH_SIZE 1024
static list_t vhash[VHASH_SIZE];
static struct waitq state_wait = WAITQ_INIT(state_wait);
static list_t reap_list = LIST_INIT(reap_list);

static list_t *bucket(const struct mount *mnt, u64 ino)
{
    if (!vhash[0].next)
        for (unsigned i = 0; i < VHASH_SIZE; i++) list_init(&vhash[i]);
    u32 h = (u32)ino ^ (u32)(ino >> 32) ^ mnt->id * 0x9e3779b1u;
    return &vhash[(h ^ h >> 13) % VHASH_SIZE];
}
static struct vnode_int *find(const struct mount *mnt, u64 ino)
{
    struct vnode_int *vi;
    list_for_each(vi, bucket(mnt, ino), v.hash_node)
        if (vi->v.mnt == mnt && vi->v.ino == ino) return vi;
    return NULL;
}
static bool in_transition(const struct mount *mnt, u64 ino)
{
    struct vnode_int *vi = find(mnt, ino);
    return vi && (vi->filling || vi->evicting);
}

struct vnode *vnode_get_or_new(struct mount *mnt, u64 ino, bool *is_new)
{
    struct vnode_int *vi;
    *is_new = false;
    while ((vi = find(mnt, ino))) {
        if (!vi->filling && !vi->evicting) {
            vi->v.refcount++;
            return &vi->v;
        }
        /* The driver is still reading or writing back the object. */
        wait_event(&state_wait, !in_transition(mnt, ino));
    }
    vi = kzalloc(sizeof(*vi));
    if (!vi) return ERR_PTR(-ENOMEM);
    vi->filling = true;
    vi->v.refcount = 1;
    vi->v.mnt = mnt;
    vi->v.ino = ino;
    mutex_init(&vi->v.lock);
    list_init(&vi->v.watches);
    list_init(&vi->flocks);
    waitq_init(&vi->flock_wait);
    list_init(&vi->reap_node);
    list_push_front(bucket(mnt, ino), &vi->v.hash_node);
    *is_new = true;
    return &vi->v;
}
void vnode_ready(struct vnode *vn)
{
    VI(vn)->filling = false;
    waitq_wake_all(&state_wait);
}
static void destroy(struct vnode_int *vi)
{
    ASSERT(list_empty(&vi->v.watches) && list_empty(&vi->flocks) && !vi->pipe);
    list_remove(&vi->v.hash_node);
    waitq_wake_all(&state_wait);
    kfree(vi);
}
void vnode_abort(struct vnode *vn) { destroy(VI(vn)); }

void vnode_get(struct vnode *vn) { vn->refcount++; }
void vnode_put(struct vnode *vn)
{
    if (!vn) return;
    ASSERT(vn->refcount > 0);
    if (--vn->refcount) return;
    /* Eviction may block on I/O.  Lookups of the same object wait for it, so
     * they never read a stale copy from disk. */
    VI(vn)->evicting = true;
    if (vn->ops && vn->ops->evict) vn->ops->evict(vn);
    destroy(VI(vn));
}

/* The shrinker runs inside kmalloc() and must not sleep in evict(). */
void vnode_reap(void)
{
    while (!list_empty(&reap_list)) {
        struct vnode_int *vi =
            list_entry(list_pop_front(&reap_list), struct vnode_int, reap_node);
        vnode_put(&vi->v);
    }
}
static void reap_work_fn(struct work *work) { vnode_reap(); }
static struct work reap_work = {LIST_INIT(reap_work.node), reap_work_fn};
void vnode_put_later(struct vnode *vn)
{
    if (vn->refcount > 1) {
        vn->refcount--;
        return;
    }
    list_push_back(&reap_list, &VI(vn)->reap_node);
    work_queue(&reap_work);
}

static bool mount_evicting(const struct mount *mnt)
{
    struct vnode_int *vi;
    for (unsigned i = 0; i < VHASH_SIZE; i++)
        list_for_each(vi, &vhash[i], v.hash_node)
            if (vi->v.mnt == mnt && vi->evicting) return true;
    return false;
}
bool vnode_mount_idle(struct mount *mnt)
{
    struct vnode_int *vi;
    wait_event(&state_wait, !mount_evicting(mnt));
    for (unsigned i = 0; i < VHASH_SIZE; i++)
        list_for_each(vi, &vhash[i], v.hash_node) {
            if (vi->v.mnt != mnt) continue;
            u32 own = &vi->v == mnt->root->vnode ? 1 : 0;
            if (vi->v.refcount != own + watch_refs(&vi->v)) return false;
        }
    return true;
}
