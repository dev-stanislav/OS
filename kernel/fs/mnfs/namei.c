/* Operations on names: create, link, unlink, rename. */
#define LOG_CHANNEL "mnfs"
#include "mnfs.h"

#include <kernel/dev.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/time.h>

#define LINK_MAX 0x7fffffffu

static int mnfs_lookup(struct vnode *dir, const char *name, size_t len, struct vnode **out)
{
    struct mnfs *fs = mnfs_of(dir);
    u32 ino;
    int error = dir_find(fs, dir, name, len, &ino, NULL);
    if (error) return error;
    struct vnode *vn = mnfs_iget(fs, ino);
    if (IS_ERR(vn)) return PTR_ERR(vn);
    *out = vn;
    return 0;
}

static void touch_dir(struct vnode *dir, s64 now)
{
    mnode(dir)->di.mtime = mnode(dir)->di.ctime = now;
}
/* A directory that became empty may have to give back more blocks. */
static void trim_dir(struct mnfs *fs, struct vnode *dir)
{
    if (mnode(dir)->orphan_slot >= 0 && dir->nlink) inode_trim(fs, dir);
}

struct new_inode {
    u32 mode, uid, gid;
    u64 rdev;
    const char *target;                 /* symbolic links */
};
static int create_op(struct mnfs *fs, struct vnode *dir, const char *name, size_t len,
                     const struct new_inode *what, struct vnode **out, struct vnode **foreign)
{
    u32 ino, type = what->mode & S_IFMT;
    s64 now = realtime_ns();
    bool is_new;
    int error = dir_find(fs, dir, name, len, &ino, NULL);
    if (error != -ENOENT) return error ? error : -EEXIST;
    if (type == S_IFDIR && dir->nlink >= LINK_MAX) return -EMLINK;
    error = inode_alloc(fs, (u32)dir->ino, type == S_IFDIR, &ino);
    if (!error) error = inode_check_free(fs, ino);
    if (error) return error;

    struct vnode *vn = vnode_get_or_new(fs->mnt, ino, &is_new);
    if (!vn || IS_ERR(vn)) return vn ? PTR_ERR(vn) : -ENOMEM;
    /* The caller cleans up after errors, when fs->lock is free. */
    *(is_new ? out : foreign) = vn;
    if (!is_new) {
        mnfs_complain(fs, "inode %u is in use but marked free", ino);
        return -EUCLEAN;
    }
    struct mnode *mi = kzalloc(sizeof(*mi));
    if (!mi) return -ENOMEM;
    vn->priv = mi;
    mi->orphan_slot = -1;
    mi->di.generation = random_u32();
    mi->di.mode = what->mode;
    mi->di.nlink = type == S_IFDIR ? 2 : 1;
    mi->di.uid = what->uid;
    mi->di.gid = what->gid;
    mi->di.rdev = what->rdev;
    mi->di.atime = mi->di.mtime = mi->di.ctime = mi->di.btime = now;
    if (type == S_IFREG || type == S_IFLNK) mi->di.flags = MNFS_INLINE;
    inode_mirror(vn);
    if (type == S_IFDIR) {
        error = dir_create(fs, vn);
        mnode(dir)->di.nlink++;
    } else if (type == S_IFLNK) {
        size_t n = strlen(what->target), done;
        error = file_write_op(fs, vn, what->target, n, 0, &done);
        if (!error && done != n) error = -ENOSPC;
    }
    if (!error) error = inode_store(fs, vn);
    if (!error) error = dir_insert(fs, dir, name, len, ino, (u8)IFTODT(what->mode));
    touch_dir(dir, now);
    return error ? error : inode_store(fs, dir);
}
static int create(struct vnode *dir, const char *name, size_t len, const struct new_inode *what,
                  struct vnode **out)
{
    struct mnfs *fs = mnfs_of(dir);
    struct vnode *vn, *foreign;
    bool again;
    int error;
    if (what->target && (!what->target[0] || strlen(what->target) >= MNFS_BLOCK))
        return what->target[0] ? -ENAMETOOLONG : -ENOENT;
    do {
        vn = foreign = NULL;
        error = op_begin(fs, dir, NULL, NULL, NULL);
        if (!error) error = create_op(fs, dir, name, len, what, &vn, &foreign);
        int result = error;
        again = op_end(fs, &error);
        if (foreign) vnode_put(foreign);
        if (result && vn) {
            kfree(vn->priv);
            vn->priv = NULL;
            vnode_abort(vn);
        }
    } while (again);
    if (error) return error;
    inode_init_vnode(vn);
    vnode_ready(vn);
    *out = vn;
    return 0;
}
static int mnfs_create(struct vnode *dir, const char *name, size_t len, u32 mode, u32 uid, u32 gid,
                       u64 rdev, struct vnode **out)
{
    struct new_inode what = {.mode = mode, .uid = uid, .gid = gid, .rdev = rdev};
    if (!(mode & S_IFMT)) what.mode |= S_IFREG;
    if (S_ISDIR(what.mode) || S_ISLNK(what.mode)) return -EINVAL;
    return create(dir, name, len, &what, out);
}
static int mnfs_mkdir(struct vnode *dir, const char *name, size_t len, u32 mode, u32 uid, u32 gid,
                      struct vnode **out)
{
    struct new_inode what = {.mode = S_IFDIR | (mode & 07777), .uid = uid, .gid = gid};
    return create(dir, name, len, &what, out);
}
static int mnfs_symlink(struct vnode *dir, const char *name, size_t len, const char *target,
                        u32 uid, u32 gid, struct vnode **out)
{
    struct new_inode what = {.mode = S_IFLNK | 0777, .uid = uid, .gid = gid, .target = target};
    return create(dir, name, len, &what, out);
}

