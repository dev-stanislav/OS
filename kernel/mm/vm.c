/* User address spaces: a sorted list of areas over lazily filled page
 * tables.
 *
 * Every present (or PROT_NONE-parked) entry of a non-physical area holds one
 * reference to its page.  Private pages are shared between parent and child
 * after fork and copied on the first write; a private page with a single
 * reference belongs to its mapping alone and is written in place. */
#define LOG_CHANNEL "vm"
#include <arch/x86.h>
#include <kernel/arch.h>
#include <kernel/file.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/vm.h>
#include <kernel/vfs.h>

/* MAP_STACK from user space is only a hint and changes nothing; the kernel
 * marks the initial stack of a process with VMA_STACK, which makes the area
 * grow downwards on demand (see stack_grow). */
#define VMA_FILE_SHARED 0x8000000 /* file owns shared physical pages */
#define VMA_DENYWRITE 0x4000000 /* read-only view of a file: never writable */
#define STACK_MAX (8ul << 20)   /* a VMA_STACK area grows down to this size */

u64 vm_object_pages;            /* pages held by shared objects (statistics) */

/* Until the VFS is linked in: the minimum these mean for a mapped file. */
__weak void file_get(struct file *f) { f->refcount++; }
__weak void file_put(struct file *f)
{
    if (--f->refcount == 0 && f->ops && f->ops->release) f->ops->release(f);
}
__weak ssize_t file_read_at(struct file *f, void *kbuf, size_t n, u64 pos)
{
    return f->ops && f->ops->read ? f->ops->read(f, kbuf, n, &pos) : -EINVAL;
}

/* --- Shared objects -------------------------------------------------------------- */
struct vm_object *vm_object_create(const char *name, size_t size)
{
    struct vm_object *obj = kzalloc(sizeof(*obj));
    if (!obj) return ERR_PTR(-ENOMEM);
    obj->refcount = 1;
    strlcpy(obj->name, name ?: "", sizeof(obj->name));
    mutex_init(&obj->lock);
    int error = vm_object_resize(obj, size);
    if (error) {
        kfree(obj);
        return ERR_PTR(error);
    }
    return obj;
}

void vm_object_get(struct vm_object *obj) { obj->refcount++; }

void vm_object_put(struct vm_object *obj)
{
    if (!obj || --obj->refcount) return;
    for (size_t i = 0; i < obj->npages; i++) {
        if (!obj->pages[i]) continue;
        page_put(obj->pages[i]);
        vm_object_pages--;
    }
    kfree(obj->pages);
    kfree(obj);
}

int vm_object_resize(struct vm_object *obj, size_t size)
{
    if (size > SIZE_MAX - PAGE_SIZE) return -EFBIG;
    size_t npages = ALIGN_UP(size, PAGE_SIZE) / PAGE_SIZE;
    mutex_lock(&obj->lock);
    if (npages > obj->npages) {
        struct page **pages = kcalloc(npages, sizeof(*pages));
        if (!pages) {
            mutex_unlock(&obj->lock);
            return -ENOMEM;
        }
        if (obj->npages) memcpy(pages, obj->pages, obj->npages * sizeof(*pages));
        kfree(obj->pages);
        obj->pages = pages;
    } else {
        /* Pages beyond the new end stay alive in existing mappings. */
        for (size_t i = npages; i < obj->npages; i++) {
            if (!obj->pages[i]) continue;
            page_put(obj->pages[i]);
            obj->pages[i] = NULL;
            vm_object_pages--;
        }
    }
    obj->npages = npages;
    mutex_unlock(&obj->lock);
    return 0;
}

/* --- Helpers ---------------------------------------------------------------------- */
static bool area_shared(const struct vm_area *a)
{
    return (a->object || (a->flags & VMA_FILE_SHARED)) && (a->flags & MAP_SHARED);
}

