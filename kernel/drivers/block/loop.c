/* Loop devices: a regular file as the disk /dev/loop<n>, partitions included.
 *
 * The device keeps the open file: it cannot disappear, its filesystem cannot be
 * unmounted, and while the file is open for writing it cannot become read-only
 * either.  File I/O runs in a thread of its own, so that the filesystem in the
 * image and the one that holds the image do not share one kernel stack.
 *
 * Locks are only taken downwards (filesystem in the image, cache and device lock
 * of the loop device, file, filesystem below, its disk), and the block cache
 * writes back no other device than the one it was called for.  An image inside an
 * image would need the thread twice, hence -ELOOP. */
#define LOG_CHANNEL "loop"
#include "blk_internal.h"

#include <kernel/init.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/string.h>
#include <kernel/vfs.h>
#include <kernel/vm.h>
#include <minios/block.h>

enum op { OP_NONE, OP_READ, OP_WRITE, OP_FLUSH };

static struct loop {
    struct block_device bd;     /* bd.name stays set after the first use */
    struct file *file;          /* NULL = free */
} loops[LOOP_MAX];
static struct mutex attach_lock = MUTEX_INIT(attach_lock);

/* The one request that the thread works on. */
static struct {
    struct mutex lock;          /* held by the owner of the request */
    struct waitq wake, done;
    enum op op;
    struct file *file;
    u8 *data;
    size_t size;
    u64 pos;
    int error;
} job = {.lock = MUTEX_INIT(job.lock), .wake = WAITQ_INIT(job.wake), .done = WAITQ_INIT(job.done)};
static struct thread *worker;

static bool readonly_now(const struct file *f)
{
    return (f->path.mnt->flags | f->vnode->mnt->flags) & MS_RDONLY;
}
static int transfer_file(struct file *f, enum op op, u8 *data, size_t size, u64 pos)
{
    if (op == OP_FLUSH) return f->ops->fsync ? f->ops->fsync(f) : 0;
    if (op == OP_WRITE && readonly_now(f)) return -EROFS;
    /* Somebody may have cut the file: a disk does not grow back. */
    if (f->vnode->size < pos + size) return -EIO;
    while (size) {
        ssize_t n = op == OP_WRITE ? file_write_at(f, data, size, pos)
                                   : file_read_at(f, data, size, pos);
        if (n <= 0) return n ? (int)n : -EIO;
        data += n;
        size -= (size_t)n;
        pos += (u64)n;
    }
    return 0;
}
static void loop_thread(void *arg)
{
    for (;;) {
        wait_event(&job.wake, job.op != OP_NONE);
        job.error = transfer_file(job.file, job.op, job.data, job.size, job.pos);
        job.op = OP_NONE;
        waitq_wake_all(&job.done);
    }
}
/* Called with the lock of the device, which also protects ->file. */
static int run(struct block_device *bd, enum op op, u64 lba, u32 count, void *buf)
{
    struct loop *lo = bd->priv;
    if (!lo->file) return -ENXIO;
    mutex_lock(&job.lock);
    job.file = lo->file;
    job.data = buf;
    job.size = (size_t)count << SECTOR_SHIFT;
    job.pos = lba << SECTOR_SHIFT;
    job.op = op;
    waitq_wake_one(&job.wake);
    wait_event(&job.done, job.op == OP_NONE);
    int error = job.error;
    mutex_unlock(&job.lock);
    return error;
}
static int loop_read(struct block_device *bd, u64 lba, u32 count, void *buf)
{
    return run(bd, OP_READ, lba, count, buf);
}
static int loop_write(struct block_device *bd, u64 lba, u32 count, const void *buf)
{
    return run(bd, OP_WRITE, lba, count, (void *)buf);
}
static int loop_flush(struct block_device *bd) { return run(bd, OP_FLUSH, 0, 0, NULL); }
static const struct block_ops loop_ops = {loop_read, loop_write, loop_flush};

