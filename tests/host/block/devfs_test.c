/* A minimal devfs for the block layer, and tests of the /dev nodes with it. */
#include "../kshim.h"

#include <kernel/blk.h>
#include <kernel/ktest.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/sched.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>
#include <kernel/vfs.h>
#include <minios/block.h>

static struct node {
    char name[32];
    const struct file_ops *fops;
    void *priv;
} nodes[64];
static sysinfo_fn blockdevs;

static struct node *find(const char *name)
{
    for (unsigned i = 0; i < 64; i++)
        if (!strcmp(nodes[i].name, name)) return &nodes[i];
    return NULL;
}
int devfs_register(const char *name, u32 mode, const struct file_ops *fops, void *priv)
{
    if (find(name)) return -EEXIST;
    struct node *n = find("");
    if (!n) return -ENOSPC;
    strlcpy(n->name, name, sizeof(n->name));
    n->fops = fops;
    n->priv = priv;
    return S_ISBLK(mode) ? 0 : -EINVAL;
}
void devfs_unregister(const char *name)
{
    struct node *n = find(name);
    if (n) memset(n, 0, sizeof(*n));
}
int sysinfo_register(int what, sysinfo_fn fn)
{
    if (what == SYSINFO_BLOCKDEVS) blockdevs = fn;
    return 0;
}

struct opened { struct vnode vn; struct file f; };
static int dev_open(const char *name, u32 flags, struct opened *o)
{
    struct node *n = find(name);
    memset(o, 0, sizeof(*o));
    if (!n) return -ENOENT;
    o->vn.dev_priv = n->priv;
    o->f.flags = flags;
    o->f.ops = n->fops;
    o->f.vnode = &o->vn;
    return n->fops->open(&o->vn, &o->f);
}

KTEST(blk_devfs_nodes)
{
    static u8 *image;
    u32 size = 1024 * 1024;
    KEXPECT(!image);
    image = vzalloc(size);
    struct block_device *bd = ramdisk_create(image, size, false);
    KEXPECT(!IS_ERR(bd));
    struct opened o;
    KEXPECT_EQ(dev_open(bd->name, O_RDWR, &o), 0);
    KEXPECT_EQ(o.vn.size, size);
    u64 pos = 446;
    /* status, chs, type 0x7f, chs, start 64, 100 sectors; the end marker */
    static const u8 entry[] = {0, 0, 0, 0, 0x7f, 0, 0, 0, 64, 0, 0, 0, 100, 0, 0, 0};
    static const u8 mark[] = {0x55, 0xaa};
    KEXPECT_EQ(o.f.ops->write(&o.f, entry, sizeof(entry), &pos), sizeof(entry));
    KEXPECT_EQ(pos, 446 + sizeof(entry));
    pos = 510;
    KEXPECT_EQ(o.f.ops->write(&o.f, mark, 2, &pos), 2);
    pos = 64 * 512 + 5;
    KEXPECT_EQ(o.f.ops->write(&o.f, "hello", 5, &pos), 5);
    o.f.ops->release(&o.f);             /* writes back and finds the partition */
    char part[24];
    snprintf(part, sizeof(part), "%sp1", bd->name);
    struct opened p;
    KEXPECT_EQ(dev_open(part, O_RDWR, &p), 0);
    KEXPECT_EQ(p.vn.size, 100 * 512);
    char text[8] = "";
    pos = 5;
    KEXPECT_EQ(p.f.ops->read(&p.f, text, 5, &pos), 5);
    KEXPECT(!strcmp(text, "hello"));
    pos = 100 * 512 - 2;
    KEXPECT_EQ(p.f.ops->read(&p.f, text, 5, &pos), 2);
    KEXPECT_EQ(p.f.ops->read(&p.f, text, 5, &pos), 0);
    KEXPECT_EQ(p.f.ops->write(&p.f, text, 5, &pos), -ENOSPC);
    /* A mounted partition protects itself and its disk. */
    struct block_device *pd = blk_find(part);
    pd->open_count++;
    pos = 0;
    KEXPECT_EQ(p.f.ops->write(&p.f, text, 5, &pos), -EBUSY);
    KEXPECT_EQ(dev_open(bd->name, O_RDWR, &o), 0);
    KEXPECT_EQ(o.f.ops->write(&o.f, text, 5, &pos), -EBUSY);
    KEXPECT_EQ(o.f.ops->ioctl(&o.f, BLKRESCAN, 0), -EBUSY);
    pd->open_count--;
    /* The same with an explicit request: the partition is back at once. */
    KEXPECT_EQ(o.f.ops->ioctl(&o.f, BLKRESCAN, 0), 0);
    KEXPECT(blk_find(part) == pd && pd->sectors == 100);
    KEXPECT_EQ(p.f.ops->ioctl(&p.f, BLKRESCAN, 0), -EINVAL);    /* not a whole disk */
    KEXPECT_EQ(p.f.ops->ioctl(&p.f, BLKFLUSH, 0), 0);
    KEXPECT_EQ(p.f.ops->ioctl(&p.f, 0x1299, 0), -ENOTTY);
    o.f.flags = O_RDONLY;
    KEXPECT_EQ(o.f.ops->ioctl(&o.f, BLKRESCAN, 0), -EBADF);
    pos = 5;
    KEXPECT_EQ(p.f.ops->write(&p.f, "world", 5, &pos), 5);
    KEXPECT_EQ(p.f.ops->fsync(&p.f), 0);
    KEXPECT(!memcmp(image + 64 * 512 + 5, "world", 5));
    p.f.ops->release(&p.f);
}

