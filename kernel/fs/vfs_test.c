/* VFS and tmpfs semantics. */
#include "test_util.h"

#include <kernel/log.h>

#define ENTER() KEXPECT_EQ(kt_enter(), 0)
#define LEAVE() KEXPECT_EQ(kt_leave(), 0)

static int lookup_err(const char *path, u32 flags)
{
    struct path p;
    int err = path_lookup(path, flags, &p);
    path_put(&p);
    return err;
}
static char text_buf[MINIOS_PATH_MAX];
static const char *cwd_text(void)
{
    char *s = path_to_string(&current_proc->cwd, text_buf, sizeof(text_buf));
    return IS_ERR(s) ? "error" : s;
}
static const char *resolved(const char *path)
{
    struct path p;
    if (path_lookup(path, LOOKUP_FOLLOW, &p)) return "error";
    char *s = path_to_string(&p, text_buf, sizeof(text_buf));
    path_put(&p);
    return IS_ERR(s) ? "error" : s;
}

KTEST(vfs_paths)
{
    ENTER();
    KEXPECT(!strcmp(cwd_text(), "/kt"));
    KEXPECT_EQ(vfs_mkdir("a", 0755), 0);
    KEXPECT_EQ(vfs_mkdir("a/b/", 0755), 0);             /* trailing slash is fine */
    KEXPECT_EQ(vfs_mkdir("a/b/c", 0755), 0);
    KEXPECT_EQ(kt_write("a/f", "x"), 0);
    KEXPECT(!strcmp(resolved("/kt//a/./b/../b///c/"), "/kt/a/b/c"));
    KEXPECT(!strcmp(resolved("../../../.."), "/"));
    KEXPECT(!strcmp(resolved("/.."), "/"));
    KEXPECT(!strcmp(resolved("/kt/.."), "/"));          /* up across the mount */
    KEXPECT(!strcmp(resolved("a/b/c/../../../a"), "/kt/a"));
    KEXPECT_EQ(lookup_err("", 0), -ENOENT);
    KEXPECT_EQ(lookup_err("a/x/..", 0), -ENOENT);
    KEXPECT_EQ(lookup_err("a/f/", 0), -ENOTDIR);
    KEXPECT_EQ(lookup_err("a/f/.", 0), -ENOTDIR);
    KEXPECT_EQ(lookup_err("a/f/..", 0), -ENOTDIR);
    KEXPECT_EQ(lookup_err("a/f/x", 0), -ENOTDIR);
    KEXPECT_EQ(lookup_err("a/f", LOOKUP_DIRECTORY), -ENOTDIR);
    KEXPECT_EQ(vfs_mkdir("a", 0755), -EEXIST);
    KEXPECT_EQ(vfs_mkdir("a/f", 0755), -EEXIST);
    KEXPECT_EQ(vfs_mkdir("/", 0755), -EEXIST);
    KEXPECT_EQ(vfs_mkdir(".", 0755), -EEXIST);
    KEXPECT_EQ(vfs_mkdir("a/..", 0755), -EEXIST);
    KEXPECT_EQ(vfs_mkdir("no/dir", 0755), -ENOENT);
    KEXPECT_EQ(vfs_rmdir("a/."), -EINVAL);
    KEXPECT_EQ(vfs_rmdir("a/b/.."), -ENOTEMPTY);
    KEXPECT_EQ(vfs_rmdir("/"), -EBUSY);
    KEXPECT_EQ(vfs_rmdir("a"), -ENOTEMPTY);
    KEXPECT_EQ(vfs_rmdir("a/f"), -ENOTDIR);
    KEXPECT_EQ(vfs_unlink("a/b"), -EISDIR);
    KEXPECT_EQ(vfs_unlink("a/f/"), -ENOTDIR);
    KEXPECT_EQ(vfs_unlink("a/none"), -ENOENT);
    KEXPECT_EQ(kt_open("a/new/", O_WRONLY | O_CREAT), -EISDIR);
    KEXPECT_EQ(kt_open("a/f/", O_RDONLY), -ENOTDIR);
    char name[8];
    struct path dir;
    KEXPECT_EQ(path_lookup_parent("a/b/c", &dir, name, sizeof(name)), 0);
    KEXPECT(!strcmp(name, "c") && dir.dentry->len == 1 && dir.dentry->name[0] == 'b');
    path_put(&dir);
    KEXPECT_EQ(path_lookup_parent("a/longername", &dir, name, sizeof(name)), -ENAMETOOLONG);
    KEXPECT_EQ(path_lookup_parent("a/..", &dir, name, sizeof(name)), -EINVAL);
    LEAVE();
}

KTEST(vfs_name_limits)
{
    static char path[MINIOS_PATH_MAX + 8];
    ENTER();
    memset(path, 'n', 256);
    path[255] = 0;
    KEXPECT_EQ(kt_write(path, "long"), 0);
    KEXPECT(!strcmp(kt_read(path), "long"));
    path[255] = 'n';
    path[256] = 0;
    KEXPECT_EQ(kt_write(path, "x"), -ENAMETOOLONG);
    for (unsigned i = 0; i < MINIOS_PATH_MAX; i++) path[i] = i % 2 ? '/' : '.';
    path[MINIOS_PATH_MAX - 1] = 0;
    KEXPECT_EQ(lookup_err(path, 0), 0);                 /* 1023 characters */
    path[MINIOS_PATH_MAX - 1] = '/';
    path[MINIOS_PATH_MAX] = 0;
    KEXPECT_EQ(lookup_err(path, 0), -ENAMETOOLONG);
    LEAVE();
}