static pte_t prot_flags(const struct vm_area *a)
{
    pte_t flags = PTE_P | PTE_U;
    if (a->prot & PROT_WRITE) flags |= PTE_W;
    if (!(a->prot & PROT_EXEC)) flags |= pte_nx;
    if (a->flags & VMA_PHYS) {
        if (a->cache == IOMAP_UC || (a->cache == IOMAP_WC && !cpu_has(CPU_PAT)))
            flags |= PTE_PCD | PTE_PWT;
        else if (a->cache == IOMAP_WC)
            flags |= PTE_PWT;
    }
    return flags;
}

static bool vm_active(const struct vmspace *vm) { return arch_vmspace_loaded() == &vm->arch; }

static void flush_range(const struct vmspace *vm, vaddr_t start, vaddr_t end)
{
    if (!vm_active(vm)) return;
    if (end - start <= 16 * PAGE_SIZE) {
        for (vaddr_t va = start; va < end; va += PAGE_SIZE) tlb_flush_page(va);
    } else {
        write_cr3(read_cr3());          /* user entries are not global */
    }
}

/* Under memory pressure a fault may wait for the caches to shrink. */
static struct page *user_page_alloc(unsigned gfp)
{
    struct page *page = page_alloc(0, gfp | GFP_USER);
    if (!page && mm_reclaim(64)) page = page_alloc(0, gfp | GFP_USER);
    return page;
}

static struct vm_area *area_find(struct vmspace *vm, vaddr_t addr)
{
    struct vm_area *a;
    list_for_each(a, &vm->areas, node) {
        if (addr < a->start) break;
        if (addr < a->end) return a;
    }
    return NULL;
}

static void area_insert(struct vmspace *vm, struct vm_area *area)
{
    struct vm_area *a;
    list_for_each(a, &vm->areas, node)
        if (a->start >= area->end) break;
    list_insert_before(&a->node, &area->node);
}

static void area_release(struct vm_area *area)
{
    vm_object_put(area->object);
    if (area->file) file_put(area->file);
    kfree(area);
}

/* Cut `area` in two at `addr`; the upper part is returned (and listed). */
static struct vm_area *area_split(struct vmspace *vm, struct vm_area *area, vaddr_t addr)
{
    struct vm_area *upper = kmalloc(sizeof(*upper));
    if (!upper) return NULL;
    size_t delta = addr - area->start;
    *upper = *area;
    upper->start = addr;
    upper->offset += delta;
    upper->phys += delta;
    upper->file_bytes = area->file_bytes > delta ? area->file_bytes - delta : 0;
    area->file_bytes = MIN(area->file_bytes, (u64)delta);
    area->end = addr;
    if (upper->object) vm_object_get(upper->object);
    if (upper->file) file_get(upper->file);
    list_init(&upper->node);
    __list_insert(&upper->node, &area->node, area->node.next);
    return upper;
}

/* Calls fn for every populated entry in [start, end); missing page tables
 * are skipped 2 MiB at a time. */
typedef void (*pte_fn)(struct vmspace *vm, struct vm_area *area, vaddr_t va, pte_t *pte);
static void for_each_pte(struct vmspace *vm, struct vm_area *area, vaddr_t start, vaddr_t end,
                         pte_fn fn)
{
    for (vaddr_t va = start; va < end;) {
        pte_t *pte = pt_walk(&vm->arch, va, false);
        if (!pte) {
            va = ALIGN_DOWN(va, LARGE_PAGE) + LARGE_PAGE;
            if (!va) break;             /* wrapped at the top of 32 bits */
            continue;
        }
        if (*pte) fn(vm, area, va, pte);
        va += PAGE_SIZE;
    }
}

static void pte_release(struct vmspace *vm, struct vm_area *area, vaddr_t va, pte_t *pte)
{
    (void)va;
    if (!(area->flags & VMA_PHYS)) {
        page_put(phys_to_page(*pte & PTE_ADDR));
        vm->resident--;
        if (area_shared(area)) vm->shared--;
    }
    *pte = 0;
}

