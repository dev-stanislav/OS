/* Shared memory descriptors: an anonymous vm_object with a byte size.  They
 * are passed between processes over AF_UNIX sockets or by inheritance. */
#include "../fs/internal.h"

#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/syscall.h>
#include <kernel/vm.h>

struct shm {
    struct vm_object *obj;
    u64 size, ino;
};

u64 shm_size(struct file *f) { return f->ops == &shm_ops ? ((struct shm *)f->priv)->size : 0; }
u64 shm_ino(struct file *f) { return ((struct shm *)f->priv)->ino; }

/* More than the machine has can never be filled. */
static int check_size(u64 size)
{
    struct mm_stats mm;
    mm_get_stats(&mm);
    return size > mm.total_pages * PAGE_SIZE || size > SIZE_MAX - PAGE_SIZE ? -ENOMEM : 0;
}
static void shm_release(struct file *f)
{
    struct shm *s = f->priv;
    vm_object_put(s->obj);
    kfree(s);
}
static ssize_t shm_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    struct shm *s = f->priv;
    if (*pos >= s->size) return 0;
    n = (size_t)MIN((u64)n, s->size - *pos);
    mutex_lock(&s->obj->lock);
    for (size_t done = 0; done < n;) {
        size_t at = *pos % PAGE_SIZE, part = MIN(n - done, (size_t)PAGE_SIZE - at);
        struct page *page = s->obj->pages[*pos / PAGE_SIZE];
        if (page) memcpy((char *)buf + done, (char *)page_address(page) + at, part);
        else memset((char *)buf + done, 0, part);
        done += part;
        *pos += part;
    }
    mutex_unlock(&s->obj->lock);
    return (ssize_t)n;
}
/* Never grows the object: that is what ftruncate() is for. */
static ssize_t shm_write(struct file *f, const void *buf, size_t n, u64 *pos)
{
    struct shm *s = f->priv;
    size_t done = 0;
    if (!n) return 0;
    if (*pos >= s->size) return -EFBIG;
    n = (size_t)MIN((u64)n, s->size - *pos);
    mutex_lock(&s->obj->lock);
    while (done < n) {
        size_t at = *pos % PAGE_SIZE, part = MIN(n - done, (size_t)PAGE_SIZE - at);
        struct page **slot = &s->obj->pages[*pos / PAGE_SIZE];
        if (!*slot && !(*slot = page_alloc(0, GFP_ZERO | GFP_USER))) break;
        memcpy((char *)page_address(*slot) + at, (const char *)buf + done, part);
        done += part;
        *pos += part;
    }
    mutex_unlock(&s->obj->lock);
    return done ? (ssize_t)done : -ENOMEM;
}
static int shm_mmap(struct file *f, struct vmspace *vm, vaddr_t *addr, size_t len,
                    u32 prot, u32 flags, u64 offset)
{
    struct shm *s = f->priv;
    if (!(flags & MAP_SHARED)) return -EINVAL;
    if (offset % PAGE_SIZE || offset > s->size ||
        len > ALIGN_UP(s->size, (u64)PAGE_SIZE) - offset)
        return -EINVAL;
    return vm_map_object(vm, addr, len, prot, flags, s->obj, offset);
}
const struct file_ops shm_ops = {
    .release = shm_release,
    .read = shm_read,
    .write = shm_write,
    .mmap = shm_mmap,
};

int shm_truncate(struct file *f, u64 size)
{
    struct shm *s = f->priv;
    int err = check_size(size);
    if (err) return err;
    err = vm_object_resize(s->obj, (size_t)size);
    if (err) return err;
    if (size < s->size && size % PAGE_SIZE) {   /* growing again shows zeroes */
        struct page *page = s->obj->pages[size / PAGE_SIZE];
        if (page) memset((char *)page_address(page) + size % PAGE_SIZE, 0,
                         PAGE_SIZE - size % PAGE_SIZE);
    }
    s->size = size;
    return 0;
}
SYSCALL3(shm_create, const char __user *, uname, size_t, size, u32, flags)
{
    char name[sizeof(((struct vm_object *)0)->name)] = "shm";
    if (flags & ~(u32)O_CLOEXEC) return -EINVAL;
    if (uname) {
        ssize_t n = strncpy_from_user(name, uname, sizeof(name));
        if (n < 0) return n;
    }
    int err = check_size(size);
    if (err) return err;
    struct shm *s = kzalloc(sizeof(*s));
    if (!s) return -ENOMEM;
    s->size = size;
    s->ino = anon_ino_next();
    s->obj = vm_object_create(name, size);
    if (!s->obj || IS_ERR(s->obj)) {
        kfree(s);
        return -ENOMEM;
    }
    struct file *f = file_alloc(&shm_ops, s, O_RDWR);
    if (IS_ERR(f)) {
        vm_object_put(s->obj);
        kfree(s);
        return PTR_ERR(f);
    }
    int fd = fd_install(current_proc->files, f, 0, flags & O_CLOEXEC);
    if (fd < 0) file_put(f);
    return fd;
}