static int link_op(struct mnfs *fs, struct vnode *dir, const char *name, size_t len,
                   struct vnode *vn)
{
    s64 now = realtime_ns();
    if (S_ISDIR(vn->mode)) return -EPERM;
    if (!vn->nlink) return -ENOENT;
    if (vn->nlink >= LINK_MAX) return -EMLINK;
    int error = dir_insert(fs, dir, name, len, (u32)vn->ino, (u8)IFTODT(vn->mode));
    mnode(vn)->di.nlink++;
    mnode(vn)->di.ctime = now;
    touch_dir(dir, now);
    if (!error) error = inode_store(fs, vn);
    return error ? error : inode_store(fs, dir);
}
static int mnfs_link(struct vnode *dir, const char *name, size_t len, struct vnode *vn)
{
    struct mnfs *fs = mnfs_of(dir);
    int error;
    do {
        error = op_begin(fs, dir, vn, NULL, NULL);
        if (!error) error = link_op(fs, dir, name, len, vn);
    } while (op_end(fs, &error));
    return error;
}

/* One name less.  The storage goes when the last reference does (evict). */
static int drop_link(struct mnfs *fs, struct vnode *dir, struct vnode *vn, s64 now)
{
    struct mnfs_inode *di = &mnode(vn)->di;
    if (S_ISDIR(di->mode)) {
        if (di->entries) return -ENOTEMPTY;
        if (mnode(dir)->di.nlink <= 2) return -EUCLEAN;
        mnode(dir)->di.nlink--;
        di->nlink = 0;
    } else {
        if (!di->nlink) return -EUCLEAN;
        di->nlink--;
    }
    di->ctime = now;
    int error = di->nlink ? 0 : orphan_add(fs, vn);
    return error ? error : inode_store(fs, vn);
}
static int remove_name(struct vnode *dir, const char *name, size_t len, struct vnode *vn)
{
    struct mnfs *fs = mnfs_of(dir);
    int error;
    do {
        error = op_begin(fs, dir, vn, NULL, NULL);
        if (error) continue;
        s64 now = realtime_ns();
        error = drop_link(fs, dir, vn, now);
        if (!error) error = dir_delete(fs, dir, name, len, (u32)vn->ino);
        touch_dir(dir, now);
        if (!error) error = inode_store(fs, dir);
    } while (op_end(fs, &error));
    if (!error) trim_dir(fs, dir);
    return error;
}
static int mnfs_unlink(struct vnode *dir, const char *name, size_t len, struct vnode *vn)
{
    return S_ISDIR(vn->mode) ? -EISDIR : remove_name(dir, name, len, vn);
}
static int mnfs_rmdir(struct vnode *dir, const char *name, size_t len, struct vnode *vn)
{
    return S_ISDIR(vn->mode) ? remove_name(dir, name, len, vn) : -ENOTDIR;
}

