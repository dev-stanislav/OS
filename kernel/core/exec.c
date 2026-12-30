/* Loading programs: arguments, interpreter scripts, ELF segments, the first
 * stack.
 *
 * exec_load() builds the complete address space of the new program without
 * touching the calling process: segments are file mappings that the page
 * fault handler fills on demand, the stack is written through vm_write().
 * Only when all of that has succeeded does exec_commit() swap the program
 * in, and that step cannot fail. */
#define LOG_CHANNEL "exec"
#include "proc.h"

#include <kernel/dev.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>

#ifdef __x86_64__
#define PIE_BASE 0x0000555500000000ul
#define PIE_SLOTS 0x100000ul    /* pages: 4 GiB of choice */
#define MMAP_SLOTS 0x100000ul
#else
#define PIE_BASE 0x10000000ul
#define PIE_SLOTS 0x8000ul      /* 128 MiB */
#define MMAP_SLOTS 0x4000ul
#endif
#define STACK_SLOTS 256         /* the stack top moves by up to 1 MiB */
#define STACK_INITIAL (128ul * 1024)
#define STACK_ROOM (16ul << 20) /* kept free of segments below the stack top */
#define SCRIPT_LINE 256

/* --- Arguments ------------------------------------------------------------------- */
/* What the strings and their pointers will take on the new stack. */
static size_t args_cost(const struct exec_args *a)
{
    return a->used + ((size_t)a->argc + a->envc) * sizeof(uintptr_t);
}

static int args_grow(struct exec_args *a)
{
    if (a->size >= EXEC_ARG_MAX) return -E2BIG;
    size_t size = a->size ? a->size * 2 : 1024;
    char *buf = krealloc(a->buf, size);
    if (!buf) return -ENOMEM;
    a->buf = buf;
    a->size = size;
    return 0;
}

static int args_add(struct exec_args *a, const char *s, size_t len)
{
    if (args_cost(a) + len + 1 + sizeof(uintptr_t) > EXEC_ARG_MAX) return -E2BIG;
    while (a->size - a->used < len + 1) {
        int r = args_grow(a);
        if (r) return r;
    }
    memcpy(a->buf + a->used, s, len);
    a->buf[a->used + len] = 0;
    a->used += len + 1;
    return 0;
}

static int args_add_user(struct exec_args *a, const char __user *s)
{
    for (;;) {
        size_t room = a->size - a->used;
        ssize_t n = room ? strncpy_from_user(a->buf + a->used, s, room) : -ENAMETOOLONG;
        if (n >= 0) {
            if (args_cost(a) + (size_t)n + 1 + sizeof(uintptr_t) > EXEC_ARG_MAX) return -E2BIG;
            a->used += (size_t)n + 1;
            return 0;
        }
        if (n != -ENAMETOOLONG) return (int)n;
        int r = args_grow(a);
        if (r) return r;
    }
}

static int args_vector(struct exec_args *a, char *const __user *vector, unsigned *count)
{
    if (!vector) return 0;
    for (size_t i = 0;; i++) {
        uintptr_t pointer;
        if (get_user(pointer, (const uintptr_t __user *)vector + i)) return -EFAULT;
        if (!pointer) return 0;
        int r = args_add_user(a, (const char __user *)pointer);
        if (r) return r;
        (*count)++;
    }
}

void exec_args_free(struct exec_args *a)
{
    kfree(a->buf);
    memset(a, 0, sizeof(*a));
}

int exec_args_from_user(struct exec_args *a, char *const __user *argv, char *const __user *envp)
{
    memset(a, 0, sizeof(*a));
    int r = args_vector(a, argv, &a->argc);
    if (!r) r = args_vector(a, envp, &a->envc);
    if (r) exec_args_free(a);
    return r;
}

int exec_args_from_kernel(struct exec_args *a, char *const argv[], char *const envp[])
{
    int r = 0;
    memset(a, 0, sizeof(*a));
    for (; !r && argv && *argv; argv++, a->argc += !r) r = args_add(a, *argv, strlen(*argv));
    for (; !r && envp && *envp; envp++, a->envc += !r) r = args_add(a, *envp, strlen(*envp));
    if (r) exec_args_free(a);
    return r;
}

