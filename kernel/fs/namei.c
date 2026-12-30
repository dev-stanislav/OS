/* Path walk, permissions and the operations that change names. */
#include "internal.h"

#include <kernel/log.h>
#include <kernel/string.h>

#define SYMLINKS_MAX 40
#define PERM_BITS 07777u

/* --- Permissions ------------------------------------------------------------ */
int cred_permission(const struct vnode *vn, u32 want, const struct cred *cred)
{
    bool dir = S_ISDIR(vn->mode);
    if ((want & W_OK) && (vn->mnt->flags & MS_RDONLY) &&
        (dir || S_ISREG(vn->mode) || S_ISLNK(vn->mode)))
        return -EROFS;
    if ((want & X_OK) && S_ISREG(vn->mode) && (vn->mnt->flags & MS_NOEXEC)) return -EACCES;
    if (cred_is_root(cred)) {
        /* Even root executes only what somebody marked executable. */
        return (want & X_OK) && !dir && !(vn->mode & 0111) ? -EACCES : 0;
    }
    u32 bits = vn->mode;
    if (cred->euid == vn->uid) bits >>= 6;
    else if (cred_in_group(cred, vn->gid)) bits >>= 3;
    return (want & 7 & ~bits) ? -EACCES : 0;
}
int vfs_permission(const struct vnode *vn, u32 want)
{
    return cred_permission(vn, want, &current_proc->cred);
}

/* In a sticky directory (/Temporary) only owners remove or rename entries. */
static int may_delete(struct vnode *dir, struct vnode *vn)
{
    const struct cred *c = &current_proc->cred;
    int err = vfs_permission(dir, W_OK | X_OK);
    if (err) return err;
    if ((dir->mode & S_ISVTX) && !cred_is_root(c) && c->euid != vn->uid && c->euid != dir->uid)
        return -EPERM;
    return 0;
}

/* --- Lookup ------------------------------------------------------------------- */
/* dir->vnode->lock is held, so nobody else can add the name meanwhile. */
int lookup_locked(struct dentry *dir, const char *name, size_t len, struct dentry **out)
{
    struct vnode *vn = dir->vnode, *child = NULL;
    if (VI(vn)->removed) return -ENOENT;
    struct dentry *d = d_find(dir, name, len);
    if (!d) {
        if (!vn->ops->lookup) return -ENOTDIR;
        d = d_alloc(dir, name, len);
        if (!d) return -ENOMEM;
        int err = vn->ops->lookup(vn, name, len, &child);
        if (err && err != -ENOENT) {
            dput(d);
            return err;
        }
        d_add(d, err ? NULL : child);
    }
    *out = d;
    return 0;
}
static int lookup_child(struct dentry *dir, const char *name, size_t len, struct dentry **out)
{
    if (!VI(dir->vnode)->removed && (*out = d_find(dir, name, len))) return 0;
    mutex_lock(&dir->vnode->lock);
    int err = lookup_locked(dir, name, len, out);
    mutex_unlock(&dir->vnode->lock);
    return err;
}
static void enter_mounts(struct path *p)
{
    struct mount *m;
    while ((m = mount_at(p->mnt, p->dentry))) {
        struct path top = {m, m->root};
        path_get(&top);
        path_put(p);
        *p = top;
    }
}
static void go_up(const struct path *from, struct path *to)
{
    struct path p = *from;
    while (p.dentry == p.mnt->root && p.mnt->parent)
        p = (struct path){p.mnt->parent, p.mnt->mountpoint};
    if (p.dentry != p.mnt->root) p.dentry = p.dentry->parent;
    *to = p;
    path_get(to);
    enter_mounts(to);
}

ssize_t vfs_readlink(struct vnode *vn, char *buf, size_t size)
{
    if (!S_ISLNK(vn->mode) || !vn->ops->readlink) return -EINVAL;
    mutex_lock(&vn->lock);
    ssize_t n = vn->ops->readlink(vn, buf, size);
    mutex_unlock(&vn->lock);
    return n;
}