static unsigned released;
static void on_release(struct block_device *bd) { released++; }
static int no_io(struct block_device *bd, u64 lba, u32 count, void *buf)
{
    memset(buf, 0, count * 512);
    return 0;
}
static int no_write(struct block_device *bd, u64 lba, u32 count, const void *buf) { return 0; }
KTEST(blk_devfs_removal)
{
    static const struct block_ops ops = {.read = no_io, .write = no_write};
    static struct block_device bd = {.name = "rmd", .driver = "test", .sector_size = 512,
                                     .sectors = 1000, .ops = &ops, .release = on_release};
    KEXPECT_EQ(blk_register(&bd), 0);
    struct node stale = *find("rmd");
    struct opened r, w;
    char text[8];
    u64 pos = 0;
    KEXPECT_EQ(dev_open("rmd", O_RDONLY, &r), 0);
    KEXPECT_EQ(dev_open("rmd", O_RDWR, &w), 0);
    KEXPECT_EQ(w.f.ops->write(&w.f, "hello", 5, &pos), 5);
    blk_unregister(&bd);
    KEXPECT_EQ(dev_open("rmd", O_RDONLY, &(struct opened){}), -ENOENT);
    pos = 0;
    KEXPECT_EQ(r.f.ops->read(&r.f, text, 5, &pos), -EIO);
    KEXPECT_EQ(w.f.ops->write(&w.f, text, 5, &pos), -EIO);
    KEXPECT_EQ(w.f.ops->fsync(&w.f), -EIO);
    KEXPECT_EQ(pos, 0);
    char name[16];
    blk_alloc_name("rm", name, sizeof(name));
    KEXPECT(!strcmp(name, "rma"));
    thread_sleep_ns(10 * NSEC_PER_SEC);
    KEXPECT_EQ(released, 0);
    r.f.ops->release(&r.f);
    thread_sleep_ns(2 * NSEC_PER_SEC);
    KEXPECT_EQ(released, 0);
    w.f.ops->release(&w.f);
    thread_sleep_ns(2 * NSEC_PER_SEC);
    KEXPECT_EQ(released, 1);
    /* Somebody kept the node itself, for example in a bind mount. */
    memset(&r, 0, sizeof(r));
    r.vn.dev_priv = stale.priv;
    KEXPECT_EQ(stale.fops->open(&r.vn, &r.f), -ENXIO);
}

KTEST(blk_sysinfo)
{
    KEXPECT(blockdevs != NULL);
    ssize_t need = blockdevs(NULL, 0, 0);
    KEXPECT(need > 0 && need % (ssize_t)sizeof(struct si_blockdev) == 0);
    struct si_blockdev *si = kmalloc((size_t)need);
    KEXPECT_EQ(blockdevs(si, sizeof(*si) + 5, 0), need);        /* one whole record */
    KEXPECT(si[0].name[0] && si[0].sector_size == 512);
    KEXPECT_EQ(blockdevs(si, (size_t)need, 0), need);
    kfree(si);
}

int blk_init(void);
void host_setup(void) { blk_init(); }      /* kshim does not run initcalls */