/* "#!interpreter [argument]": the program becomes
 *     interpreter [argument] script argv[1]... */
static int args_for_script(struct exec_args *a, const char *interpreter, const char *argument,
                           const char *script)
{
    struct exec_args b = {0};
    int r = args_add(&b, interpreter, strlen(interpreter));
    if (!r && *argument) r = args_add(&b, argument, strlen(argument));
    if (!r) r = args_add(&b, script, strlen(script));
    b.argc = *argument ? 3 : 2;
    const char *s = a->buf;
    for (unsigned i = 0; !r && i < a->argc + a->envc; i++) {
        size_t len = strlen(s);
        if (i > 0 || !a->argc) {        /* argv[0] gives way to the script's path */
            r = args_add(&b, s, len);
            if (i < a->argc) b.argc++;
            else b.envc++;
        }
        s += len + 1;
    }
    if (r) {
        exec_args_free(&b);
        return r;
    }
    exec_args_free(a);
    *a = b;
    return 0;
}

/* --- Files ------------------------------------------------------------------------ */
/* A regular file the caller may execute, opened for the page fault handler
 * to read from. */
static int open_executable(const char *path, struct file **out)
{
    struct path where;
    int r = path_lookup(path, LOOKUP_FOLLOW, &where);
    if (r) return r;
    /* Decide before opening: opening a FIFO or a device has effects. */
    const struct vnode *vn = where.dentry->vnode;
    r = !S_ISREG(vn->mode) ? -EACCES : vfs_permission(vn, X_OK);
    if (!r && (where.mnt->flags & MS_NOEXEC)) r = -EACCES;
    path_put(&where);
    if (r) return r;
    struct file *f = file_open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY, 0);
    if (IS_ERR(f)) return (int)PTR_ERR(f);
    /* The name may have been replaced in between. */
    vn = f->vnode;
    r = !vn || !S_ISREG(vn->mode) ? -EACCES : vfs_permission(vn, X_OK);
    if (!r && f->path.mnt && (f->path.mnt->flags & MS_NOEXEC)) r = -EACCES;
    if (r) {
        file_put(f);
        return r;
    }
    *out = f;
    return 0;
}

/* Splits the first line of a script; false when it names no interpreter. */
static bool parse_script(char *line, size_t n, char **interpreter, char **argument)
{
    char *end = memchr(line, '\n', n);
    if (!end) {
        if (n >= SCRIPT_LINE) return false;     /* cut off: not what was meant */
        end = line + n;
    }
    while (end > line && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) end--;
    *end = 0;
    char *p = line + 2;
    while (*p == ' ' || *p == '\t') p++;
    *interpreter = p;
    while (*p && *p != ' ' && *p != '\t') p++;
    if (*p) *p++ = 0;
    while (*p == ' ' || *p == '\t') p++;
    *argument = p;
    return **interpreter != 0;
}

/* --- The image ---------------------------------------------------------------------- */
static void add_aux(struct exec_stack *st, uintptr_t type, uintptr_t value)
{
    st->aux[st->naux][0] = type;
    st->aux[st->naux++][1] = value;
}