/* Replaces the rest of the path by "<link target><rest>" and drops child. */
static int walk_link(struct walk *w)
{
    if (++w->links > SYMLINKS_MAX) return -ELOOP;
    size_t rest = strlen(w->rest);
    if (rest >= MINIOS_PATH_MAX) return -ENAMETOOLONG;
    char *buf = kmalloc(MINIOS_PATH_MAX + rest + 1);
    if (!buf) return -ENOMEM;
    ssize_t n = vfs_readlink(w->child.dentry->vnode, buf, MINIOS_PATH_MAX);
    if (n <= 0 || n > MINIOS_PATH_MAX) {
        kfree(buf);
        return n < 0 ? (int)n : n ? -EIO : -ENOENT;
    }
    memcpy(buf + n, w->rest, rest + 1);
    kfree(w->buf);
    w->buf = buf;
    w->rest = buf;
    path_put(&w->child);
    if (buf[0] == '/') {
        path_put(&w->dir);
        w->dir = vfs_root;
        path_get(&w->dir);
    }
    return 0;
}

/* Resolves the component in w->name from w->dir into w->child. */
static int walk_step(struct walk *w)
{
    if (w->type == LAST_DOTDOT) {
        go_up(&w->dir, &w->child);
    } else if (w->type == LAST_NORM) {
        struct dentry *d;
        int err = lookup_child(w->dir.dentry, w->name, w->len, &d);
        if (err) return err;
        w->child = (struct path){w->dir.mnt, d};
        MI(w->dir.mnt)->refs++;
        if (d->mounted) enter_mounts(&w->child);
    } else {
        w->child = w->dir;
        path_get(&w->child);
    }
    return 0;
}

/* Walks all but the last component: w->dir becomes its directory. */
static int walk_parent(struct walk *w)
{
    for (;;) {
        while (*w->rest == '/') w->rest++;
        w->name = w->rest;
        w->slash = false;
        if (!*w->rest) {        /* "/" */
            w->type = LAST_ROOT;
            w->len = 0;
            w->slash = true;
            return 0;
        }
        while (*w->rest && *w->rest != '/') w->rest++;
        w->len = (size_t)(w->rest - w->name);
        if (w->len > MINIOS_NAME_MAX) return -ENAMETOOLONG;
        w->type = LAST_NORM;
        if (w->name[0] == '.' && w->len == 1) w->type = LAST_DOT;
        if (w->name[0] == '.' && w->name[1] == '.' && w->len == 2) w->type = LAST_DOTDOT;

        struct vnode *dir = w->dir.dentry->vnode;
        if (!S_ISDIR(dir->mode)) return -ENOTDIR;
        int err = cred_permission(dir, X_OK, w->cred);
        if (err) return err;

        const char *next = w->rest;
        while (*next == '/') next++;
        if (!*next) {
            w->slash = *w->rest == '/';
            return 0;
        }
        err = walk_step(w);
        if (err) return err;
        if (!w->child.dentry->vnode) return -ENOENT;
        if (S_ISLNK(w->child.dentry->vnode->mode)) {
            err = walk_link(w);
            if (err) return err;
        } else {
            path_put(&w->dir);
            w->dir = w->child;
            w->child.dentry = NULL;
        }
    }
}