static void pte_reprotect(struct vmspace *vm, struct vm_area *area, vaddr_t va, pte_t *pte)
{
    (void)vm, (void)va;
    pte_t flags = prot_flags(area);
    if (!(area->prot & (PROT_READ | PROT_WRITE | PROT_EXEC))) {
        *pte = (*pte & PTE_ADDR) | PTE_NONE;    /* keep the page, deny access */
        return;
    }
    /* A private page that is still shared after fork stays read-only until
     * the write fault copies it. */
    if (!(area->flags & VMA_PHYS) && !area_shared(area) &&
        phys_to_page(*pte & PTE_ADDR)->refcount > 1)
        flags &= ~PTE_W;
    *pte = (*pte & PTE_ADDR) | flags;
}

/* Remove everything mapped in [start, end). */
static int unmap_locked(struct vmspace *vm, vaddr_t start, vaddr_t end)
{
    struct vm_area *area, *next;
    list_for_each_safe(area, next, &vm->areas, node) {
        if (area->end <= start) continue;
        if (area->start >= end) break;
        if (area->start < start) {
            area = area_split(vm, area, start);
            if (!area) return -ENOMEM;
        }
        if (area->end > end && !area_split(vm, area, end)) return -ENOMEM;
        next = list_next(area, node);
        for_each_pte(vm, area, area->start, area->end, pte_release);
        flush_range(vm, area->start, area->end);
        vm->total -= (area->end - area->start) / PAGE_SIZE;
        list_remove(&area->node);
        area_release(area);
    }
    return 0;
}

static bool range_ok(vaddr_t start, size_t len)
{
    return len && IS_ALIGNED(start, PAGE_SIZE) && IS_ALIGNED(len, PAGE_SIZE) &&
           start >= USER_START && start < USER_END && len <= USER_END - start;
}

static bool range_free(struct vmspace *vm, vaddr_t start, vaddr_t end)
{
    struct vm_area *a;
    list_for_each(a, &vm->areas, node) {
        if (a->start >= end) break;
        if (a->end > start) return false;
    }
    return true;
}

/* First fit above `from`; 0 when the address space is full there. */
static vaddr_t find_gap(struct vmspace *vm, vaddr_t from, size_t len)
{
    vaddr_t candidate = from;
    struct vm_area *a;
    list_for_each(a, &vm->areas, node) {
        if (a->end <= candidate) continue;
        /* Leave a stack the room it may still grow into. */
        size_t size = a->end - a->start;
        size_t reserve = (a->flags & VMA_STACK) && size < STACK_MAX ? STACK_MAX - size : 0;
        if (a->start >= candidate && a->start - candidate >= len &&
            a->start - candidate - len >= reserve)
            break;
        candidate = a->end;
    }
    return candidate < USER_END && len <= USER_END - candidate ? candidate : 0;
}

/* --- Address spaces ---------------------------------------------------------------- */
struct vmspace *vmspace_create(void)
{
    struct vmspace *vm = kzalloc(sizeof(*vm));
    if (!vm) return ERR_PTR(-ENOMEM);
    int error = arch_vmspace_init(&vm->arch);
    if (error) {
        kfree(vm);
        return ERR_PTR(error);
    }
    vm->refcount = 1;
    mutex_init(&vm->lock);
    list_init(&vm->areas);
    vm->mmap_hint = USER_MMAP_BASE;
    return vm;
}

void vmspace_get(struct vmspace *vm) { vm->refcount++; }

void vmspace_put(struct vmspace *vm)
{
    if (!vm || --vm->refcount) return;
    unmap_locked(vm, USER_START, USER_END);     /* whole areas: cannot fail */
    arch_vmspace_destroy(&vm->arch);            /* leaves it first if active */
    kfree(vm);
}

void vm_activate(struct vmspace *vm) { arch_vmspace_load(vm ? &vm->arch : NULL); }

static int fork_error;
static struct vmspace *fork_child;
static void pte_fork(struct vmspace *vm, struct vm_area *area, vaddr_t va, pte_t *pte)
{
    (void)vm, (void)area;
    if (fork_error) return;
    pte_t *child = pt_walk(&fork_child->arch, va, true);
    if (!child) {
        fork_error = -ENOMEM;
        return;
    }
    page_get(phys_to_page(*pte & PTE_ADDR));
    *pte &= ~PTE_W;                     /* both sides copy on write from now on */
    *child = *pte;
    fork_child->resident++;
}