KTEST(vfs_symlinks)
{
    ENTER();
    KEXPECT_EQ(vfs_mkdir("d", 0755), 0);
    KEXPECT_EQ(kt_write("d/f", "data"), 0);
    KEXPECT_EQ(vfs_symlink("d", "rel"), 0);
    KEXPECT_EQ(vfs_symlink("/kt/d/f", "abs"), 0);
    KEXPECT_EQ(vfs_symlink("../kt/rel/f", "twice"), 0);
    KEXPECT_EQ(vfs_symlink("d/", "slash"), 0);
    KEXPECT_EQ(vfs_symlink("loop2", "loop1"), 0);
    KEXPECT_EQ(vfs_symlink("loop1", "loop2"), 0);
    KEXPECT_EQ(vfs_symlink("d/created", "dangling"), 0);
    KEXPECT(!strcmp(kt_read("rel/f"), "data"));
    KEXPECT(!strcmp(kt_read("abs"), "data"));
    KEXPECT(!strcmp(kt_read("twice"), "data"));
    KEXPECT(!strcmp(kt_read("slash/f"), "data"));
    KEXPECT(!strcmp(resolved("rel/.."), "/kt"));
    KEXPECT_EQ(lookup_err("loop1", LOOKUP_FOLLOW), -ELOOP);
    KEXPECT_EQ(lookup_err("loop1/x", 0), -ELOOP);
    KEXPECT_EQ(lookup_err("loop1", 0), 0);
    KEXPECT_EQ(lookup_err("dangling", LOOKUP_FOLLOW), -ENOENT);
    KEXPECT_EQ(lookup_err("abs/", 0), -ENOTDIR);
    struct stat st;
    KEXPECT_EQ(kt_stat("rel", &st), 0);
    KEXPECT(S_ISLNK(st.st_mode) && st.st_size == 1);
    KEXPECT_EQ(kt_stat("rel/", &st), 0);
    KEXPECT(S_ISDIR(st.st_mode));
    KEXPECT_EQ(vfs_symlink("", "x"), -ENOENT);
    KEXPECT_EQ(vfs_symlink("x", "rel"), -EEXIST);
    KEXPECT_EQ(vfs_mkdir("dangling", 0755), -EEXIST);
    KEXPECT_EQ(vfs_rmdir("rel"), -ENOTDIR);
    KEXPECT_EQ(kt_open("rel", O_RDONLY | O_NOFOLLOW), -ELOOP);
    KEXPECT_EQ(kt_open("rel/f", O_RDONLY | O_NOFOLLOW), 0);
    KEXPECT_EQ(kt_open("dangling", O_WRONLY | O_CREAT | O_EXCL), -EEXIST);
    KEXPECT_EQ(kt_write("dangling", "through"), 0);     /* creates the target */
    KEXPECT(!strcmp(kt_read("d/created"), "through"));
    KEXPECT_EQ(vfs_unlink("abs"), 0);                   /* the link, not the file */
    KEXPECT(!strcmp(kt_read("d/f"), "data"));
    /* A chain of 40 links is allowed, 41 are not. */
    char from[16], to[16] = "d/f";
    for (int i = 1; i <= 41; i++) {
        snprintf(from, sizeof(from), "c%d", i);
        KEXPECT_EQ(vfs_symlink(to, from), 0);
        strlcpy(to, from, sizeof(to));
    }
    KEXPECT(!strcmp(kt_read("c40"), "data"));
    KEXPECT_EQ(lookup_err("c41", LOOKUP_FOLLOW), -ELOOP);
    LEAVE();
}

KTEST(vfs_open_flags)
{
    ENTER();
    KEXPECT_EQ(kt_open("f", O_RDONLY), -ENOENT);
    KEXPECT_EQ(kt_open("f", O_ACCMODE), -EINVAL);
    KEXPECT_EQ(kt_open("f", O_RDWR | O_CREAT | O_EXCL), 0);
    KEXPECT_EQ(kt_open("f", O_RDWR | O_CREAT | O_EXCL), -EEXIST);
    KEXPECT_EQ(kt_open("f", O_RDONLY | O_DIRECTORY), -ENOTDIR);
    KEXPECT_EQ(kt_open(".", O_RDONLY | O_DIRECTORY), 0);
    KEXPECT_EQ(kt_open(".", O_WRONLY), -EISDIR);
    KEXPECT_EQ(kt_open("/", O_RDONLY | O_CREAT), -EISDIR);
    KEXPECT_EQ(kt_open("x", O_CREAT | O_DIRECTORY), -EINVAL);
    KEXPECT_EQ(kt_write("f", "0123456789"), 0);
    struct file *a = file_open("f", O_WRONLY | O_APPEND, 0);
    struct file *b = file_open("f", O_RDWR, 0);
    KEXPECT(!IS_ERR(a) && !IS_ERR(b));
    KEXPECT_EQ(file_write_at(a, "ab", 2, 0), 2);        /* append ignores the offset */
    KEXPECT_EQ(file_write_at(b, "XY", 2, 3), 2);
    KEXPECT(!strcmp(kt_read("f"), "012XY56789ab"));
    file_put(a);
    file_put(b);
    KEXPECT_EQ(kt_open("f", O_WRONLY | O_TRUNC), 0);
    struct stat st;
    KEXPECT_EQ(kt_stat("f", &st), 0);
    KEXPECT_EQ(st.st_size, 0);
    LEAVE();
}