static int build_image(struct file *f, const struct elf_image *im, const struct exec_args *args,
                       const char *execfn, struct exec_image *img)
{
    const struct cred *cred = &current_proc->cred;
    const struct vnode *vn = f->vnode;
    u32 random[4];
    u8 seed[16];
    random_bytes(random, sizeof(random));
    random_bytes(seed, sizeof(seed));

    uintptr_t bias = 0;
    if (im->pie)
        bias = PIE_BASE + ((uintptr_t)(random[0] % PIE_SLOTS) << PAGE_SHIFT) - im->lo;
    vaddr_t stack_top = USER_STACK_TOP - (vaddr_t)(random[1] % STACK_SLOTS) * PAGE_SIZE;
    if (im->hi + bias > stack_top - STACK_ROOM) return -ENOMEM;

    /* Set-id bits, unless the filesystem is not trusted with them. */
    u32 euid = cred->euid, egid = cred->egid;
    bool nosuid = f->path.mnt && (f->path.mnt->flags & MS_NOSUID);
    img->set_uid = !nosuid && (vn->mode & S_ISUID);
    img->set_gid = !nosuid && (vn->mode & S_ISGID) && (vn->mode & 0010);
    if (img->set_uid) img->uid = euid = vn->uid;
    if (img->set_gid) img->gid = egid = vn->gid;

    struct vmspace *vm = vmspace_create();
    if (IS_ERR(vm)) return (int)PTR_ERR(vm);
#ifdef __x86_64__
    vm->brk_min = vm->brk = ALIGN_UP(im->hi + bias, PAGE_SIZE);
#endif
    vm->mmap_hint += (vaddr_t)(random[3] % MMAP_SLOTS) << PAGE_SHIFT;
    int r = 0;
    void *buf = NULL;
    for (unsigned i = 0; i < im->nloads && !r; i++) {
        const struct elf_load *load = &im->loads[i];
        vaddr_t at = load->start + bias;
        if (load->file_bytes)
            r = vm_map_file(vm, &at, load->size, load->prot, MAP_PRIVATE | MAP_FIXED, f,
                            load->offset, load->file_bytes);
        else
            r = vm_map_anon(vm, &at, load->size, load->prot,
                            MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS);
    }
    if (r) goto fail;

    struct exec_stack st = {.strings = args->buf, .strings_size = args->used,
                            .argc = args->argc, .envc = args->envc, .execfn = execfn,
                            .random = seed};
    if (im->phdr) add_aux(&st, AT_PHDR, im->phdr + bias);
    add_aux(&st, AT_PHENT, im->phentsize);
    add_aux(&st, AT_PHNUM, im->phnum);
    add_aux(&st, AT_PAGESZ, PAGE_SIZE);
    add_aux(&st, AT_BASE, 0);
    add_aux(&st, AT_ENTRY, im->entry + bias);
    add_aux(&st, AT_UID, cred->uid);
    add_aux(&st, AT_EUID, euid);
    add_aux(&st, AT_GID, cred->gid);
    add_aux(&st, AT_EGID, egid);
    add_aux(&st, AT_SECURE, euid != cred->uid || egid != cred->gid);

    size_t need = exec_stack_size(&st);
    r = -ENOMEM;
    if (!(buf = kmalloc(need))) goto fail;
    vaddr_t top = stack_top - ((vaddr_t)(random[2] % 256) << 4);
    ssize_t used = exec_stack_build(buf, need, top, &st);
    if (used < 0) {
        r = (int)used;
        goto fail;
    }
    vaddr_t sp = top - (size_t)used;
    size_t stack_size = ALIGN_UP(stack_top - sp + STACK_INITIAL, PAGE_SIZE);
    vaddr_t stack = stack_top - stack_size;
    r = vm_map_anon(vm, &stack, stack_size, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS | VMA_STACK);
    if (!r) r = vm_write(vm, sp, (char *)buf + need - (size_t)used, (size_t)used);
    if (r) goto fail;
    kfree(buf);
    img->vm = vm;
    img->entry = im->entry + bias;
    img->sp = sp;
    return 0;
fail:
    kfree(buf);
    vmspace_put(vm);
    return r;
}