struct vmspace *vmspace_fork(struct vmspace *parent)
{
    struct vmspace *child = vmspace_create();
    if (IS_ERR(child)) return child;
    mutex_lock(&parent->lock);
    child->mmap_hint = parent->mmap_hint;
#ifdef __x86_64__
    child->brk_min = parent->brk_min;
    child->brk = parent->brk;
#endif
    fork_child = child;
    fork_error = 0;
    struct vm_area *area;
    list_for_each(area, &parent->areas, node) {
        struct vm_area *copy = kmalloc(sizeof(*copy));
        if (!copy) {
            fork_error = -ENOMEM;
            break;
        }
        *copy = *area;
        if (copy->object) vm_object_get(copy->object);
        if (copy->file) file_get(copy->file);
        list_init(&copy->node);
        list_push_back(&child->areas, &copy->node);
        child->total += (area->end - area->start) / PAGE_SIZE;
        /* Shared and physical mappings fault in again on their own;
         * private pages must be carried over. */
        if (!(area->flags & VMA_PHYS) && !area_shared(area))
            for_each_pte(parent, area, area->start, area->end, pte_fork);
        if (fork_error) break;
    }
    flush_range(parent, USER_START, USER_END);
    int error = fork_error;
    mutex_unlock(&parent->lock);
    if (error) {
        vmspace_put(child);
        return ERR_PTR(error);
    }
    return child;
}

/* --- Mapping ------------------------------------------------------------------------ */
static int map_common(struct vmspace *vm, vaddr_t *addr, size_t len, u32 prot, u32 flags,
                      const struct vm_area *template)
{
    u32 sharing = flags & (MAP_SHARED | MAP_PRIVATE);
    if (!len || !IS_ALIGNED(len, PAGE_SIZE) || (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) ||
        (sharing != MAP_SHARED && sharing != MAP_PRIVATE))
        return -EINVAL;
    struct vm_area *area = kmalloc(sizeof(*area));
    if (!area) return -ENOMEM;
    *area = *template;

    mutex_lock(&vm->lock);
    vaddr_t start = ALIGN_DOWN(*addr, PAGE_SIZE);
    int error = 0;
    if (flags & MAP_FIXED) {
        if (start != *addr || !range_ok(start, len)) error = -EINVAL;
        else error = unmap_locked(vm, start, start + len);
    } else {
        if (!start || !range_ok(start, len) || !range_free(vm, start, start + len))
            start = find_gap(vm, vm->mmap_hint, len);
        if (!start) start = find_gap(vm, 16 * PAGE_SIZE, len);
        if (!start) error = -ENOMEM;
    }
    if (error) {
        mutex_unlock(&vm->lock);
        kfree(area);
        return error;
    }
    area->start = start;
    area->end = start + len;
    area->prot = prot;
    /* Only these may come from the caller (in the end: from user space);
     * the internal kinds are set by the vm_map_*() functions alone. */
    area->flags = (flags & (MAP_SHARED | MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK | VMA_STACK)) |
                  (template->flags & (VMA_PHYS | VMA_DENYWRITE | VMA_FILE_SHARED));
    if (area->object) vm_object_get(area->object);
    if (area->file) file_get(area->file);
    list_init(&area->node);
    area_insert(vm, area);
    vm->total += len / PAGE_SIZE;
    mutex_unlock(&vm->lock);
    *addr = start;
    return 0;
}

int vm_map_anon(struct vmspace *vm, vaddr_t *addr, size_t len, u32 prot, u32 flags)
{
    struct vm_area template = {0};
    if (!(flags & MAP_SHARED)) return map_common(vm, addr, len, prot, flags, &template);
    /* Shared anonymous memory is an unnamed object, so that fork shares it. */
    struct vm_object *obj = vm_object_create("anon", len);
    if (IS_ERR(obj)) return (int)PTR_ERR(obj);
    template.object = obj;
    int error = map_common(vm, addr, len, prot, flags, &template);
    vm_object_put(obj);
    return error;
}