KTEST(vfs_permissions)
{
    /* uid 10 gid 20 owns the file; 11/20 is in the group; 12/30 is not. */
    static const struct { u32 uid, gid; int shift; } who[] = {{10, 20, 6}, {11, 20, 3}, {12, 30, 0}};
    ENTER();
    KEXPECT_EQ(kt_write("f", "secret"), 0);
    KEXPECT_EQ(kt_chown("f", 10, 20), 0);
    struct path p;
    KEXPECT_EQ(path_lookup("f", 0, &p), 0);
    struct vnode *vn = p.dentry->vnode;
    for (u32 mode = 0; mode < 512; mode++) {
        KEXPECT_EQ(kt_chmod("f", mode), 0);
        for (unsigned i = 0; i < ARRAY_SIZE(who); i++) {
            kt_user(who[i].uid, who[i].gid);
            for (u32 want = 1; want < 8; want++) {
                bool allowed = ((mode >> who[i].shift) & want) == want;
                KEXPECT_EQ(vfs_permission(vn, want), allowed ? 0 : -EACCES);
            }
        }
        kt_user(0, 0);
        KEXPECT_EQ(vfs_permission(vn, R_OK | W_OK), 0);
        KEXPECT_EQ(vfs_permission(vn, X_OK), mode & 0111 ? 0 : -EACCES);
    }
    path_put(&p);

    /* Supplementary groups, and opening for each access mode. */
    KEXPECT_EQ(kt_chmod("f", 0640), 0);
    kt_user(12, 30);
    KEXPECT_EQ(kt_open("f", O_RDONLY), -EACCES);
    current_proc->cred.ngroups = 1;
    current_proc->cred.groups[0] = 20;
    KEXPECT_EQ(kt_open("f", O_RDONLY), 0);
    KEXPECT_EQ(kt_open("f", O_RDWR), -EACCES);
    KEXPECT_EQ(kt_open("f", O_RDONLY | O_TRUNC), -EACCES);
    kt_user(0, 0);

    /* Search permission is needed on every directory of the path. */
    KEXPECT_EQ(vfs_mkdir("p", 0755), 0);
    KEXPECT_EQ(vfs_mkdir("p/q", 0755), 0);
    KEXPECT_EQ(kt_write("p/q/f", "x"), 0);
    KEXPECT_EQ(kt_chmod("p", 0744), 0);
    kt_user(12, 30);
    KEXPECT_EQ(kt_open("p/q/f", O_RDONLY), -EACCES);
    KEXPECT_EQ(lookup_err("p/q", 0), -EACCES);
    KEXPECT_EQ(lookup_err("p/..", 0), -EACCES);
    KEXPECT_EQ(kt_open("p", O_RDONLY), 0);              /* but it may be listed */
    KEXPECT_EQ(kt_write("nope", "x"), -EACCES);
    KEXPECT_EQ(vfs_mkdir("nope", 0755), -EACCES);
    KEXPECT_EQ(vfs_unlink("f"), -EACCES);
    KEXPECT_EQ(vfs_mknod("null", S_IFCHR | 0666, 1), -EPERM);
    LEAVE();
}

KTEST(vfs_ownership)
{
    struct stat st;
    ENTER();
    KEXPECT_EQ(vfs_mkdir("t", 0777), 0);
    KEXPECT_EQ(kt_chmod("t", 01777), 0);
    kt_user(10, 20);
    current_proc->umask = 027;
    KEXPECT_EQ(kt_open("t/f", O_WRONLY | O_CREAT), 0);
    KEXPECT_EQ(kt_stat("t/f", &st), 0);
    KEXPECT_EQ(st.st_mode, S_IFREG | 0640);
    KEXPECT(st.st_uid == 10 && st.st_gid == 20);
    KEXPECT_EQ(vfs_mkdir("t/d", 0777), 0);
    KEXPECT_EQ(kt_stat("t/d", &st), 0);
    KEXPECT_EQ(st.st_mode, S_IFDIR | 0750);
    KEXPECT_EQ(kt_chown("t/f", 11, (u32)-1), -EPERM);
    KEXPECT_EQ(kt_chown("t/f", (u32)-1, 30), -EPERM);
    KEXPECT_EQ(kt_chown("t/f", 10, 20), 0);
    KEXPECT_EQ(kt_chmod("t/f", 0666), 0);
    /* Sticky: others may write the file but not remove or rename it. */
    kt_user(11, 20);
    KEXPECT_EQ(kt_chmod("t/f", 0777), -EPERM);
    KEXPECT_EQ(vfs_unlink("t/f"), -EPERM);
    KEXPECT_EQ(vfs_rename("t/f", "t/g"), -EPERM);
    KEXPECT_EQ(kt_write("t/mine", "x"), 0);
    KEXPECT_EQ(vfs_rename("t/mine", "t/f"), -EPERM);    /* would delete t/f */
    KEXPECT_EQ(vfs_rename("t/mine", "t/mine2"), 0);
    KEXPECT_EQ(vfs_unlink("t/mine2"), 0);
    kt_user(0, 0);
    /* Changing owner or content drops set-id bits; setgid directories hand
     * their group to what is created in them. */
    KEXPECT_EQ(kt_chmod("t/f", 06777), 0);
    kt_user(11, 21);
    KEXPECT_EQ(kt_write("t/f", "patched"), 0);
    KEXPECT_EQ(kt_stat("t/f", &st), 0);
    KEXPECT_EQ(st.st_mode & 07777, 0777);
    kt_user(0, 0);
    KEXPECT_EQ(kt_chmod("t/f", 04755), 0);
    KEXPECT_EQ(kt_chown("t/f", 5, 5), 0);
    KEXPECT_EQ(kt_stat("t/f", &st), 0);
    KEXPECT_EQ(st.st_mode & 07777, 0755);
    KEXPECT_EQ(kt_chown("t", 0, 77), 0);
    KEXPECT_EQ(kt_chmod("t", 03777), 0);
    current_proc->umask = 022;
    KEXPECT_EQ(vfs_mkdir("t/sub", 0755), 0);
    KEXPECT_EQ(kt_stat("t/sub", &st), 0);
    KEXPECT(st.st_gid == 77 && (st.st_mode & S_ISGID));
    LEAVE();
}

