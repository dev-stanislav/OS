/* Descriptor tables. */
#include "internal.h"

#include <kernel/log.h>
#include <kernel/string.h>

#define FILES_INITIAL 16

static struct files *alloc_table(u32 capacity)
{
    struct files *t = kzalloc(sizeof(*t));
    if (!t) return NULL;
    t->refcount = 1;
    t->capacity = capacity;
    t->slots = kcalloc(capacity, sizeof(*t->slots));
    t->cloexec = kzalloc(capacity);
    if (t->slots && t->cloexec) return t;
    kfree(t->slots);
    kfree(t->cloexec);
    kfree(t);
    return NULL;
}
struct files *files_create(void) { return alloc_table(FILES_INITIAL); }
struct files *files_clone(struct files *src)
{
    struct files *t = alloc_table(src->capacity);
    if (!t) return NULL;
    for (u32 i = 0; i < src->capacity; i++) {
        if (!src->slots[i]) continue;
        t->slots[i] = src->slots[i];
        t->cloexec[i] = src->cloexec[i];
        file_get(t->slots[i]);
    }
    return t;
}
static void close_slot(struct files *t, struct file *f)
{
#ifdef __x86_64__
    if (f && f->vnode && VI(f->vnode)->records) record_close(t, f->vnode);
#endif
    file_put(f);
}
void files_put(struct files *t)
{
    if (!t) return;
    ASSERT(t->refcount > 0);
    if (--t->refcount) return;
    for (u32 i = 0; i < t->capacity; i++) close_slot(t, t->slots[i]);
    kfree(t->slots);
    kfree(t->cloexec);
    kfree(t);
}
u32 files_count(struct files *t)
{
    u32 n = 0;
    for (u32 i = 0; i < t->capacity; i++) n += t->slots[i] != NULL;
    return n;
}
static int grow(struct files *t, u32 need)
{
    u32 capacity = t->capacity;
    while (capacity < need) capacity *= 2;
    capacity = MIN(capacity, (u32)FILES_MAX);
    if (capacity <= t->capacity) return 0;
    struct file **slots = kcalloc(capacity, sizeof(*slots));
    u8 *cloexec = kzalloc(capacity);
    if (!slots || !cloexec) {
        kfree(slots);
        kfree(cloexec);
        return -ENOMEM;
    }
    memcpy(slots, t->slots, t->capacity * sizeof(*slots));
    memcpy(cloexec, t->cloexec, t->capacity);
    kfree(t->slots);
    kfree(t->cloexec);
    t->slots = slots;
    t->cloexec = cloexec;
    t->capacity = capacity;
    return 0;
}

int fd_install(struct files *t, struct file *f, int min, bool cloexec)
{
    if (min < 0 || min >= FILES_MAX) return -EINVAL;
    u32 fd = (u32)min;
    while (fd < t->capacity && t->slots[fd]) fd++;
    if (fd >= FILES_MAX) return -EMFILE;
    int err = grow(t, fd + 1);
    if (err) return err;
    t->slots[fd] = f;
    t->cloexec[fd] = cloexec;
    return (int)fd;
}
int fd_install_at(struct files *t, struct file *f, int fd, bool cloexec)
{
    if (fd < 0 || fd >= FILES_MAX) return -EBADF;
    int err = grow(t, (u32)fd + 1);
    if (err) return err;
    struct file *old = t->slots[fd];
    t->slots[fd] = f;
    t->cloexec[fd] = cloexec;
    close_slot(t, old);
    return fd;
}
struct file *fd_get(int fd)
{
    struct files *t = current_proc->files;
    if (!t || fd < 0 || (u32)fd >= t->capacity || !t->slots[fd]) return NULL;
    file_get(t->slots[fd]);
    return t->slots[fd];
}
int fd_close(int fd)
{
    struct files *t = current_proc->files;
    if (!t || fd < 0 || (u32)fd >= t->capacity || !t->slots[fd]) return -EBADF;
    struct file *f = t->slots[fd];
    t->slots[fd] = NULL;
    close_slot(t, f);
    return 0;
}
void files_close_on_exec(struct files *t)
{
    for (u32 i = 0; i < t->capacity; i++) {
        struct file *f = t->slots[i];
        if (!f || !t->cloexec[i]) continue;
        t->slots[i] = NULL;
        close_slot(t, f);
    }
}