int vm_map_object(struct vmspace *vm, vaddr_t *addr, size_t len, u32 prot, u32 flags,
                  struct vm_object *obj, u64 offset)
{
    if (!obj || !IS_ALIGNED(offset, PAGE_SIZE) || offset + len < offset) return -EINVAL;
    struct vm_area template = {.object = obj, .offset = offset};
    return map_common(vm, addr, len, prot, flags, &template);
}

int vm_map_file(struct vmspace *vm, vaddr_t *addr, size_t len, u32 prot, u32 flags,
                struct file *file, u64 offset, u64 file_bytes)
{
    if (!file || !IS_ALIGNED(offset, PAGE_SIZE) || offset + len < offset) return -EINVAL;
    struct vm_area template = {.file = file, .offset = offset, .file_bytes = file_bytes};
    if (flags & MAP_SHARED) {
        if (file->vnode && file->vnode->ops->shared_page) {
            template.flags = VMA_FILE_SHARED;
            if ((file->flags & O_ACCMODE) == O_RDONLY) template.flags |= VMA_DENYWRITE;
        } else {
            /* Drivers without coherent pages cannot support write-back. */
            if (prot & PROT_WRITE) return -ENODEV;
            template.flags = VMA_DENYWRITE;
        }
    }
    return map_common(vm, addr, len, prot, flags, &template);
}

int vm_map_phys(struct vmspace *vm, vaddr_t *addr, size_t len, u32 prot, u32 flags,
                paddr_t pa, unsigned cache)
{
    if (!IS_ALIGNED(pa, PAGE_SIZE) || pa + len < pa || cache > IOMAP_WB ||
        (prot & PROT_EXEC) || !(flags & MAP_SHARED))
        return -EINVAL;
    struct vm_area template = {.phys = pa, .cache = cache, .flags = VMA_PHYS};
    return map_common(vm, addr, len, prot, flags, &template);
}

#ifdef __x86_64__
/* brk returns the current byte address even on failure. Never replace an
 * unrelated mapping when growing, and keep the check and insertion atomic. */
vaddr_t vm_brk(struct vmspace *vm, vaddr_t requested)
{
    mutex_lock(&vm->lock);
    if (requested >= vm->brk_min && vm->brk_min && requested < USER_END) {
        vaddr_t start = ALIGN_UP(vm->brk, PAGE_SIZE);
        vaddr_t end = ALIGN_UP(requested, PAGE_SIZE);
        if (start == end) vm->brk = requested;
        else if (end < start) {
            if (!unmap_locked(vm, end, start)) vm->brk = requested;
        } else if (range_free(vm, start, end)) {
            struct vm_area *a = kzalloc(sizeof(*a));
            if (a) {
                a->start = start;
                a->end = end;
                a->prot = PROT_READ | PROT_WRITE;
                a->flags = MAP_ANONYMOUS | MAP_PRIVATE;
                list_init(&a->node);
                area_insert(vm, a);
                vm->total += (end - start) / PAGE_SIZE;
                vm->brk = requested;
            }
        }
    }
    vaddr_t result = vm->brk;
    mutex_unlock(&vm->lock);
    return result;
}

/* MADV_DONTNEED releases resident private pages without dropping the VMAs.
 * Shared pages remain in the backing object. The next fault reloads them. */
int vm_discard(struct vmspace *vm, vaddr_t start, size_t len)
{
    if (!IS_ALIGNED(start, PAGE_SIZE) || start >= USER_END || len > USER_END - start)
        return -EINVAL;
    if (!len) return 0;
    vaddr_t end = start + ALIGN_UP(len, PAGE_SIZE);
    struct vm_area *a;
    int error = 0;
    mutex_lock(&vm->lock);
    list_for_each(a, &vm->areas, node) {
        if (a->end <= start) continue;
        if (a->start > start || start == end) break;
        if (a->flags & VMA_PHYS) {
            error = -EINVAL;
            break;
        }
        vaddr_t top = MIN(a->end, end);
        for_each_pte(vm, a, start, top, pte_release);
        flush_range(vm, start, top);
        start = top;
    }
    mutex_unlock(&vm->lock);
    return error ? error : start == end ? 0 : -ENOMEM;
}
#endif

