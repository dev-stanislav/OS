/* Random namespace and file operations compared with a simple model.  The
 * model implements the POSIX rules in the most obvious way: a table of nodes
 * and a table of names. */
#include "test_util.h"

#include <kernel/log.h>
#include <kernel/sched.h>

#define NODES 128
#define NAMES 128
#define FILE_MAX 6000

struct mnode {
    bool used, dir;
    int nlink;                  /* files: names */
    u32 size;
    u8 data[FILE_MAX];
};
struct mname {
    bool used;
    int parent, node;
    char name;
};
static struct mnode *nodes;     /* node 0 is the root directory */
static struct mname names[NAMES];
static u32 seed;

static u32 rnd(u32 n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}
static struct mname *m_find(int parent, char name)
{
    for (int i = 0; i < NAMES; i++)
        if (names[i].used && names[i].parent == parent && names[i].name == name) return &names[i];
    return NULL;
}
static bool m_empty(int dir)
{
    for (int i = 0; i < NAMES; i++)
        if (names[i].used && names[i].parent == dir) return false;
    return true;
}
/* Paths look like "a/b/c".  Returns the parent node or -errno. */
static int m_parent(const char *path, char *last)
{
    int dir = 0;
    for (; path[1]; path += 2) {
        struct mname *n = m_find(dir, path[0]);
        if (!n) return -ENOENT;
        if (!nodes[n->node].dir) return -ENOTDIR;
        dir = n->node;
    }
    *last = path[0];
    return dir;
}
static int m_lookup(const char *path)
{
    char last;
    int dir = m_parent(path, &last);
    if (dir < 0) return dir;
    struct mname *n = m_find(dir, last);
    return n ? n->node : -ENOENT;
}
static bool m_room(void)
{
    int n = 0, k = 0;
    for (int i = 0; i < NAMES; i++) n += names[i].used;
    for (int i = 0; i < NODES; i++) k += nodes[i].used;
    return n < NAMES - 1 && k < NODES - 1;
}
static void m_add(int parent, char name, int node)
{
    for (int i = 0; i < NAMES; i++)
        if (!names[i].used) {
            names[i] = (struct mname){true, parent, node, name};
            return;
        }
}
static int m_create(const char *path, bool dir)
{
    char last;
    int parent = m_parent(path, &last);
    if (parent < 0) return parent;
    if (m_find(parent, last)) return -EEXIST;
    for (int i = 1; i < NODES; i++)
        if (!nodes[i].used) {
            memset(&nodes[i], 0, sizeof(nodes[i]));
            nodes[i].used = true;
            nodes[i].dir = dir;
            nodes[i].nlink = 1;
            m_add(parent, last, i);
            return 0;
        }
    return -ENOSPC;
}
static void m_drop(struct mname *n)
{
    struct mnode *t = &nodes[n->node];
    n->used = false;
    if (--t->nlink == 0) t->used = false;
}
static int m_remove(const char *path, bool dir)
{
    char last;
    int parent = m_parent(path, &last);
    if (parent < 0) return parent;
    struct mname *n = m_find(parent, last);
    if (!n) return -ENOENT;
    if (dir && !nodes[n->node].dir) return -ENOTDIR;
    if (!dir && nodes[n->node].dir) return -EISDIR;
    if (dir && !m_empty(n->node)) return -ENOTEMPTY;
    m_drop(n);
    return 0;
}
static int m_link(const char *from, const char *to)
{
    char last;
    int node = m_lookup(from);
    if (node < 0) return node;
    if (nodes[node].dir) return -EPERM;
    int parent = m_parent(to, &last);
    if (parent < 0) return parent;
    if (m_find(parent, last)) return -EEXIST;
    m_add(parent, last, node);
    nodes[node].nlink++;
    return 0;
}
static bool m_inside(int dir, int ancestor)
{
    while (dir != ancestor && dir) {
        int up = 0;
        for (int i = 0; i < NAMES; i++)
            if (names[i].used && names[i].node == dir) up = names[i].parent;
        dir = up;
    }
    return dir == ancestor;
}
static int m_rename(const char *from, const char *to)
{
    char a, b;
    int pa = m_parent(from, &a);
    if (pa < 0) return pa;
    int pb = m_parent(to, &b);
    if (pb < 0) return pb;
    struct mname *src = m_find(pa, a), *dst = m_find(pb, b);
    if (!src) return -ENOENT;
    bool dir = nodes[src->node].dir;
    if (dir && m_inside(pb, src->node)) return -EINVAL;
    if (dst && nodes[dst->node].dir && m_inside(pa, dst->node)) return -ENOTEMPTY;
    if (dst && dir && !nodes[dst->node].dir) return -ENOTDIR;
    if (dst && !dir && nodes[dst->node].dir) return -EISDIR;
    if (dst && dst->node == src->node) return 0;
    if (dst && nodes[dst->node].dir && !m_empty(dst->node)) return -ENOTEMPTY;
    if (dst) m_drop(dst);
    src->parent = pb;
    src->name = b;
    return 0;
}