KTEST(vfs_rename)
{
    struct stat st, st2;
    ENTER();
    KEXPECT_EQ(vfs_mkdir("d1", 0755), 0);
    KEXPECT_EQ(vfs_mkdir("d1/sub", 0755), 0);
    KEXPECT_EQ(vfs_mkdir("d2", 0755), 0);
    KEXPECT_EQ(vfs_mkdir("full", 0755), 0);
    KEXPECT_EQ(kt_write("full/x", "x"), 0);
    KEXPECT_EQ(kt_write("f1", "one"), 0);
    KEXPECT_EQ(kt_write("f2", "two"), 0);

    KEXPECT_EQ(vfs_rename("none", "x"), -ENOENT);
    KEXPECT_EQ(vfs_rename("f1", "none/x"), -ENOENT);
    KEXPECT_EQ(vfs_rename("f1", "d1"), -EISDIR);
    KEXPECT_EQ(vfs_rename("d1", "f1"), -ENOTDIR);
    KEXPECT_EQ(vfs_rename("d1", "full"), -ENOTEMPTY);
    KEXPECT_EQ(vfs_rename("d1", "d1/sub/x"), -EINVAL);
    KEXPECT_EQ(vfs_rename("d1", "d1/x"), -EINVAL);
    KEXPECT_EQ(vfs_rename("d1/sub", "d1"), -ENOTEMPTY);
    KEXPECT_EQ(vfs_rename("f1/", "x"), -ENOTDIR);
    KEXPECT_EQ(vfs_rename("f1", "x/"), -ENOTDIR);
    KEXPECT_EQ(vfs_rename(".", "x"), -EINVAL);
    KEXPECT_EQ(vfs_rename("d1", ".."), -EINVAL);
    KEXPECT_EQ(vfs_rename("/", "x"), -EBUSY);
    KEXPECT_EQ(vfs_rename("f1", "/outside"), -EXDEV);
    KEXPECT_EQ(vfs_rename("/kt", "/kt2"), -EBUSY);      /* a mount point */

    KEXPECT_EQ(vfs_rename("f1", "f1"), 0);
    KEXPECT_EQ(vfs_rename("d1", "d1"), 0);
    KEXPECT_EQ(vfs_rename("f1", "f2"), 0);              /* replaces */
    KEXPECT(!strcmp(kt_read("f2"), "one"));
    KEXPECT_EQ(lookup_err("f1", 0), -ENOENT);
    KEXPECT_EQ(vfs_link("f2", "f3"), 0);
    KEXPECT_EQ(vfs_rename("f2", "f3"), 0);              /* same file: nothing happens */
    KEXPECT_EQ(lookup_err("f2", 0), 0);
    KEXPECT_EQ(kt_stat("f3", &st), 0);
    KEXPECT_EQ(st.st_nlink, 2);
    KEXPECT_EQ(vfs_rename("f3", "d2/f"), 0);

    KEXPECT_EQ(vfs_rename("d2", "d1/sub"), 0);          /* onto an empty directory */
    KEXPECT(!strcmp(kt_read("d1/sub/f"), "one"));
    KEXPECT_EQ(lookup_err("d2", 0), -ENOENT);
    KEXPECT(!strcmp(resolved("d1/sub/.."), "/kt/d1"));
    KEXPECT_EQ(vfs_rename("d1/sub", "moved/"), 0);
    KEXPECT(!strcmp(resolved("moved/.."), "/kt"));
    KEXPECT_EQ(kt_stat("d1", &st), 0);
    KEXPECT_EQ(kt_stat(".", &st2), 0);
    KEXPECT_EQ(st.st_nlink, 2);
    KEXPECT_EQ(st2.st_nlink, 5);                        /* d1, full, moved */
    LEAVE();
}

KTEST(vfs_links_and_unlink_open)
{
    struct stat st;
    char buf[16] = {0};
    ENTER();
    KEXPECT_EQ(kt_write("a", "keep me"), 0);
    KEXPECT_EQ(vfs_link("a", "b"), 0);
    KEXPECT_EQ(vfs_link("a", "b"), -EEXIST);
    KEXPECT_EQ(vfs_link("none", "c"), -ENOENT);
    KEXPECT_EQ(vfs_mkdir("d", 0755), 0);
    KEXPECT_EQ(vfs_link("d", "e"), -EPERM);
    KEXPECT_EQ(vfs_link("a", "/hard"), -EXDEV);
    KEXPECT_EQ(kt_stat("b", &st), 0);
    KEXPECT_EQ(st.st_nlink, 2);
    struct file *f = file_open("a", O_RDWR, 0);
    KEXPECT(!IS_ERR(f));
    KEXPECT_EQ(vfs_unlink("a"), 0);
    KEXPECT_EQ(vfs_unlink("b"), 0);
    KEXPECT_EQ(f->vnode->nlink, 0);
    KEXPECT_EQ(file_read_at(f, buf, sizeof(buf), 0), 7);
    KEXPECT(!strcmp(buf, "keep me"));
    KEXPECT_EQ(file_write_at(f, "still works", 11, 0), 11);
    KEXPECT_EQ(lookup_err("a", 0), -ENOENT);
    KEXPECT_EQ(kt_write("a", "new"), 0);                /* an unrelated file */
    KEXPECT_EQ(file_read_at(f, buf, 5, 0), 5);
    KEXPECT(!memcmp(buf, "still", 5));
    char path[64];
    KEXPECT_EQ(PTR_ERR(path_to_string(&f->path, path, sizeof(path))), -ENOENT);
    file_put(f);
    /* A removed directory that is still somebody's cwd. */
    struct path old = current_proc->cwd;
    KEXPECT_EQ(path_lookup("d", 0, &current_proc->cwd), 0);
    KEXPECT_EQ(vfs_rmdir("/kt/d"), 0);
    KEXPECT_EQ(kt_write("x", "x"), -ENOENT);
    KEXPECT_EQ(vfs_mkdir("y", 0755), -ENOENT);
    KEXPECT_EQ(lookup_err("z", 0), -ENOENT);
    KEXPECT_EQ(lookup_err("../a", 0), 0);
    path_put(&current_proc->cwd);
    current_proc->cwd = old;
    LEAVE();
}