static int rename_op(struct mnfs *fs, struct vnode *odir, const char *oname, size_t olen,
                     struct vnode *vn, struct vnode *ndir, const char *nname, size_t nlen,
                     struct vnode *target)
{
    s64 now = realtime_ns();
    bool is_dir = S_ISDIR(vn->mode);
    u8 type = (u8)IFTODT(vn->mode);
    int error;
    if (target) {
        error = drop_link(fs, ndir, target, now);
        if (!error)
            error = dir_replace(fs, ndir, nname, nlen, (u32)target->ino, (u32)vn->ino, type);
    } else {
        error = dir_insert(fs, ndir, nname, nlen, (u32)vn->ino, type);
    }
    if (!error) error = dir_delete(fs, odir, oname, olen, (u32)vn->ino);
    if (error) return error;
    if (is_dir && odir != ndir) {
        if (mnode(odir)->di.nlink <= 2) return -EUCLEAN;
        mnode(odir)->di.nlink--;
        mnode(ndir)->di.nlink++;
    }
    mnode(vn)->di.ctime = now;
    touch_dir(odir, now);
    touch_dir(ndir, now);
    error = inode_store(fs, vn);
    if (!error) error = inode_store(fs, odir);
    return error ? error : inode_store(fs, ndir);
}
static int mnfs_rename(struct vnode *odir, const char *oname, size_t olen, struct vnode *vn,
                       struct vnode *ndir, const char *nname, size_t nlen, struct vnode *target)
{
    struct mnfs *fs = mnfs_of(odir);
    int error;
    if (target == vn) return 0;         /* two names of the same file */
    if (target && S_ISDIR(vn->mode) != S_ISDIR(target->mode))
        return S_ISDIR(target->mode) ? -EISDIR : -ENOTDIR;
    do {
        error = op_begin(fs, odir, ndir, vn, target);
        if (!error) error = rename_op(fs, odir, oname, olen, vn, ndir, nname, nlen, target);
    } while (op_end(fs, &error));
    if (!error) trim_dir(fs, odir);
    return error;
}

const struct vnode_ops mnfs_dir_ops = {
    .lookup = mnfs_lookup,
    .create = mnfs_create,
    .mkdir = mnfs_mkdir,
    .symlink = mnfs_symlink,
    .link = mnfs_link,
    .unlink = mnfs_unlink,
    .rmdir = mnfs_rmdir,
    .rename = mnfs_rename,
    .readdir = mnfs_readdir,
    .setattr = mnfs_setattr,
    .fsync = mnfs_fsync,
    .evict = mnfs_evict,
};
const struct vnode_ops mnfs_file_ops = {
    .read = mnfs_read,
    .write = mnfs_write,
    .truncate = mnfs_truncate,
    .setattr = mnfs_setattr,
    .fsync = mnfs_fsync,
    .evict = mnfs_evict,
};
const struct vnode_ops mnfs_symlink_ops = {
    .readlink = mnfs_readlink,
    .setattr = mnfs_setattr,
    .fsync = mnfs_fsync,
    .evict = mnfs_evict,
};
const struct vnode_ops mnfs_special_ops = {
    .setattr = mnfs_setattr,
    .fsync = mnfs_fsync,
    .evict = mnfs_evict,
};