static u8 io[FILE_MAX], back[FILE_MAX];
static int do_write(const char *path)
{
    int node = m_lookup(path), expect = node < 0 ? node : nodes[node].dir ? -EISDIR : 0;
    struct file *f = file_open(path, O_RDWR, 0);
    int got = IS_ERR(f) ? (int)PTR_ERR(f) : 0;
    if (got != expect) {
        kerr("open %s: %d, model %d", path, got, expect);
        if (!got) file_put(f);
        return -1;
    }
    if (got) return 0;
    struct mnode *m = &nodes[node];
    u32 pos = rnd(FILE_MAX), n = rnd(FILE_MAX - pos + 1);
    if (rnd(4) == 0) {
        if (vfs_truncate(&f->path, f->vnode, pos)) got = -1;
        if (pos < m->size) memset(m->data + pos, 0, m->size - pos);
        m->size = pos;
    } else {
        for (u32 i = 0; i < n; i++) io[i] = (u8)rnd(256);
        if (file_write_at(f, io, n, pos) != (ssize_t)n) got = -1;
        memcpy(m->data + pos, io, n);
        if (n && pos + n > m->size) m->size = pos + n;
    }
    file_put(f);
    return got;
}
static bool count_name(void *ctx, const char *name, size_t len, u64 ino, u8 type, u64 next)
{
    if (name[0] != '.') ++*(int *)ctx;
    return true;
}
/* The whole tree must match the model. */
static int compare(int dir, char *path, size_t len)
{
    int expected = 0, found = 0;
    struct file *f = file_open(len ? path : ".", O_RDONLY | O_DIRECTORY, 0);
    if (IS_ERR(f)) return -1;
    vfs_readdir(f, count_name, &found);
    file_put(f);
    for (int i = 0; i < NAMES; i++) {
        if (!names[i].used || names[i].parent != dir) continue;
        struct mnode *m = &nodes[names[i].node];
        struct stat st;
        size_t n = len;
        expected++;
        if (n) path[n++] = '/';
        path[n++] = names[i].name;
        path[n] = 0;
        if (kt_stat(path, &st) || !S_ISDIR(st.st_mode) != !m->dir) return -1;
        if (m->dir) {
            if (compare(names[i].node, path, n)) return -1;
            path[n] = 0;
            continue;
        }
        if (st.st_size != m->size || (int)st.st_nlink != m->nlink) return -1;
        f = file_open(path, O_RDONLY, 0);
        if (IS_ERR(f)) return -1;
        ssize_t got = file_read_at(f, back, FILE_MAX, 0);
        file_put(f);
        if (got != (ssize_t)m->size || memcmp(back, m->data, m->size)) return -1;
    }
    path[len] = 0;
    return found == expected ? 0 : -1;
}
static void random_path(char *out)
{
    unsigned depth = 1 + rnd(3);
    for (unsigned i = 0; i < depth; i++) {
        *out++ = (char)('a' + rnd(3));
        *out++ = i + 1 < depth ? '/' : 0;
    }
}

KTEST(vfs_fuzz_against_model)
{
    char a[16], b[16], where[512] = "";
    KEXPECT_EQ(kt_enter(), 0);
    nodes = vzalloc(NODES * sizeof(*nodes));
    KEXPECT(nodes != NULL);
    memset(names, 0, sizeof(names));
    nodes[0].used = nodes[0].dir = true;
    seed = 20240607;
    int bad = 0;
    for (int step = 0; step < 30000 && !bad; step++) {
        int got = 0, want = 0;
        random_path(a);
        random_path(b);
        u32 op = rnd(20);
        if (op < 6 && !m_room()) op = 6 + rnd(8);
        if (op < 3) got = vfs_mkdir(a, 0755), want = m_create(a, true);
        else if (op < 5) got = kt_open(a, O_WRONLY | O_CREAT | O_EXCL), want = m_create(a, false);
        else if (op < 6) got = vfs_link(a, b), want = m_link(a, b);
        else if (op < 8) got = vfs_unlink(a), want = m_remove(a, false);
        else if (op < 10) got = vfs_rmdir(a), want = m_remove(a, true);
        else if (op < 14) got = vfs_rename(a, b), want = m_rename(a, b);
        else if (op < 19) got = do_write(a);
        else if (rnd(8) == 0) dcache_shrink(rnd(4));
        if (got != want) {
            kerr("step %d op %u %s %s: %d, model %d", step, op, a, b, got, want);
            bad++;
        }
        if (step % 100 == 0 && compare(0, where, 0)) {
            kerr("step %d: tree differs", step);
            bad++;
        }
        cond_resched();
    }
    KEXPECT_EQ(bad, 0);
    KEXPECT_EQ(compare(0, where, 0), 0);
    vfree(nodes);
    KEXPECT_EQ(kt_leave(), 0);
}