void walk_end(struct walk *w)
{
    path_put(&w->child);
    path_put(&w->dir);
    kfree(w->buf);
    w->buf = NULL;
}
static int walk_start(struct walk *w, const struct path *base, const char *path,
                      const struct cred *cred)
{
    memset(w, 0, sizeof(*w));
    if (!*path || !vfs_root.dentry) return -ENOENT;
    if (strnlen(path, MINIOS_PATH_MAX) == MINIOS_PATH_MAX) return -ENAMETOOLONG;
    w->cred = cred;
    w->rest = path;
    if (!base) base = &current_proc->cwd;
    w->dir = *path == '/' || !base->dentry ? vfs_root : *base;
    path_get(&w->dir);
    return 0;
}
int walk_path(struct walk *w, const char *path, enum follow follow, const struct cred *cred)
{
    return walk_at(w, NULL, path, follow, cred);
}
int walk_at(struct walk *w, const struct path *base, const char *path,
            enum follow follow, const struct cred *cred)
{
    int err = walk_start(w, base, path, cred);
    if (err) return err;
    for (;;) {
        if ((err = walk_parent(w)) || (err = walk_step(w))) break;
        struct vnode *vn = w->child.dentry->vnode;
        if (!vn) return 0;
        if (S_ISLNK(vn->mode) && (follow == FOLLOW || (follow == NOFOLLOW && w->slash))) {
            if ((err = walk_link(w))) break;
            continue;
        }
        if (w->slash && follow != NEVER && !S_ISDIR(vn->mode)) {
            err = -ENOTDIR;
            break;
        }
        return 0;
    }
    walk_end(w);
    return err;
}

/* *out is written last: callers may pass the very path the walk starts from. */
int path_lookup(const char *path, u32 flags, struct path *out)
{
    return path_lookup_at(NULL, path, flags, out);
}
int path_lookup_at(const struct path *base, const char *path, u32 flags, struct path *out)
{
    struct walk w;
    struct path found = {0};
    int err = walk_at(&w, base, path, flags & LOOKUP_FOLLOW ? FOLLOW : NOFOLLOW,
                      &current_proc->cred);
    if (!err) {
        struct vnode *vn = w.child.dentry->vnode;
        if (!vn) err = -ENOENT;
        else if ((flags & LOOKUP_DIRECTORY) && !S_ISDIR(vn->mode)) err = -ENOTDIR;
        else {
            found = w.child;
            w.child.dentry = NULL;
        }
        walk_end(&w);
    }
    *out = found;
    return err;
}
int path_lookup_parent(const char *path, struct path *dir, char *name, size_t size)
{
    struct walk w;
    *dir = (struct path){0};
    int err = walk_start(&w, NULL, path, &current_proc->cred);
    if (err) return err;
    err = walk_parent(&w);
    if (!err && w.type != LAST_NORM) err = -EINVAL;
    if (!err && w.len >= size) err = -ENAMETOOLONG;
    if (!err) {
        memcpy(name, w.name, w.len);
        name[w.len] = 0;
        *dir = w.dir;
        w.dir.dentry = NULL;
    }
    walk_end(&w);
    return err;
}

char *path_to_string(const struct path *p, char *buf, size_t size)
{
    struct path at = *p;
    if (size < 2 || !p->dentry) return ERR_PTR(-EINVAL);
    size_t pos = size - 1;
    buf[pos] = 0;
    for (;;) {
        while (at.dentry == at.mnt->root && at.mnt->parent)
            at = (struct path){at.mnt->parent, at.mnt->mountpoint};
        if (at.dentry == at.mnt->root) break;
        if (d_is_dropped(at.dentry)) return ERR_PTR(-ENOENT);
        if (at.dentry->len + 1 > pos) return ERR_PTR(-ENAMETOOLONG);
        pos -= at.dentry->len;
        memcpy(buf + pos, at.dentry->name, at.dentry->len);
        buf[--pos] = '/';
        at.dentry = at.dentry->parent;
    }
    if (!buf[pos]) buf[--pos] = '/';
    memmove(buf, buf + pos, size - pos);
    return buf;
}

/* --- Creating names --------------------------------------------------------------- */
/* Locks the parent directory of `path` and looks the last component up again
 * under the lock: w.child is then authoritative until name_end(). */
