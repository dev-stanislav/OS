/* What the audio core needs from the VFS and the command line. */
#include "tests/host/kshim.h"

#include <kernel/init.h>
#include <kernel/vfs.h>

int devfs_register(const char *name, u32 mode, const struct file_ops *fops, void *priv)
{
    return 0;
}
void poll_wait(struct file *f, struct waitq *q, struct poll_table *pt) {}
bool cmdline_has(const char *flag) { return false; }