int vm_unmap(struct vmspace *vm, vaddr_t addr, size_t len)
{
    if (!range_ok(addr, len)) return -EINVAL;
    mutex_lock(&vm->lock);
    int error = unmap_locked(vm, addr, addr + len);
    mutex_unlock(&vm->lock);
    return error;
}

int vm_protect(struct vmspace *vm, vaddr_t addr, size_t len, u32 prot)
{
    if (!range_ok(addr, len) || (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC))) return -EINVAL;
    vaddr_t end = addr + len;
    int error = 0;
    mutex_lock(&vm->lock);
    /* The whole range must be mapped, and allowed to change this way. */
    vaddr_t covered = addr;
    struct vm_area *area, *next;
    list_for_each(area, &vm->areas, node) {
        if (area->end <= covered) continue;
        if (area->start > covered || covered >= end) break;
        if ((prot & PROT_WRITE) && (area->flags & VMA_DENYWRITE)) error = -EACCES;
        if ((prot & PROT_EXEC) && (area->flags & VMA_PHYS)) error = -EACCES;
        covered = area->end;
    }
    if (!error && covered < end) error = -ENOMEM;
    if (error) goto out;

    list_for_each_safe(area, next, &vm->areas, node) {
        if (area->end <= addr) continue;
        if (area->start >= end) break;
        if (area->prot == prot) continue;
        if (area->start < addr && !(area = area_split(vm, area, addr))) {
            error = -ENOMEM;
            break;
        }
        if (area->end > end && !area_split(vm, area, end)) {
            error = -ENOMEM;
            break;
        }
        next = list_next(area, node);
        area->prot = prot;
        for_each_pte(vm, area, area->start, area->end, pte_reprotect);
    }
    flush_range(vm, addr, end);
out:
    mutex_unlock(&vm->lock);
    return error;
}

/* --- Faults ------------------------------------------------------------------------- */
/* A fault just below a stack area extends it, as long as a guard page stays
 * free between the stack and the mapping below. */
static struct vm_area *stack_grow(struct vmspace *vm, vaddr_t addr)
{
    struct vm_area *a, *below = NULL;
    list_for_each(a, &vm->areas, node) {
        if (a->start > addr) break;
        below = a;
    }
    if (&a->node == &vm->areas || !(a->flags & VMA_STACK)) return NULL;
    vaddr_t start = ALIGN_DOWN(addr, PAGE_SIZE);
    vaddr_t floor = below ? below->end + PAGE_SIZE : USER_START + PAGE_SIZE;
    if (start < floor || a->end - start > STACK_MAX) return NULL;
    vm->total += (a->start - start) / PAGE_SIZE;
    a->start = start;
    return a;
}