struct name_op {
    struct walk w;
    int readonly;               /* 0 or -EROFS: reported after EEXIST etc. */
    bool locked;
};
static struct vnode *op_dir(struct name_op *op) { return op->w.dir.dentry->vnode; }
static void name_end(struct name_op *op)
{
    if (op->locked) mutex_unlock(&op_dir(op)->lock);
    if (op->locked && !op->readonly) mnt_drop_write(&op->w.dir);
    walk_end(&op->w);
}
static int name_begin(struct name_op *op, const struct path *base, const char *path,
                      const int special[4])
{
    struct walk *w = &op->w;
    op->locked = false;
    int err = walk_start(w, base, path, &current_proc->cred);
    if (err) return err;
    err = walk_parent(w);
    if (!err && w->type != LAST_NORM) err = special[w->type];
    if (!err) {
        op->readonly = mnt_want_write(&w->dir);
        op->locked = true;
        mutex_lock(&op_dir(op)->lock);
        w->child.mnt = w->dir.mnt;
        err = lookup_locked(w->dir.dentry, w->name, w->len, &w->child.dentry);
        if (!err) MI(w->dir.mnt)->refs++;
        else w->child.dentry = NULL;
    }
    if (err) name_end(op);
    return err;
}
static const int create_errors[4] = {0, -EEXIST, -EEXIST, -EEXIST};

static void instantiate(struct dentry *dir, struct dentry *d, struct vnode *vn)
{
    d->vnode = vn;
    vfs_notify(dir->vnode, FSW_CREATE, d->name, d->len);
}
static u32 new_gid(const struct vnode *dir)
{
    return dir->mode & S_ISGID ? dir->gid : current_proc->cred.egid;
}
/* dir locked and writable, d negative. */
int vfs_create_in(struct path *dir, struct dentry *d, u32 mode, u64 rdev)
{
    struct vnode *vn = dir->dentry->vnode, *made = NULL;
    int err = vfs_permission(vn, W_OK | X_OK);
    if (err) return err;
    if (!vn->ops->create) return -EPERM;
    u32 gid = new_gid(vn);
    if ((mode & S_ISGID) && !capable() && !cred_in_group(&current_proc->cred, gid))
        mode &= ~(u32)S_ISGID;
    err = vn->ops->create(vn, d->name, d->len, mode, current_proc->cred.euid, gid, rdev, &made);
    if (!err) instantiate(dir->dentry, d, made);
    return err;
}
static int begin_create(struct name_op *op, const struct path *base, const char *path,
                        bool slash_ok)
{
    int err = name_begin(op, base, path, create_errors);
    if (err) return err;
    if (op->w.child.dentry->vnode) err = -EEXIST;
    else if (op->w.slash && !slash_ok) err = -ENOENT;
    else if (op->readonly) err = op->readonly;
    else err = vfs_permission(op_dir(op), W_OK | X_OK);
    if (err) name_end(op);
    return err;
}

