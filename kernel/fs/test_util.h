/* Helpers for KTESTs that need a filesystem: a fresh tmpfs on /kt. */
#pragma once

#include "internal.h"

#include <kernel/ktest.h>
#include <kernel/string.h>

static struct {
    struct cred cred;
    struct path cwd;
    u32 umask;
} kt_saved;

/* Kernel tests run before the root filesystem is mounted. */
static inline int kt_enter(void)
{
    struct process *p = current_proc;
    if (!vfs_root.dentry) {
        int err = vfs_mount_root("ktest", "tmpfs", 0, "size=16m");
        if (err) return err;
    }
    int err = vfs_mkdir("/kt", 0755);
    if (err && err != -EEXIST) return err;
    err = vfs_mount("kt", "/kt", "tmpfs", 0, "size=4m");
    if (err) return err;
    kt_saved.cred = p->cred;
    kt_saved.umask = p->umask;
    kt_saved.cwd = p->cwd;
    p->umask = 022;
    return path_lookup("/kt", LOOKUP_FOLLOW, &p->cwd);
}
/* The umount doubles as a check for leaked references. */
static inline int kt_leave(void)
{
    struct process *p = current_proc;
    p->cred = kt_saved.cred;
    p->umask = kt_saved.umask;
    path_put(&p->cwd);
    p->cwd = kt_saved.cwd;
    return vfs_umount("/kt", 0);
}
static inline void kt_user(u32 uid, u32 gid)
{
    struct cred *c = &current_proc->cred;
    *c = (struct cred){uid, gid, uid, gid, uid, gid, 0, {0}};
}
static inline int kt_write(const char *path, const char *text)
{
    struct file *f = file_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (IS_ERR(f)) return (int)PTR_ERR(f);
    ssize_t n = file_write_at(f, text, strlen(text), 0);
    file_put(f);
    return n == (ssize_t)strlen(text) ? 0 : n < 0 ? (int)n : -EIO;
}
/* The file's text; "" when it cannot be opened. */
static inline const char *kt_read(const char *path)
{
    static char text[256];
    struct file *f = file_open(path, O_RDONLY, 0);
    ssize_t n = 0;
    if (!IS_ERR(f)) {
        n = file_read_at(f, text, sizeof(text) - 1, 0);
        file_put(f);
    }
    text[n > 0 ? n : 0] = 0;
    return text;
}
static inline int kt_open(const char *path, u32 flags)
{
    struct file *f = file_open(path, flags, 0644);
    if (IS_ERR(f)) return (int)PTR_ERR(f);
    file_put(f);
    return 0;
}
static inline int kt_stat(const char *path, struct stat *st)
{
    struct path p;
    int err = path_lookup(path, 0, &p);
    if (err) return err;
    vfs_stat(p.dentry->vnode, st);
    path_put(&p);
    return 0;
}
static inline int kt_chmod(const char *path, u32 mode)
{
    struct path p;
    int err = path_lookup(path, LOOKUP_FOLLOW, &p);
    if (err) return err;
    err = vfs_chmod(&p, p.dentry->vnode, mode);
    path_put(&p);
    return err;
}
static inline int kt_chown(const char *path, u32 uid, u32 gid)
{
    struct path p;
    int err = path_lookup(path, 0, &p);
    if (err) return err;
    err = vfs_chown(&p, p.dentry->vnode, uid, gid);
    path_put(&p);
    return err;
}