int exec_load(const char *path, struct exec_args *args, struct exec_image *img)
{
    char head[SCRIPT_LINE + 1];
    struct file *f;
    struct elf_head eh;
    struct elf_image *im = NULL;
    void *phdrs = NULL;
    char *script_path = NULL;
    memset(img, 0, sizeof(*img));

    int r = open_executable(path, &f);
    if (r) return r;
    ssize_t n = file_read_at(f, head, SCRIPT_LINE, 0);
    if (n >= 2 && head[0] == '#' && head[1] == '!') {
        char *interpreter, *argument;
        file_put(f);
        f = NULL;
        if (!parse_script(head, (size_t)n, &interpreter, &argument)) return -ENOEXEC;
        r = args_for_script(args, interpreter, argument, path);
        /* `head` is reused below, and the interpreter's name lives in it. */
        if (!r && !(script_path = kstrdup(interpreter))) r = -ENOMEM;
        if (!r) r = open_executable(script_path, &f);
        if (r) goto out;
        n = file_read_at(f, head, SCRIPT_LINE, 0);
        /* One level only: an interpreter is a real program. */
        if (n >= 2 && head[0] == '#' && head[1] == '!') n = -ENOEXEC;
    }
    r = n < 0 ? (n == -ENOEXEC ? -ENOEXEC : -EIO) : 0;
    if (r) goto out;

    u64 size = f->vnode->size;
    r = elf_parse_header(head, (size_t)n, size, &eh);
    if (r) goto out;
    r = -ENOMEM;
    if (!(phdrs = kmalloc(eh.phsize)) || !(im = kmalloc(sizeof(*im)))) goto out;
    n = file_read_at(f, phdrs, eh.phsize, eh.phoff);
    r = n < 0 ? -EIO : (size_t)n != eh.phsize ? -ENOEXEC : 0;
    if (!r) r = elf_parse_segments(&eh, phdrs, size, im);
    if (!r) r = build_image(f, im, args, path, img);
    if (!r) {
#ifdef __x86_64__
        char *absolute = path_to_string(&f->path, img->executable, sizeof(img->executable));
        if (IS_ERR(absolute)) img->executable[0] = 0;
        else if (absolute != img->executable)
            memmove(img->executable, absolute, strlen(absolute) + 1);
#endif
        const char *slash = strrchr(path, '/');
        strlcpy(img->name, slash ? slash + 1 : path, sizeof(img->name));
    }
out:
    if (f) file_put(f);
    kfree(script_path);
    kfree(phdrs);
    kfree(im);
    return r;
}

void exec_commit(struct exec_image *img)
{
    struct thread *t = current;
    struct process *p = t->proc;
    struct vmspace *old = p->vm;
    process_sample_rss(p);
    p->vm = img->vm;
    vm_activate(p->vm);
    vmspace_put(old);
    strlcpy(p->name, img->name, sizeof(p->name));
    strlcpy(t->name, img->name, sizeof(t->name));
    /* The saved ids remember what the program started with. */
    if (img->set_uid) p->cred.euid = img->uid;
    if (img->set_gid) p->cred.egid = img->gid;
    p->cred.suid = p->cred.euid;
    p->cred.sgid = p->cred.egid;
    signal_exec_reset(p);
    files_close_on_exec(p->files);
    t->clear_tid = NULL;
#ifdef __x86_64__
    strlcpy(PX(p)->executable, img->executable, sizeof(PX(p)->executable));
    t->altstack = t->altstack_size = 0;
#endif
    PX(p)->did_exec = true;
}

SYSCALL3(execve, const char __user *, upath, char *const __user *, uargv,
         char *const __user *, uenvp)
{
    struct exec_args args = {0};
    struct exec_image img;
    char *path = kmalloc(MINIOS_PATH_MAX);
    if (!path) return -ENOMEM;
    long r = strncpy_from_user(path, upath, MINIOS_PATH_MAX);
    if (r >= 0) r = exec_args_from_user(&args, uargv, uenvp);
    if (!r) r = exec_load(path, &args, &img);
    exec_args_free(&args);
    kfree(path);
    if (r) return r;

    /* Nothing of the old program has changed so far.  The other threads
     * must be gone before the address space is replaced under them. */
    if (process_dethread()) {
        vmspace_put(img.vm);
        return -EINTR;                  /* this thread is about to die as well */
    }
    exec_commit(&img);
    arch_thread_user_reset();
    arch_user_frame_init(current->tf, img.entry, img.sp);
    return 0;
}