int vfs_mkdir(const char *path, u32 mode)
{
    return vfs_mkdir_at(NULL, path, mode);
}
int vfs_mkdir_at(const struct path *base, const char *path, u32 mode)
{
    struct name_op op;
    struct vnode *made = NULL;
    int err = begin_create(&op, base, path, true);
    if (err) return err;
    struct vnode *dir = op_dir(&op);
    struct dentry *d = op.w.child.dentry;
    mode = S_IFDIR | (mode & 01777 & ~current_proc->umask) | (dir->mode & S_ISGID);
    if (!dir->ops->mkdir) err = -EPERM;
    else err = dir->ops->mkdir(dir, d->name, d->len, mode, current_proc->cred.euid,
                               new_gid(dir), &made);
    if (!err) instantiate(op.w.dir.dentry, d, made);
    name_end(&op);
    return err;
}
int vfs_mknod_vnode(const char *path, u32 mode, u64 rdev, struct vnode **out)
{
    struct name_op op;
    u32 type = mode & S_IFMT;
    if (!type) type = S_IFREG;
    if (type == S_IFDIR) return -EPERM;
    if (type != S_IFREG && type != S_IFCHR && type != S_IFBLK && type != S_IFIFO &&
        type != S_IFSOCK)
        return -EINVAL;
    if ((type == S_IFCHR || type == S_IFBLK) && !capable()) return -EPERM;
    int err = begin_create(&op, NULL, path, false);
    if (err) return err;
    mode = type | (mode & PERM_BITS & ~current_proc->umask);
    err = vfs_create_in(&op.w.dir, op.w.child.dentry, mode, rdev);
    if (!err && out) {
        *out = op.w.child.dentry->vnode;
        vnode_get(*out);
    }
    name_end(&op);
    return err;
}
int vfs_mknod(const char *path, u32 mode, u64 rdev)
{
    return vfs_mknod_vnode(path, mode, rdev, NULL);
}
int vfs_symlink(const char *target, const char *path)
{
    struct name_op op;
    struct vnode *made = NULL;
    if (!*target) return -ENOENT;
    if (strnlen(target, MINIOS_PATH_MAX) == MINIOS_PATH_MAX) return -ENAMETOOLONG;
    int err = begin_create(&op, NULL, path, false);
    if (err) return err;
    struct vnode *dir = op_dir(&op);
    struct dentry *d = op.w.child.dentry;
    if (!dir->ops->symlink) err = -EPERM;
    else err = dir->ops->symlink(dir, d->name, d->len, target, current_proc->cred.euid,
                                 new_gid(dir), &made);
    if (!err) instantiate(op.w.dir.dentry, d, made);
    name_end(&op);
    return err;
}
int vfs_link(const char *from, const char *to)
{
    struct name_op op;
    struct path old;
    int err = path_lookup(from, 0, &old);
    if (err) return err;
    struct vnode *vn = old.dentry->vnode;
    if (S_ISDIR(vn->mode)) err = -EPERM;
    else err = begin_create(&op, NULL, to, false);
    if (!err) {
        struct vnode *dir = op_dir(&op);
        struct dentry *d = op.w.child.dentry;
        if (op.w.dir.mnt != old.mnt || dir->mnt != vn->mnt) err = -EXDEV;
        else if (!dir->ops->link) err = -EPERM;
        else {
            mutex_lock(&vn->lock);
            err = vn->nlink ? dir->ops->link(dir, d->name, d->len, vn) : -ENOENT;
            mutex_unlock(&vn->lock);
        }
        if (!err) {
            vnode_get(vn);
            instantiate(op.w.dir.dentry, d, vn);
            vfs_notify(vn, FSW_ATTRIB, "", 0);
        }
        name_end(&op);
    }
    path_put(&old);
    return err;
}

/* --- Removing names ------------------------------------------------------------------ */
static bool emit_found(void *ctx, const char *name, size_t len, u64 ino, u8 type, u64 next)
{
    *(bool *)ctx = true;
    return false;
}
bool dir_is_empty(struct vnode *dir)
{
    bool found = false;
    if (dir->ops->readdir) dir->ops->readdir(dir, 0, emit_found, &found);
    return !found;
}