KTEST(tmpfs_contents)
{
    static u8 page[8192], back[8192];
    struct stat st;
    ENTER();
    struct file *f = file_open("sparse", O_RDWR | O_CREAT, 0644);
    KEXPECT(!IS_ERR(f));
    for (unsigned i = 0; i < sizeof(page); i++) page[i] = (u8)(i * 7 + 1);
    /* Bytes far apart use two pages, the hole reads as zero. */
    u64 far = 5ull << 32;
    KEXPECT_EQ(file_write_at(f, page, 100, 0), 100);
    KEXPECT_EQ(file_write_at(f, page, 8192, far + 5), 8192);
    vfs_stat(f->vnode, &st);
    KEXPECT_EQ(st.st_size, far + 5 + 8192);
    KEXPECT_EQ(st.st_blocks, 4 * 8);
    KEXPECT_EQ(file_read_at(f, back, 8192, far + 5), 8192);
    KEXPECT(!memcmp(page, back, 8192));
    KEXPECT_EQ(file_read_at(f, back, 200, 50), 200);
    KEXPECT(!memcmp(page + 50, back, 50) && !back[50] && !back[199]);
    KEXPECT_EQ(file_read_at(f, back, 10, far + 5 + 8192), 0);
    KEXPECT_EQ(file_read_at(f, back, 100, far + 8192), 5);
    /* Shrinking and growing again must not bring old data back. */
    KEXPECT_EQ(vfs_truncate(&f->path, f->vnode, 10), 0);
    KEXPECT_EQ(vfs_truncate(&f->path, f->vnode, 5000), 0);
    KEXPECT_EQ(file_read_at(f, back, 100, 0), 100);
    KEXPECT(!memcmp(page, back, 10));
    for (unsigned i = 10; i < 100; i++) KEXPECT_EQ(back[i], 0);
    vfs_stat(f->vnode, &st);
    KEXPECT_EQ(st.st_blocks, 8);
    KEXPECT_EQ(vfs_truncate(&f->path, f->vnode, 1ull << 63), -EFBIG);
    KEXPECT_EQ(file_write_at(f, page, 100, INT64_MAX - 10), 10);
    KEXPECT_EQ(file_write_at(f, page, 1, INT64_MAX), -EFBIG);
    KEXPECT_EQ(vfs_truncate(&f->path, f->vnode, 0), 0);
    file_put(f);

    /* The size limit of the mount (4 MiB) holds, and space comes back. */
    f = file_open("big", O_RDWR | O_CREAT, 0644);
    KEXPECT(!IS_ERR(f));
    u64 pos = 0;
    ssize_t n;
    while ((n = file_write_at(f, page, sizeof(page), pos)) > 0) pos += (u64)n;
    KEXPECT_EQ(n, -ENOSPC);
    KEXPECT_EQ(pos, 4u << 20);
    struct statfs fs;
    KEXPECT_EQ(vfs_statfs(f->vnode, 0, &fs), 0);
    KEXPECT(fs.f_bfree == 0 && fs.f_blocks == 1024 && !strcmp(fs.f_fstype, "tmpfs"));
    KEXPECT_EQ(vfs_unlink("big"), 0);
    file_put(f);
    KEXPECT_EQ(kt_write("small", "fits"), 0);
    LEAVE();
}

KTEST(tmpfs_options)
{
    static const char *const bad[] = {"size=", "size=0", "size=12q", "size=101%", "mode=99",
                                      "mode=17777", "bogus=1", "size", "size=99999999999g"};
    struct stat st;
    ENTER();
    KEXPECT_EQ(vfs_mkdir("m", 0755), 0);
    for (unsigned i = 0; i < ARRAY_SIZE(bad); i++)
        KEXPECT(vfs_mount("t", "m", "tmpfs", 0, bad[i]) < 0);
    KEXPECT_EQ(vfs_mount("t", "m", "tmpfs", 0, "size=64k,mode=1777,uid=7,gid=8"), 0);
    KEXPECT_EQ(kt_stat("m", &st), 0);
    KEXPECT(st.st_mode == (S_IFDIR | 01777) && st.st_uid == 7 && st.st_gid == 8);
    KEXPECT_EQ(vfs_umount("m", 0), 0);
    LEAVE();
}

