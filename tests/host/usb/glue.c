/* The parts of the VFS that the input core and the block layer register with. */
#include "sim.h"

#include <kernel/string.h>
#include <kernel/vfs.h>

static struct sim_node nodes[64];

struct sim_node *sim_devfs(const char *name)
{
    for (unsigned i = 0; i < ARRAY_SIZE(nodes); i++)
        if (!strcmp(nodes[i].name, name)) return &nodes[i];
    return NULL;
}
int devfs_register(const char *name, u32 mode, const struct file_ops *fops, void *priv)
{
    if (sim_devfs(name)) return -EEXIST;
    struct sim_node *n = sim_devfs("");
    if (!n) return -ENOSPC;
    strlcpy(n->name, name, sizeof(n->name));
    n->fops = fops;
    n->priv = priv;
    return 0;
}
void devfs_unregister(const char *name)
{
    struct sim_node *n = sim_devfs(name);
    if (n) memset(n, 0, sizeof(*n));
}
void poll_wait(struct file *f, struct waitq *q, struct poll_table *pt) {}

int sim_open(const char *name, u32 flags, struct sim_file *o)
{
    struct sim_node *n = *name ? sim_devfs(name) : NULL;
    memset(o, 0, sizeof(*o));
    if (!n) return -ENOENT;
    o->vn.dev_priv = n->priv;
    o->f.flags = flags;
    o->f.ops = n->fops;
    o->f.vnode = &o->vn;
    return n->fops->open(&o->vn, &o->f);
}
void sim_close(struct sim_file *o) { o->f.ops->release(&o->f); }