int vfs_unlink(const char *path)
{
    return vfs_unlink_at(NULL, path);
}
int vfs_unlink_at(const struct path *base, const char *path)
{
    static const int errors[4] = {0, -EISDIR, -EISDIR, -EISDIR};
    struct name_op op;
    int err = name_begin(&op, base, path, errors);
    if (err) return err;
    struct vnode *dir = op_dir(&op), *vn = op.w.child.dentry->vnode;
    struct dentry *d = op.w.child.dentry;
    if (!vn) err = -ENOENT;
    else if (S_ISDIR(vn->mode)) err = -EISDIR;
    else if (op.w.slash) err = -ENOTDIR;
    else if (op.readonly) err = op.readonly;
    else if (!(err = may_delete(dir, vn))) {
        if (d->mounted) err = -EBUSY;
        else if (!dir->ops->unlink) err = -EPERM;
    }
    if (!err) {
        mutex_lock(&vn->lock);
        err = dir->ops->unlink(dir, d->name, d->len, vn);
        mutex_unlock(&vn->lock);
    }
    if (!err) {
        d_drop(d);
        vfs_notify(dir, FSW_DELETE, d->name, d->len);
        vfs_notify(vn, vn->nlink ? FSW_ATTRIB : FSW_DELETE, "", 0);
    }
    name_end(&op);
    return err;
}
int vfs_rmdir(const char *path)
{
    return vfs_rmdir_at(NULL, path);
}
int vfs_rmdir_at(const struct path *base, const char *path)
{
    static const int errors[4] = {0, -EINVAL, -ENOTEMPTY, -EBUSY};
    struct name_op op;
    int err = name_begin(&op, base, path, errors);
    if (err) return err;
    struct vnode *dir = op_dir(&op), *vn = op.w.child.dentry->vnode;
    struct dentry *d = op.w.child.dentry;
    if (!vn) err = -ENOENT;
    else if (!S_ISDIR(vn->mode)) err = -ENOTDIR;
    else if (op.readonly) err = op.readonly;
    else if (!(err = may_delete(dir, vn))) {
        if (d->mounted) err = -EBUSY;
        else if (!dir->ops->rmdir) err = -EPERM;
    }
    if (!err) {
        /* The victim's lock keeps a racing create out of the dying directory. */
        mutex_lock(&vn->lock);
        err = dir_is_empty(vn) ? dir->ops->rmdir(dir, d->name, d->len, vn) : -ENOTEMPTY;
        if (!err) VI(vn)->removed = true;
        mutex_unlock(&vn->lock);
    }
    if (!err) {
        d_drop(d);
        vfs_notify(dir, FSW_DELETE, d->name, d->len);
        vfs_notify(vn, FSW_DELETE, "", 0);
    }
    name_end(&op);
    return err;
}

/* --- Rename ----------------------------------------------------------------------------- */
/* Directory moves change ancestry; one at a time keeps the checks below and
 * the lock order (ancestor before descendant) valid. */
static struct mutex rename_mutex = MUTEX_INIT(rename_mutex);

static bool is_ancestor(const struct dentry *a, const struct dentry *d)
{
    while (d != a && d->parent != d) d = d->parent;
    return d == a;
}
static void lock_two(struct dentry *a, struct dentry *b)
{
    if (a->vnode == b->vnode) {
        mutex_lock(&a->vnode->lock);
        return;
    }
    if (is_ancestor(b, a) || (!is_ancestor(a, b) && b->vnode < a->vnode)) {
        struct dentry *t = a;
        a = b;
        b = t;
    }
    mutex_lock(&a->vnode->lock);
    mutex_lock(&b->vnode->lock);
}
static void unlock_two(struct dentry *a, struct dentry *b)
{
    mutex_unlock(&a->vnode->lock);
    if (a->vnode != b->vnode) mutex_unlock(&b->vnode->lock);
}