static int fault_locked(struct vmspace *vm, vaddr_t addr, u32 access)
{
    struct vm_area *area = area_find(vm, addr);
    if (!area && !(area = stack_grow(vm, addr))) return -EFAULT;
    /* x86 cannot map write-only or execute-only: any permission reads. */
    if (!(area->prot & (PROT_READ | PROT_WRITE | PROT_EXEC))) return -EFAULT;
    if ((access & VM_ACCESS_WRITE) && !(area->prot & PROT_WRITE)) return -EFAULT;
    if ((access & VM_ACCESS_EXEC) && !(area->prot & PROT_EXEC)) return -EFAULT;

    vaddr_t va = ALIGN_DOWN(addr, PAGE_SIZE);
    pte_t *pte = pt_walk(&vm->arch, va, true);
    if (!pte) return -ENOMEM;
    pte_t flags = prot_flags(area);

    if (*pte & PTE_P) {
        if ((access & VM_ACCESS_WRITE) && !(*pte & PTE_W)) {
            /* Copy on write, or the last owner taking the page over. */
            struct page *page = phys_to_page(*pte & PTE_ADDR);
            if ((area->flags & VMA_PHYS) || area_shared(area)) {
                *pte = (*pte & PTE_ADDR) | flags;       /* never copied */
            } else if (page->refcount == 1) {
                *pte |= PTE_W;
            } else {
                struct page *copy = user_page_alloc(0);
                if (!copy) return -ENOMEM;
                memcpy(page_address(copy), page_address(page), PAGE_SIZE);
                *pte = page_to_phys(copy) | flags;
                page_put(page);
            }
        }
        if (vm_active(vm)) tlb_flush_page(va);  /* also cures stale entries */
        return 0;
    }
    if (*pte) return -EFAULT;           /* parked page of a PROT_NONE area */

    size_t area_offset = va - area->start;
    if (area->flags & VMA_PHYS) {
        *pte = (area->phys + area_offset) | flags;
        return 0;
    }
    struct page *page;
    if (area->flags & VMA_FILE_SHARED) {
        struct vnode *vn = area->file->vnode;
        mutex_lock(&vn->lock);
        int err = vn->ops->shared_page(vn, area->offset + area_offset, &page);
        mutex_unlock(&vn->lock);
        if (err) return err;
        vm->shared++;
    } else if (area->object) {
        struct vm_object *obj = area->object;
        u64 index = (area->offset + area_offset) / PAGE_SIZE;
        mutex_lock(&obj->lock);
        if (index >= obj->npages) {
            mutex_unlock(&obj->lock);
            return -EIO;                /* beyond the object: SIGBUS */
        }
        struct page *shared = obj->pages[index];
        if (area_shared(area)) {
            if (!shared && (shared = obj->pages[index] = user_page_alloc(GFP_ZERO)))
                vm_object_pages++;
            if (shared) page_get(shared);
            page = shared;
        } else {
            page = user_page_alloc(shared ? 0 : GFP_ZERO);      /* private copy */
            if (page && shared) memcpy(page_address(page), page_address(shared), PAGE_SIZE);
        }
        mutex_unlock(&obj->lock);
        if (!page) return -ENOMEM;
        if (area_shared(area)) vm->shared++;
    } else {
        page = user_page_alloc(GFP_ZERO);
        if (!page) return -ENOMEM;
        if (area->file && area_offset < area->file_bytes) {
            size_t n = (size_t)MIN((u64)PAGE_SIZE, area->file_bytes - area_offset);
            ssize_t got = file_read_at(area->file, page_address(page), n,
                                       area->offset + area_offset);
            if (got < 0) {
                page_put(page);
                return -EIO;
            }
        }
    }
    *pte = page_to_phys(page) | flags;
    vm->resident++;
    return 0;
}

int vm_fault(struct vmspace *vm, vaddr_t addr, u32 access)
{
    if (addr < USER_START || addr >= USER_END) return -EFAULT;
    /* E.g. a user copy while changing the mappings: fail rather than hang. */
    if (mutex_held(&vm->lock)) return -EFAULT;
    mutex_lock(&vm->lock);
    int error = fault_locked(vm, addr, access);
    mutex_unlock(&vm->lock);
    return error;
}

int vm_write(struct vmspace *vm, vaddr_t addr, const void *src, size_t n)
{
    int error = 0;
    if (addr < USER_START || addr >= USER_END || n > USER_END - addr) return -EFAULT;
    mutex_lock(&vm->lock);
    while (n && !error) {
        vaddr_t va = ALIGN_DOWN(addr, PAGE_SIZE);
        size_t part = MIN(n, PAGE_SIZE - (addr - va));
        struct vm_area *area = area_find(vm, addr);
        if (area && (area->flags & VMA_PHYS)) error = -EFAULT;  /* no struct page */
        else error = fault_locked(vm, addr, VM_ACCESS_WRITE);
        if (error) break;
        pte_t *pte = pt_walk(&vm->arch, va, false);
        memcpy((char *)phys_to_virt(*pte & PTE_ADDR) + (addr - va), src, part);
        src = (const char *)src + part;
        addr += part;
        n -= part;
    }
    mutex_unlock(&vm->lock);
    return error;
}
