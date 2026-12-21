/* What the VFS, IPC and tty code needs beyond kshim: initcalls, processes
 * that can be signalled, shared memory objects, a blk_find(). */
#include "shim_vfs.h"

#include <kernel/blk.h>
#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>

extern const struct initcall __start_initcall_host[], __stop_initcall_host[];
static sysinfo_fn providers[16];
int sysinfo_register(int what, sysinfo_fn fn)
{
    if (providers[what]) return -EEXIST;
    providers[what] = fn;
    return 0;
}
ssize_t host_sysinfo(int what, void *buf, size_t size) { return providers[what](buf, size, 0); }
__weak struct block_device *blk_find(const char *name) { return NULL; }      /* or blk.c */

/* --- Processes -------------------------------------------------------------- */
#define MAX_PROCS 8
static struct process *procs[MAX_PROCS] = {&kernel_process};
struct host_thread {
    struct thread *thread;
    void (*fn)(void *);
    void *arg;
};
static struct host_thread threads[16];
struct process *process_first(void) { return procs[0]; }
struct process *process_next(struct process *p)
{
    for (int i = 0; i < MAX_PROCS; i++)
        if (procs[i] == p)
            while (++i < MAX_PROCS)
                if (procs[i]) return procs[i];
    return NULL;
}
struct process *process_find(int pid)
{
    for (struct process *p = process_first(); p; p = process_next(p))
        if (p->pid == pid) return p;
    return NULL;
}
void host_process(struct process *p, int pid, int pgid, int sid, struct process *parent)
{
    memset(p, 0, sizeof(*p));
    p->pid = pid;
    p->pgid = pgid;
    p->sid = sid;
    p->parent = parent;
    p->umask = 022;
    p->files = files_create();
    p->cwd = kernel_process.cwd;
    path_get(&p->cwd);
    for (int i = 0; i < MAX_PROCS; i++)
        if (!procs[i]) { procs[i] = p; return; }
    panic("too many processes");
}
void host_process_end(struct process *p)
{
    files_put(p->files);
    path_put(&p->cwd);
    for (int i = 0; i < MAX_PROCS; i++)
        if (procs[i] == p) procs[i] = NULL;
}
static void run_thread(void *opaque)
{
    struct host_thread *t = opaque;
    t->fn(t->arg);
    t->thread = NULL;
}
struct thread *host_thread(struct process *p, void (*fn)(void *), void *arg)
{
    struct process *saved = current->proc;
    for (unsigned i = 0; i < ARRAY_SIZE(threads); i++) {
        struct host_thread *t = &threads[i];
        if (t->thread) continue;
        t->fn = fn;
        t->arg = arg;
        current->proc = p;
        t->thread = kthread_create("test", run_thread, t);
        current->proc = saved;
        return t->thread;
    }
    panic("too many threads");
}
int signal_send_process(struct process *p, int sig)
{
    p->sig_pending |= 1ull << (sig - 1);
    if (p == current_proc && p == &kernel_process) return signal_send_thread(current, sig);
    for (unsigned i = 0; i < ARRAY_SIZE(threads); i++)
        if (threads[i].thread && threads[i].thread->proc == p)
            signal_send_thread(threads[i].thread, sig);
    return 0;
}
int signal_send_pgrp(int pgid, int sig)
{
    int found = -ESRCH;
    for (struct process *p = process_first(); p; p = process_next(p))
        if (p->pgid == pgid) found = signal_send_process(p, sig);
    return found;
}

/* --- Shared memory objects ------------------------------------------------------ */
struct vm_object *vm_object_create(const char *name, size_t size)
{
    struct vm_object *o = kzalloc(sizeof(*o));
    if (!o) return NULL;
    o->refcount = 1;
    strlcpy(o->name, name, sizeof(o->name));
    mutex_init(&o->lock);
    o->npages = DIV_ROUND_UP(size, PAGE_SIZE);
    o->pages = kcalloc(o->npages, sizeof(void *));
    if (o->pages) return o;
    kfree(o);
    return NULL;
}
void vm_object_get(struct vm_object *o) { o->refcount++; }
void vm_object_put(struct vm_object *o)
{
    if (--o->refcount) return;
    for (size_t i = 0; i < o->npages; i++)
        if (o->pages[i]) page_put(o->pages[i]);
    kfree(o->pages);
    kfree(o);
}
int vm_object_resize(struct vm_object *o, size_t size)
{
    size_t npages = DIV_ROUND_UP(size, PAGE_SIZE);
    struct page **pages = kcalloc(npages, sizeof(void *));
    if (!pages) return -ENOMEM;
    for (size_t i = 0; i < o->npages; i++) {
        if (i < npages) pages[i] = o->pages[i];
        else if (o->pages[i]) page_put(o->pages[i]);
    }
    kfree(o->pages);
    o->pages = pages;
    o->npages = npages;
    return 0;
}
struct vm_object *host_mapped;
int vm_map_object(struct vmspace *vm, vaddr_t *addr, size_t len, u32 prot, u32 flags,
                  struct vm_object *obj, u64 offset)
{
    host_mapped = obj;
    *addr = 0x10000;
    return 0;
}

void boot_progress(unsigned percent, const char *what) {}

void host_setup(void)
{
    for (const struct initcall *c = __start_initcall_host; c < __stop_initcall_host; c++) {
        int err = c->fn();
        if (err) panic("initcall %s: %d", c->name, err);
    }
    kernel_process.files = files_create();
    if (vfs_mount_root("root", "tmpfs", 0, "size=64m") || vfs_mkdir("/dev", 0755) ||
        vfs_mount("dev", "/dev", "devfs", 0, NULL))
        panic("cannot set up the root filesystem");
}