static int rename_check(struct walk *from, struct walk *to, struct dentry *src, struct dentry *dst)
{
    struct vnode *vn = src->vnode, *target = dst->vnode;
    struct vnode *odir = from->dir.dentry->vnode, *ndir = to->dir.dentry->vnode;
    if (!vn) return -ENOENT;
    if (!S_ISDIR(vn->mode) && (from->slash || to->slash)) return -ENOTDIR;
    if (S_ISDIR(vn->mode) && is_ancestor(src, to->dir.dentry)) return -EINVAL;
    if (target && is_ancestor(dst, from->dir.dentry)) return -ENOTEMPTY;
    int err = may_delete(odir, vn);
    if (err) return err;
    err = target ? may_delete(ndir, target) : vfs_permission(ndir, W_OK | X_OK);
    if (err) return err;
    /* Moving a directory rewrites its "..", which needs write access to it. */
    if (S_ISDIR(vn->mode) && odir != ndir && (err = vfs_permission(vn, W_OK))) return err;
    if (target && S_ISDIR(vn->mode) && !S_ISDIR(target->mode)) return -ENOTDIR;
    if (target && !S_ISDIR(vn->mode) && S_ISDIR(target->mode)) return -EISDIR;
    if (src->mounted || dst->mounted) return -EBUSY;
    return odir->ops->rename ? 0 : -EPERM;
}
static int rename_locked(struct walk *from, struct walk *to)
{
    struct dentry *src = NULL, *dst = NULL;
    char *name = kmalloc(to->len + 1);  /* now: nothing may fail afterwards */
    if (!name) return -ENOMEM;
    memcpy(name, to->name, to->len);
    name[to->len] = 0;
    int err = lookup_locked(from->dir.dentry, from->name, from->len, &src);
    if (!err) err = lookup_locked(to->dir.dentry, to->name, to->len, &dst);
    if (!err) err = rename_check(from, to, src, dst);
    if (err) goto out;

    struct vnode *odir = from->dir.dentry->vnode, *ndir = to->dir.dentry->vnode;
    struct vnode *vn = src->vnode, *target = dst->vnode;
    if (vn == target) goto out;                 /* two names of one file: no-op */
    mutex_lock(&vn->lock);
    if (target) mutex_lock(&target->lock);
    if (target && S_ISDIR(target->mode) && !dir_is_empty(target)) err = -ENOTEMPTY;
    else err = odir->ops->rename(odir, src->name, src->len, vn, ndir, to->name, to->len, target);
    if (!err && target && S_ISDIR(target->mode)) VI(target)->removed = true;
    if (target) mutex_unlock(&target->lock);
    mutex_unlock(&vn->lock);
    if (err) goto out;

    vfs_notify(odir, FSW_RENAME | FSW_DELETE, src->name, src->len);
    vfs_notify(ndir, FSW_RENAME | FSW_CREATE, name, to->len);
    vfs_notify(vn, FSW_RENAME, "", 0);
    if (target) vfs_notify(target, target->nlink ? FSW_ATTRIB : FSW_DELETE, "", 0);
    d_drop(dst);
    d_move(src, to->dir.dentry, name, to->len);
    name = NULL;
out:
    kfree(name);
    dput(dst);
    dput(src);
    return err;
}
int vfs_rename(const char *from, const char *to)
{
    return vfs_rename_at(NULL, from, NULL, to);
}
int vfs_rename_at(const struct path *src, const char *from, const struct path *dst, const char *to)
{
    static const int errors[4] = {0, -EINVAL, -EINVAL, -EBUSY};
    struct walk a, b;
    int err = walk_start(&a, src, from, &current_proc->cred);
    if (err) return err;
    err = walk_start(&b, dst, to, &current_proc->cred);
    if (err) {
        walk_end(&a);
        return err;
    }
    if (!(err = walk_parent(&a))) err = walk_parent(&b);
    if (!err && a.type != LAST_NORM) err = errors[a.type];
    if (!err && b.type != LAST_NORM) err = errors[b.type];
    if (!err && (a.dir.mnt != b.dir.mnt || a.dir.dentry->vnode->mnt != b.dir.dentry->vnode->mnt))
        err = -EXDEV;
    if (!err && !(err = mnt_want_write(&a.dir))) {
        mutex_lock(&rename_mutex);
        lock_two(a.dir.dentry, b.dir.dentry);
        err = rename_locked(&a, &b);
        unlock_two(a.dir.dentry, b.dir.dentry);
        mutex_unlock(&rename_mutex);
        mnt_drop_write(&a.dir);
    }
    walk_end(&b);
    walk_end(&a);
    return err;
}