/* --- readdir ------------------------------------------------------------------ */
struct listing {
    char names[1500];
    u64 cookies[300];
    unsigned count, limit;
};
static bool collect(void *ctx, const char *name, size_t len, u64 ino, u8 type, u64 next)
{
    struct listing *l = ctx;
    if (l->count == l->limit) return false;
    strlcat(l->names, " ", sizeof(l->names));
    size_t n = strlen(l->names);
    memcpy(l->names + n, name, len);
    l->names[n + len] = 0;
    l->cookies[l->count++] = next;
    return true;
}
KTEST(vfs_readdir)
{
    static struct listing l;
    ENTER();
    KEXPECT_EQ(vfs_mkdir("d", 0755), 0);
    struct file *f = file_open("d", O_RDONLY, 0);
    KEXPECT(!IS_ERR(f));
    l = (struct listing){.limit = 300};
    KEXPECT_EQ(vfs_readdir(f, collect, &l), 0);
    KEXPECT(!strcmp(l.names, " . .."));
    KEXPECT_EQ(kt_write("d/a", ""), 0);
    KEXPECT_EQ(vfs_mkdir("d/b", 0755), 0);
    KEXPECT_EQ(vfs_symlink("a", "d/c"), 0);
    KEXPECT_EQ(kt_write("d/e", ""), 0);
    /* One entry per call gives the same list as one big call. */
    f->pos = 0;
    l = (struct listing){.limit = 0};
    for (int i = 0; i < 10; i++) {
        l.limit = l.count + 1;
        KEXPECT_EQ(vfs_readdir(f, collect, &l), 0);
    }
    KEXPECT(!strcmp(l.names, " . .. a b c e"));
    /* Cookies survive removal of entries around them. */
    KEXPECT_EQ(vfs_unlink("d/a"), 0);
    KEXPECT_EQ(vfs_rmdir("d/b"), 0);
    KEXPECT_EQ(kt_write("d/g", ""), 0);
    f->pos = l.cookies[3];                              /* after "b" */
    l = (struct listing){.limit = 300};
    KEXPECT_EQ(vfs_readdir(f, collect, &l), 0);
    KEXPECT(!strcmp(l.names, " c e g"));
    file_put(f);
    f = file_open("d/e", O_RDONLY, 0);
    KEXPECT_EQ(vfs_readdir(f, collect, &l), -ENOTDIR);
    file_put(f);
    LEAVE();
}

/* --- Mounts ---------------------------------------------------------------------- */
KTEST(vfs_mounts)
{
    struct stat outer, inner;
    ENTER();
    KEXPECT_EQ(vfs_mkdir("m", 0700), 0);
    KEXPECT_EQ(kt_write("m/hidden", "below"), 0);
    KEXPECT_EQ(kt_write("f", "x"), 0);
    KEXPECT_EQ(vfs_mount("t", "m", "nosuchfs", 0, NULL), -ENODEV);
    KEXPECT_EQ(vfs_mount("t", "none", "tmpfs", 0, NULL), -ENOENT);
    KEXPECT_EQ(vfs_mount("t", "f", "tmpfs", 0, NULL), -ENOTDIR);
    KEXPECT_EQ(vfs_mount("t", "m", "tmpfs", 0x800, NULL), -EINVAL);
    KEXPECT_EQ(kt_stat("m", &outer), 0);
    KEXPECT_EQ(vfs_mount("t", "m", "tmpfs", 0, "size=1m"), 0);
    KEXPECT_EQ(kt_stat("m", &inner), 0);
    KEXPECT(outer.st_dev != inner.st_dev);
    KEXPECT_EQ(lookup_err("m/hidden", 0), -ENOENT);
    KEXPECT_EQ(kt_write("m/top", "above"), 0);
    KEXPECT(!strcmp(resolved("m/top"), "/kt/m/top"));
    KEXPECT(!strcmp(resolved("m/../f"), "/kt/f"));
    KEXPECT_EQ(vfs_rename("f", "m/f"), -EXDEV);
    KEXPECT_EQ(vfs_rmdir("m"), -EBUSY);
    KEXPECT_EQ(vfs_rename("m", "n"), -EBUSY);
    /* Mounts stack; the last one is on top. */
    KEXPECT_EQ(vfs_mount("t2", "m", "tmpfs", 0, "size=1m"), 0);
    KEXPECT_EQ(lookup_err("m/top", 0), -ENOENT);
    KEXPECT_EQ(vfs_umount("m", 0), 0);
    KEXPECT(!strcmp(kt_read("m/top"), "above"));
    /* Busy: open file, working directory, unlinked open file, inner mount. */
    struct file *f = file_open("m/top", O_RDWR, 0);
    KEXPECT_EQ(vfs_umount("m", 0), -EBUSY);
    KEXPECT_EQ(vfs_unlink("m/top"), 0);
    KEXPECT_EQ(vfs_umount("m", 0), -EBUSY);
    file_put(f);
    KEXPECT_EQ(vfs_mkdir("m/in", 0755), 0);
    KEXPECT_EQ(vfs_mount("t3", "m/in", "tmpfs", 0, "size=1m"), 0);
    KEXPECT_EQ(vfs_umount("m", 0), -EBUSY);
    KEXPECT_EQ(vfs_umount("m/in", 0), 0);
    struct path old = current_proc->cwd;
    KEXPECT_EQ(path_lookup("m/in", 0, &current_proc->cwd), 0);
    KEXPECT_EQ(vfs_umount("/kt/m", 0), -EBUSY);
    path_put(&current_proc->cwd);
    current_proc->cwd = old;
    KEXPECT_EQ(vfs_umount("m/in", 0), -EINVAL);         /* not a mount point */
    KEXPECT_EQ(vfs_umount("m", 0), 0);
    KEXPECT(!strcmp(kt_read("m/hidden"), "below"));
    KEXPECT_EQ(vfs_umount("/", 0), -EBUSY);
    LEAVE();
}

