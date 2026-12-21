/* Unpacks the init ramdisk (a ustar archive) into the root filesystem.  The
 * archive is input like any other: every field is checked, names cannot leave
 * the root, and a damaged entry ends the unpacking with an error. */
#define LOG_CHANNEL "initrd"
#include "internal.h"

#include <kernel/log.h>
#include <kernel/string.h>

struct ustar {
    char name[100], mode[8], uid[8], gid[8], size[12], mtime[12], checksum[8];
    char type;
    char linkname[100], magic[6], version[2], uname[32], gname[32];
    char devmajor[8], devminor[8], prefix[155], pad[12];
};
_Static_assert(sizeof(struct ustar) == 512, "ustar header size");

/* Octal, optionally surrounded by blanks, ending at NUL or the field end. */
static int octal(const char *field, size_t n, u64 *out)
{
    u64 v = 0;
    size_t i = 0;
    while (i < n && field[i] == ' ') i++;
    for (; i < n && field[i] && field[i] != ' '; i++) {
        if (field[i] < '0' || field[i] > '7' || v >> 60) return -EINVAL;
        v = v * 8 + (u64)(field[i] - '0');
    }
    *out = v;
    return 0;
}
static bool checksum_ok(const struct ustar *h)
{
    const u8 *p = (const u8 *)h;
    u64 want;
    u32 sum = 0;
    for (size_t i = 0; i < sizeof(*h); i++)
        sum += i >= offsetof(struct ustar, checksum) && i < offsetof(struct ustar, type) ? ' ' : p[i];
    return !octal(h->checksum, sizeof(h->checksum), &want) && sum == want;
}
/* Appends the components of `field` to an absolute path; refuses "..". */
static int append(char *path, size_t *len, const char *field, size_t n)
{
    n = strnlen(field, n);
    for (size_t i = 0; i < n;) {
        size_t c = 0;
        while (i + c < n && field[i + c] != '/') c++;
        const char *s = field + i;
        i += c + 1;
        if (c == 0 || (c == 1 && s[0] == '.')) continue;
        if (c == 2 && s[0] == '.' && s[1] == '.') return -EINVAL;
        if (*len + c + 2 > MINIOS_PATH_MAX) return -ENAMETOOLONG;
        path[(*len)++] = '/';
        memcpy(path + *len, s, c);
        path[*len += c] = 0;
    }
    return 0;
}
static int make_parents(char *path)
{
    for (char *p = path + 1; (p = strchr(p, '/')); p++) {
        *p = 0;
        int err = vfs_mkdir(path, 0755);
        *p = '/';
        if (err && err != -EEXIST) return err;
    }
    return 0;
}
static int write_file(const char *path, const u8 *data, u64 size)
{
    struct file *f = file_open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (IS_ERR(f)) return (int)PTR_ERR(f);
    int err = 0;
    for (u64 done = 0; done < size && !err;) {
        ssize_t n = file_write_at(f, data + done, (size_t)MIN(size - done, (u64)65536), done);
        if (n <= 0) err = n ? (int)n : -EIO;
        else done += (u64)n;
        cond_resched();
    }
    file_put(f);
    return err;
}
static int set_attributes(const char *path, u32 mode, u32 uid, u32 gid, u64 mtime)
{
    struct path p;
    int err = path_lookup(path, 0, &p);
    if (err) return err;
    struct vattr attr = {
        .mask = ATTR_UID | ATTR_GID | ATTR_ATIME | ATTR_MTIME,
        .mode = mode & 07777, .uid = uid, .gid = gid,
        .atime = (s64)MIN(mtime, (u64)INT64_MAX / NSEC_PER_SEC) * (s64)NSEC_PER_SEC,
    };
    attr.mtime = attr.atime;
    if (!S_ISLNK(p.dentry->vnode->mode)) attr.mask |= ATTR_MODE;
    err = vfs_setattr(&p, p.dentry->vnode, &attr);
    path_put(&p);
    return err;
}

static int unpack_entry(const struct ustar *h, const u8 *data, u64 size, char *path, char *target)
{
    u64 mode, uid, gid, mtime;
    size_t len = 0;
    int err;
    if (octal(h->mode, 8, &mode) || octal(h->uid, 8, &uid) || octal(h->gid, 8, &gid) ||
        octal(h->mtime, 12, &mtime))
        return -EINVAL;
    path[0] = 0;
    if (!memcmp(h->magic, "ustar", 5) && (err = append(path, &len, h->prefix, sizeof(h->prefix))))
        return err;
    if ((err = append(path, &len, h->name, sizeof(h->name)))) return err;
    if (!len) return h->type == '5' ? 0 : -EINVAL;      /* "./" is the root */
    if ((err = make_parents(path))) return err;

    switch (h->type) {
    case '5':
        err = vfs_mkdir(path, 0755);
        if (err == -EEXIST) err = 0;
        break;
    case '0': case 0: case '7':
        err = write_file(path, data, size);
        break;
    case '2': {
        size_t n = strnlen(h->linkname, sizeof(h->linkname));
        memcpy(target, h->linkname, n);
        target[n] = 0;
        err = vfs_symlink(target, path);
        if (err == -EEXIST && !(err = vfs_unlink(path))) err = vfs_symlink(target, path);
        break;
    }
    case '1': {
        size_t n = 0;
        target[0] = 0;
        err = append(target, &n, h->linkname, sizeof(h->linkname));
        return err ? err : vfs_link(target, path);     /* attributes are shared */
    }
    case '6':
        err = vfs_mknod(path, S_IFIFO | 0600, 0);
        break;
    default:
        kwarn("%s: entry type '%c' skipped", path, h->type >= ' ' && h->type < 127 ? h->type : '?');
        return 0;
    }
    return err ? err : set_attributes(path, (u32)mode, (u32)uid, (u32)gid, mtime);
}

int initrd_unpack(const void *data, size_t size)
{
    const u8 *p = data;
    size_t at = 0;
    unsigned count = 0;
    int err = 0;
    char *path = kmalloc(MINIOS_PATH_MAX), *target = kmalloc(MINIOS_PATH_MAX);
    if (!path || !target) err = -ENOMEM;
    while (!err && size - at >= sizeof(struct ustar)) {
        const struct ustar *h = (const struct ustar *)(p + at);
        u64 bytes;
        if (!h->name[0] && !h->prefix[0]) break;        /* end of the archive */
        if (!checksum_ok(h) || octal(h->size, sizeof(h->size), &bytes)) {
            err = -EINVAL;
            break;
        }
        at += sizeof(*h);
        /* Links and directories may carry a size that is not followed by data. */
        if (h->type == '1' || h->type == '2' || h->type == '5' || h->type == '6') bytes = 0;
        if (bytes > size - at) {
            err = -EINVAL;
            break;
        }
        err = unpack_entry(h, p + at, bytes, path, target);
        if (err) kerr("%s: error %d", path, err);
        at += (size_t)MIN(ALIGN_UP(bytes, 512), (u64)(size - at));
        count++;
        cond_resched();
    }
    if (err) kerr("damaged archive at offset %zu: error %d", at, err);
    else kinfo("unpacked %u entries", count);
    kfree(path);
    kfree(target);
    return err;
}