/* --- Attributes ---------------------------------------------------------------------------- */
int vfs_stat(const struct vnode *vn, struct stat *st)
{
    memset(st, 0, sizeof(*st));
    st->st_dev = vn->mnt->id;
    st->st_ino = vn->ino;
    st->st_mode = vn->mode;
    st->st_nlink = vn->nlink;
    st->st_uid = vn->uid;
    st->st_gid = vn->gid;
    st->st_rdev = vn->rdev;
    st->st_size = (s64)vn->size;
    st->st_blocks = (s64)vn->blocks;
    st->st_blksize = PAGE_SIZE;
    st->st_atim = ns_to_timespec(vn->atime);
    st->st_mtim = ns_to_timespec(vn->mtime);
    st->st_ctim = ns_to_timespec(vn->ctime);
    st->st_birthtim = ns_to_timespec(vn->btime);
    return 0;
}
/* Permission to change them was checked by the caller. */
int vfs_setattr(const struct path *p, struct vnode *vn, struct vattr *attr)
{
    int err = mnt_want_write(p);
    if (err) return err;
    mutex_lock(&vn->lock);
    err = vn->ops->setattr ? vn->ops->setattr(vn, attr) : -EPERM;
    mutex_unlock(&vn->lock);
    mnt_drop_write(p);
    if (!err) notify_dentry(p->dentry, FSW_ATTRIB);
    return err;
}
int vfs_chmod(const struct path *p, struct vnode *vn, u32 mode)
{
    const struct cred *c = &current_proc->cred;
    struct vattr attr = {.mask = ATTR_MODE, .mode = mode & PERM_BITS};
    if (!cred_is_root(c) && c->euid != vn->uid) return -EPERM;
    if (S_ISLNK(vn->mode)) return -EOPNOTSUPP;
    if (!cred_is_root(c) && !cred_in_group(c, vn->gid)) attr.mode &= ~(u32)S_ISGID;
    return vfs_setattr(p, vn, &attr);
}
/* -1 keeps a value.  Only root gives files away; owners may choose a group
 * they belong to.  Privilege bits never survive a change of owner. */
int vfs_chown(const struct path *p, struct vnode *vn, u32 uid, u32 gid)
{
    const struct cred *c = &current_proc->cred;
    struct vattr attr = {0};
    if (uid != (u32)-1) attr.mask |= ATTR_UID, attr.uid = uid;
    if (gid != (u32)-1) attr.mask |= ATTR_GID, attr.gid = gid;
    if (!cred_is_root(c)) {
        if (c->euid != vn->uid) return -EPERM;
        if ((attr.mask & ATTR_UID) && uid != vn->uid) return -EPERM;
        if ((attr.mask & ATTR_GID) && gid != vn->gid && !cred_in_group(c, gid)) return -EPERM;
    }
    if (!attr.mask) return 0;
    if (S_ISREG(vn->mode) && (vn->mode & (S_ISUID | S_ISGID))) {
        attr.mask |= ATTR_MODE;
        attr.mode = vn->mode & 01777;
    }
    return vfs_setattr(p, vn, &attr);
}
int vfs_truncate(const struct path *p, struct vnode *vn, u64 size)
{
    if (S_ISDIR(vn->mode)) return -EISDIR;
    if (!S_ISREG(vn->mode)) return -EINVAL;
    if (size > INT64_MAX) return -EFBIG;
    int err = mnt_want_write(p);
    if (err) return err;
    mutex_lock(&vn->lock);
    err = vn->ops->truncate ? vn->ops->truncate(vn, size) : -EPERM;
    if (!err && !capable() && (vn->mode & (S_ISUID | S_ISGID)) && vn->ops->setattr) {
        struct vattr attr = {.mask = ATTR_MODE, .mode = vn->mode & 01777};
        err = vn->ops->setattr(vn, &attr);
    }
    mutex_unlock(&vn->lock);
    mnt_drop_write(p);
    if (!err) notify_dentry(p->dentry, FSW_MODIFY);
    return err;
}