KTEST(vfs_mount_flags)
{
    ENTER();
    KEXPECT_EQ(vfs_mkdir("m", 0755), 0);
    KEXPECT_EQ(vfs_mount("t", "m", "tmpfs", MS_NOEXEC | MS_NODEV, "size=1m"), 0);
    KEXPECT_EQ(kt_write("m/f", "text"), 0);
    KEXPECT_EQ(kt_chmod("m/f", 0755), 0);
    struct path p;
    KEXPECT_EQ(path_lookup("m/f", 0, &p), 0);
    KEXPECT_EQ(vfs_permission(p.dentry->vnode, X_OK), -EACCES);
    path_put(&p);
    /* Read-only while a file is open for writing is refused. */
    struct file *f = file_open("m/f", O_RDWR, 0);
    KEXPECT_EQ(vfs_mount(NULL, "m", NULL, MS_REMOUNT | MS_RDONLY, NULL), -EBUSY);
    file_put(f);
    KEXPECT_EQ(vfs_mount(NULL, "m/f", NULL, MS_REMOUNT | MS_RDONLY, NULL), -EINVAL);
    KEXPECT_EQ(vfs_mount(NULL, "m", NULL, MS_REMOUNT | MS_RDONLY, NULL), 0);
    KEXPECT(!strcmp(kt_read("m/f"), "text"));
    KEXPECT_EQ(kt_open("m/f", O_RDWR), -EROFS);
    KEXPECT_EQ(kt_open("m/f", O_RDONLY | O_TRUNC), -EROFS);
    KEXPECT_EQ(kt_open("m/new", O_RDONLY | O_CREAT), -EROFS);
    KEXPECT_EQ(vfs_mkdir("m/new", 0755), -EROFS);
    KEXPECT_EQ(vfs_mkdir("m/f", 0755), -EEXIST);
    KEXPECT_EQ(vfs_unlink("m/f"), -EROFS);
    KEXPECT_EQ(vfs_rename("m/f", "m/g"), -EROFS);
    KEXPECT_EQ(vfs_symlink("x", "m/l"), -EROFS);
    KEXPECT_EQ(kt_chmod("m/f", 0600), -EROFS);
    KEXPECT_EQ(vfs_mount(NULL, "m", NULL, MS_REMOUNT, NULL), 0);
    KEXPECT_EQ(vfs_unlink("m/f"), 0);
    KEXPECT_EQ(vfs_umount("m", 0), 0);
    LEAVE();
}

KTEST(vfs_bind_mounts)
{
    ENTER();
    KEXPECT_EQ(vfs_mkdir("src", 0755), 0);
    KEXPECT_EQ(vfs_mkdir("src/sub", 0755), 0);
    KEXPECT_EQ(vfs_mkdir("dst", 0755), 0);
    KEXPECT_EQ(kt_write("src/f", "shared"), 0);
    KEXPECT_EQ(vfs_mount("src/f", "dst", NULL, MS_BIND, NULL), -ENOTDIR);
    KEXPECT_EQ(vfs_mount("src", "dst", NULL, MS_BIND | MS_RDONLY, NULL), 0);
    KEXPECT(!strcmp(kt_read("dst/f"), "shared"));
    KEXPECT_EQ(kt_write("dst/f", "x"), -EROFS);
    KEXPECT_EQ(vfs_unlink("dst/f"), -EROFS);
    KEXPECT_EQ(kt_write("src/f", "changed"), 0);        /* the source stays writable */
    KEXPECT(!strcmp(kt_read("dst/f"), "changed"));
    KEXPECT(!strcmp(resolved("dst/sub/.."), "/kt/dst"));
    KEXPECT(!strcmp(resolved("dst/.."), "/kt"));
    KEXPECT_EQ(vfs_rename("dst/f", "src/g"), -EXDEV);
    /* A mount inside the source is not visible through the bind mount. */
    KEXPECT_EQ(vfs_mount("t", "src/sub", "tmpfs", 0, "size=1m"), 0);
    KEXPECT_EQ(kt_write("src/sub/x", "x"), 0);
    KEXPECT_EQ(lookup_err("dst/sub/x", 0), -ENOENT);
    KEXPECT_EQ(vfs_umount("src/sub", 0), 0);
    struct file *f = file_open("dst/f", O_RDONLY, 0);
    KEXPECT_EQ(vfs_umount("dst", 0), -EBUSY);
    file_put(f);
    KEXPECT_EQ(vfs_umount("dst", 0), 0);
    KEXPECT_EQ(lookup_err("dst/f", 0), -ENOENT);
    LEAVE();
}

/* --- Cache ----------------------------------------------------------------------------- */
KTEST(vfs_dentry_cache)
{
    char name[16];
    ENTER();
    size_t base = dcache_count();
    for (int i = 0; i < 100; i++) {
        snprintf(name, sizeof(name), "f%d", i);
        KEXPECT_EQ(lookup_err(name, 0), -ENOENT);
        KEXPECT_EQ(lookup_err(name, 0), -ENOENT);       /* one negative entry each */
    }
    KEXPECT_EQ(dcache_count(), base + 100);
    for (int i = 0; i < 100; i += 2) {
        snprintf(name, sizeof(name), "f%d", i);
        KEXPECT_EQ(kt_write(name, "x"), 0);             /* they become positive */
        KEXPECT_EQ(lookup_err(name, 0), 0);
    }
    KEXPECT_EQ(dcache_count(), base + 100);
    struct file *f = file_open("f0", O_RDONLY, 0);
    dcache_shrink(100000);
    vnode_reap();
    KEXPECT_EQ(dcache_unused(), 0);
    KEXPECT(dcache_count() < base + 5);
    file_put(f);
    for (int i = 0; i < 100; i++) {
        snprintf(name, sizeof(name), "f%d", i);
        KEXPECT_EQ(lookup_err(name, 0), i % 2 ? -ENOENT : 0);
    }
    LEAVE();
}

