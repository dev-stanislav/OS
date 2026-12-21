/* Dentry cache: names, including names known to be absent.
 *
 * A dentry holds references on its vnode and its parent.  When its own count
 * drops to zero it stays hashed on the LRU list until the cache is too big,
 * memory runs out or its mount goes away.  A dropped dentry (deleted name) is
 * unhashed and disappears with its last user. */
#include "internal.h"

#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/string.h>

#define DHASH_SIZE 1024
#define LRU_MAX 8192            /* unused dentries kept without pressure */
static list_t dhash[DHASH_SIZE];
static list_t lru = LIST_INIT(lru);
static size_t lru_count, dentry_count;

size_t dcache_count(void) { return dentry_count; }
size_t dcache_unused(void) { return lru_count; }

u32 name_hash(const char *name, size_t len)
{
    u32 h = 2166136261u;
    while (len--) h = (h ^ (u8)*name++) * 16777619u;
    return h;
}
static list_t *bucket(const struct dentry *parent, u32 hash)
{
    if (!dhash[0].next)
        for (unsigned i = 0; i < DHASH_SIZE; i++) list_init(&dhash[i]);
    u32 h = hash ^ (u32)((uintptr_t)parent >> 4) * 0x9e3779b1u;
    return &dhash[(h ^ h >> 15) % DHASH_SIZE];
}

static void lru_remove(struct dentry *d)
{
    if (!list_linked(&d->lru_node)) return;
    list_remove(&d->lru_node);
    lru_count--;
}
struct dentry *dget(struct dentry *d)
{
    if (d->refcount++ == 0) lru_remove(d);
    return d;
}
bool d_is_dropped(const struct dentry *d) { return d->parent != d && !list_linked(&d->hash_node); }

struct dentry *d_alloc(struct dentry *parent, const char *name, size_t len)
{
    struct dentry *d = kzalloc(sizeof(*d));
    char *copy = d ? kmalloc(len + 1) : NULL;
    if (!copy) {
        kfree(d);
        return NULL;
    }
    memcpy(copy, name, len);
    copy[len] = 0;
    d->refcount = 1;
    d->name = copy;
    d->len = (u32)len;
    d->hash = name_hash(name, len);
    list_init(&d->hash_node);
    list_init(&d->lru_node);
    list_init(&d->sibling);
    list_init(&d->children);
    d->parent = parent ? dget(parent) : d;
    if (parent) list_push_back(&parent->children, &d->sibling);
    dentry_count++;
    return d;
}
struct dentry *d_alloc_root(struct vnode *vn)
{
    struct dentry *d = d_alloc(NULL, "", 0);
    if (d) d->vnode = vn;
    return d;
}
void d_add(struct dentry *d, struct vnode *vn)
{
    d->vnode = vn;
    list_push_front(bucket(d->parent, d->hash), &d->hash_node);
}
struct dentry *d_find(struct dentry *parent, const char *name, size_t len)
{
    u32 hash = name_hash(name, len);
    struct dentry *d;
    list_for_each(d, bucket(parent, hash), hash_node)
        if (d->parent == parent && d->hash == hash && d->len == len &&
            !memcmp(d->name, name, len))
            return dget(d);
    return NULL;
}

/* Frees an unused dentry; returns the parent, whose reference passes to the
 * caller (NULL for a root). */
static struct dentry *release(struct dentry *d, void (*put)(struct vnode *))
{
    struct dentry *parent = d->parent != d ? d->parent : NULL;
    struct vnode *vn = d->vnode;
    ASSERT(d->refcount == 0 && list_empty(&d->children) && !d->mounted);
    lru_remove(d);
    list_remove(&d->hash_node);
    list_remove(&d->sibling);
    kfree(d->name);
    kfree(d);
    dentry_count--;
    if (vn) put(vn);
    return parent;
}
/* Drop a reference; free the dentry if nobody wants to cache it. */
static void put_with(struct dentry *d, void (*put)(struct vnode *))
{
    while (d) {
        ASSERT(d->refcount > 0);
        if (--d->refcount) return;
        if (list_linked(&d->hash_node)) {
            list_push_back(&lru, &d->lru_node);
            lru_count++;
            return;
        }
        d = release(d, put);
    }
}
void dput(struct dentry *d)
{
    if (!d) return;
    put_with(d, vnode_put);
    while (lru_count > LRU_MAX) {
        struct dentry *old = list_first(&lru, struct dentry, lru_node);
        put_with(release(old, vnode_put), vnode_put);
    }
}
void d_drop(struct dentry *d)
{
    list_remove(&d->hash_node);
    if (list_linked(&d->lru_node)) put_with(release(d, vnode_put), vnode_put);
}
void d_move(struct dentry *d, struct dentry *parent, char *name, size_t len)
{
    struct dentry *old = d->parent;
    list_remove(&d->hash_node);
    list_remove(&d->sibling);
    kfree(d->name);
    d->name = name;
    d->len = (u32)len;
    d->hash = name_hash(name, len);
    d->parent = dget(parent);
    list_push_back(&parent->children, &d->sibling);
    list_push_front(bucket(parent, d->hash), &d->hash_node);
    dput(old);
}
void d_drop_if(bool (*match)(struct dentry *d, void *arg), void *arg)
{
    struct dentry *d;
    bucket(NULL, 0);
    for (unsigned i = 0; i < DHASH_SIZE; i++) {
    again:
        list_for_each(d, &dhash[i], hash_node)
            if (match(d, arg)) {
                d_drop(d);      /* may free neighbours too: start over */
                goto again;
            }
    }
}

static bool belongs_to(const struct dentry *d, const struct mount *mnt)
{
    const struct vnode *vn = d->vnode ? d->vnode : d->parent->vnode;
    return vn && vn->mnt == mnt;
}
void d_prune_mount(struct mount *mnt)
{
    struct dentry *d;
again:
    list_for_each(d, &lru, lru_node)
        if (belongs_to(d, mnt)) {
            put_with(release(d, vnode_put), vnode_put);
            goto again;         /* eviction may have slept */
        }
}

/* Called by the page allocator, possibly from deep inside another subsystem:
 * never sleeps.  Returns an estimate of the pages given back. */
size_t dcache_shrink(size_t want_pages)
{
    size_t bytes = 0;
    if (!irqs_enabled()) return 0;
    while (!list_empty(&lru) && bytes / PAGE_SIZE < want_pages) {
        struct dentry *d = list_first(&lru, struct dentry, lru_node);
        bytes += sizeof(*d) + 16 + (d->vnode ? sizeof(struct vnode_int) + 128 : 0);
        put_with(release(d, vnode_put_later), vnode_put_later);
    }
    return bytes / PAGE_SIZE;
}
static int dcache_init(void)
{
    mm_register_shrinker(dcache_shrink);
    return 0;
}
INITCALL_FS(dcache_init);
