/* /dev/null, zero, full, random, urandom. */
#include <kernel/dev.h>
#include <kernel/init.h>
#include <kernel/sched.h>
#include <kernel/string.h>
#include <kernel/vfs.h>

static ssize_t null_read(struct file *f, void *buf, size_t n, u64 *pos) { return 0; }
static ssize_t null_write(struct file *f, const void *buf, size_t n, u64 *pos) { return (ssize_t)n; }
static ssize_t zero_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    memset(buf, 0, n);
    return (ssize_t)n;
}
static ssize_t full_write(struct file *f, const void *buf, size_t n, u64 *pos) { return -ENOSPC; }
static ssize_t random_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    for (size_t done = 0; done < n;) {
        size_t part = MIN(n - done, (size_t)4096);
        random_bytes((u8 *)buf + done, part);
        done += part;
        cond_resched();
    }
    return (ssize_t)n;
}
/* Anybody may stir the pool, but contributes no credited entropy. */
static ssize_t random_write(struct file *f, const void *buf, size_t n, u64 *pos)
{
    random_add_entropy(buf, n, 0);
    return (ssize_t)n;
}
static const struct file_ops null_ops = {.read = null_read, .write = null_write};
static const struct file_ops zero_ops = {.read = zero_read, .write = null_write};
static const struct file_ops full_ops = {.read = zero_read, .write = full_write};
static const struct file_ops random_ops = {.read = random_read, .write = random_write};

static int chardev_init(void)
{
    static const struct { const char *name; const struct file_ops *ops; } nodes[] = {
        {"null", &null_ops}, {"zero", &zero_ops}, {"full", &full_ops},
        {"random", &random_ops}, {"urandom", &random_ops},
    };
    int err = 0;
    for (unsigned i = 0; i < ARRAY_SIZE(nodes); i++) {
        int e = devfs_register(nodes[i].name, S_IFCHR | 0666, nodes[i].ops, NULL);
        if (e) err = e;
    }
    return err;
}
INITCALL_FS(chardev_init);