/* --- Change notification and locks ------------------------------------------------------- */
KTEST(vfs_devices)
{
    struct stat st;
    char buf[64];
    ENTER();
    KEXPECT_EQ(vfs_mkdir("dev", 0755), 0);
    KEXPECT_EQ(vfs_mount("dev", "dev", "devfs", 0, NULL), 0);
    KEXPECT_EQ(kt_stat("dev/zero", &st), 0);
    KEXPECT(S_ISCHR(st.st_mode) && st.st_rdev);
    struct file *f = file_open("dev/zero", O_RDONLY, 0);
    KEXPECT(!IS_ERR(f));
    memset(buf, 1, sizeof(buf));
    KEXPECT_EQ(file_read_at(f, buf, 64, 0), 64);
    KEXPECT(!buf[0] && !buf[63]);
    file_put(f);
    f = file_open("dev/null", O_RDWR, 0);
    KEXPECT(!IS_ERR(f));
    KEXPECT_EQ(file_read_at(f, buf, 64, 0), 0);
    KEXPECT_EQ(file_write_at(f, buf, 64, 0), 64);
    file_put(f);
    f = file_open("dev/full", O_WRONLY, 0);
    KEXPECT(!IS_ERR(f));
    KEXPECT_EQ(file_write_at(f, buf, 64, 0), -ENOSPC);
    file_put(f);
    /* Nodes elsewhere reach drivers by number, unless the mount forbids it. */
    KEXPECT_EQ(vfs_mknod("z", S_IFCHR | 0666, st.st_rdev), 0);
    KEXPECT_EQ(vfs_mknod("bad", S_IFCHR | 0666, 12345), 0);
    KEXPECT_EQ(kt_open("z", O_RDONLY), 0);
    KEXPECT_EQ(kt_open("bad", O_RDONLY), -ENXIO);
    KEXPECT_EQ(vfs_mkdir("b", 0755), 0);
    KEXPECT_EQ(vfs_mount(".", "b", NULL, MS_BIND | MS_NODEV, NULL), 0);
    KEXPECT_EQ(kt_open("b/z", O_RDONLY), -EACCES);
    KEXPECT_EQ(vfs_umount("b", 0), 0);
    /* Registration while mounted, over a cached negative entry. */
    static const struct file_ops dummy = {0};
    KEXPECT_EQ(lookup_err("dev/kt/x", 0), -ENOENT);
    KEXPECT_EQ(devfs_register("kt/x", 0600, &dummy, NULL), 0);
    KEXPECT_EQ(devfs_register("kt/x", 0600, &dummy, NULL), -EEXIST);
    KEXPECT_EQ(devfs_register("kt/x/y", 0600, &dummy, NULL), -ENOTDIR);
    KEXPECT_EQ(devfs_register("kt//y", 0600, &dummy, NULL), -EINVAL);
    KEXPECT_EQ(kt_stat("dev/kt/x", &st), 0);
    KEXPECT_EQ(devfs_set_owner("kt/x", 4, 5, 0620), 0);
    KEXPECT_EQ(kt_stat("dev/kt/x", &st), 0);
    KEXPECT(st.st_mode == (S_IFCHR | 0620) && st.st_uid == 4 && st.st_gid == 5);
    KEXPECT_EQ(kt_chmod("dev/kt/x", 0666), 0);
    KEXPECT_EQ(kt_stat("dev/kt/x", &st), 0);
    KEXPECT_EQ(st.st_mode, S_IFCHR | 0666);
    f = file_open("dev/kt/x", O_RDONLY, 0);
    KEXPECT(!IS_ERR(f));
    devfs_unregister("kt/x");
    KEXPECT_EQ(lookup_err("dev/kt/x", 0), -ENOENT);
    file_put(f);
    KEXPECT_EQ(vfs_mkdir("dev/d", 0755), -EPERM);
    KEXPECT_EQ(vfs_unlink("dev/null"), -EPERM);
    devfs_unregister("kt");
    KEXPECT_EQ(vfs_umount("dev", 0), 0);
    LEAVE();
}

static int lock_result;
static struct file *lock_file;
static void locker(void *arg)
{
    lock_result = vfs_flock(lock_file, LOCK_EX);
}
KTEST(vfs_flock)
{
    ENTER();
    KEXPECT_EQ(kt_write("l", ""), 0);
    struct file *a = file_open("l", O_RDONLY, 0), *b = file_open("l", O_RDONLY, 0);
    KEXPECT_EQ(vfs_flock(a, 99), -EINVAL);
    KEXPECT_EQ(vfs_flock(a, LOCK_SH), 0);
    KEXPECT_EQ(vfs_flock(b, LOCK_SH), 0);
    KEXPECT_EQ(vfs_flock(b, LOCK_EX | LOCK_NB), -EWOULDBLOCK);
    KEXPECT_EQ(vfs_flock(a, LOCK_EX | LOCK_NB), 0);     /* b lost its lock above */
    KEXPECT_EQ(vfs_flock(b, LOCK_SH | LOCK_NB), -EWOULDBLOCK);
    lock_file = b;
    lock_result = 1;
    kthread_create("locker", locker, NULL);
    msleep(10);
    KEXPECT_EQ(lock_result, 1);
    file_put(a);                                        /* closing releases */
    msleep(10);
    KEXPECT_EQ(lock_result, 0);
    KEXPECT_EQ(vfs_flock(b, LOCK_UN), 0);
    file_put(b);
    LEAVE();
}