static bool on_loop_device(const struct file *f)
{
    const struct block_device *bd = f->vnode->mnt->bdev;
    while (bd && bd->parent) bd = bd->parent;
    return bd && bd->ops == &loop_ops;
}
int loop_attach(struct file *f, u32 flags)
{
    bool ro = flags & LOOP_READONLY;
    if (flags & ~(u32)LOOP_READONLY) return -EINVAL;
    if (!f->vnode || !f->path.dentry || !S_ISREG(f->vnode->mode)) return -EINVAL;
    if ((f->flags & O_ACCMODE) == O_WRONLY) return -EBADF;
    if (!ro && (f->flags & O_ACCMODE) != O_RDWR) return -EBADF;
    if (f->flags & O_APPEND) return -EINVAL;            /* would ignore positions */
    if (f->vnode->size < BLOCK_SIZE) return -EINVAL;
    if (on_loop_device(f)) return -ELOOP;

    mutex_lock(&attach_lock);
    int error = 0, n = -1;
    for (int i = LOOP_MAX; i-- > 0;) {
        if (!loops[i].file) n = i;
        else if (loops[i].file->vnode == f->vnode && !(ro && loops[i].bd.flags & BLK_READONLY))
            error = -EBUSY;             /* two caches of one disk */
    }
    if (!error && n < 0) error = -ENOSPC;
    if (!error && !worker) {
        worker = kthread_create("loop", loop_thread, NULL);
        if (!worker) error = -ENOMEM;
    }
    if (!error) {
        struct loop *lo = &loops[n];
        struct block_device *bd = &lo->bd;
        snprintf(bd->name, sizeof(bd->name), "loop%d", n);
        strlcpy(bd->model, "Disk image", sizeof(bd->model));
        bd->driver = "loop";
        bd->sector_size = 512;
        bd->sectors = f->vnode->size >> SECTOR_SHIFT;
        bd->flags = ro ? BLK_READONLY : 0;
        bd->ops = &loop_ops;
        bd->priv = lo;
        file_get(f);
        lo->file = f;
        error = blk_register(bd);
        if (error) {
            lo->file = NULL;
            file_put(f);
        }
    }
    mutex_unlock(&attach_lock);
    return error ? error : n;
}
int loop_detach(u32 n)
{
    if (n >= LOOP_MAX) return -ENXIO;
    struct loop *lo = &loops[n];
    mutex_lock(&attach_lock);
    int error = lo->file ? blk_unregister_unused(&lo->bd) : -ENXIO;
    if (!error) {
        mutex_lock(&lo->bd.lock);       /* a read may still be under way */
        struct file *f = lo->file;
        lo->file = NULL;
        mutex_unlock(&lo->bd.lock);
        file_put(f);
    }
    mutex_unlock(&attach_lock);
    return error;
}

static int loop_info(struct loop_info *info)
{
    u32 n = info->number;
    if (n >= LOOP_MAX || !loops[n].file) return -ENXIO;
    struct file *f = loops[n].file;
    memset(info, 0, sizeof(*info));
    info->number = n;
    info->flags = loops[n].bd.flags & BLK_READONLY ? LOOP_READONLY : 0;
    info->size = loops[n].bd.sectors << SECTOR_SHIFT;
    char *path = kmalloc(MINIOS_PATH_MAX);
    if (!path) return -ENOMEM;
    char *text = path_to_string(&f->path, path, MINIOS_PATH_MAX);
    if (!IS_ERR(text) && strlen(text) < sizeof(info->path))
        strlcpy(info->path, text, sizeof(info->path));
    kfree(path);
    return 0;
}
static long control_ioctl(struct file *f, u32 cmd, uintptr_t arg)
{
    if (!capable()) return -EPERM;
    if (cmd == LOOP_ATTACH) {
        struct loop_attach a;
        if (get_user(a, (const struct loop_attach __user *)arg)) return -EFAULT;
        struct file *image = fd_get(a.fd);
        if (!image) return -EBADF;
        int n = loop_attach(image, a.flags);
        file_put(image);
        return n;
    }
    if (cmd == LOOP_DETACH) return arg < LOOP_MAX ? loop_detach((u32)arg) : -ENXIO;
    if (cmd == LOOP_INFO) {
        struct loop_info *info = kmalloc(sizeof(*info));
        if (!info) return -ENOMEM;
        struct loop_info __user *user = (struct loop_info __user *)arg;
        int error = copy_from_user(info, user, sizeof(*info));
        if (!error) error = loop_info(info);
        if (!error) error = copy_to_user(user, info, sizeof(*info));
        kfree(info);
        return error;
    }
    return -ENOTTY;
}
static const struct file_ops control_ops = {.ioctl = control_ioctl};

static int loop_init(void)
{
    return devfs_register("loop-control", S_IFCHR | 0600, &control_ops, NULL);
}
INITCALL_FS(loop_init);
