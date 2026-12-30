/* User address spaces and access to user memory. */
#pragma once

#include <arch/vmspace.h>
#include <kernel/mm.h>
#include <kernel/sync.h>
#include <minios/process.h>

struct file;

/* A shareable set of pages (shm, shared anonymous memory). */
struct vm_object {
    u32 refcount;
    char name[32];
    size_t npages;
    struct page **pages;        /* entries allocated on first touch */
    struct mutex lock;
};
struct vm_object *vm_object_create(const char *name, size_t size);
void vm_object_get(struct vm_object *obj);
void vm_object_put(struct vm_object *obj);
int vm_object_resize(struct vm_object *obj, size_t size);

struct vm_area {
    struct list_node node;      /* sorted by address */
    vaddr_t start, end;
    u32 prot;                   /* PROT_* */
    u32 flags;                  /* MAP_SHARED/PRIVATE | VMA_* */
    struct vm_object *object;   /* shared pages, or NULL */
    struct file *file;          /* private file mapping, or NULL */
    u64 offset;                 /* bytes into object/file */
    u64 file_bytes;             /* readable file bytes; the rest is zero */
    paddr_t phys;               /* VMA_PHYS */
    unsigned cache;             /* VMA_PHYS: IOMAP_* */
};
#define VMA_PHYS 0x1000000
#define VMA_STACK 0x2000000     /* grows down, guard page below */

struct vmspace {
    struct arch_vmspace arch;   /* page table root */
    u32 refcount;
    struct mutex lock;
    list_t areas;
    vaddr_t mmap_hint;
#ifdef __x86_64__
    vaddr_t brk_min, brk;
#endif
    size_t resident, shared, total;     /* pages */
};

struct vmspace *vmspace_create(void);
struct vmspace *vmspace_fork(struct vmspace *parent);   /* copy-on-write */
void vmspace_get(struct vmspace *vm);
void vmspace_put(struct vmspace *vm);

/* All take page-aligned lengths.  *addr is a hint, or exact with MAP_FIXED
 * (replacing what was there); it receives the chosen address. */
int vm_map_anon(struct vmspace *vm, vaddr_t *addr, size_t len, u32 prot, u32 flags);
int vm_map_object(struct vmspace *vm, vaddr_t *addr, size_t len, u32 prot,
                  u32 flags, struct vm_object *obj, u64 offset);
int vm_map_file(struct vmspace *vm, vaddr_t *addr, size_t len, u32 prot,
                u32 flags, struct file *file, u64 offset, u64 file_bytes);
int vm_map_phys(struct vmspace *vm, vaddr_t *addr, size_t len, u32 prot,
                u32 flags, paddr_t pa, unsigned cache);
int vm_unmap(struct vmspace *vm, vaddr_t addr, size_t len);
#ifdef __x86_64__
vaddr_t vm_brk(struct vmspace *vm, vaddr_t requested);
int vm_discard(struct vmspace *vm, vaddr_t start, size_t len);
#endif
int vm_protect(struct vmspace *vm, vaddr_t addr, size_t len, u32 prot);

#define VM_ACCESS_READ 1
#define VM_ACCESS_WRITE 2
#define VM_ACCESS_EXEC 4
/* Resolve a fault: 0, -EFAULT (no such access) or -ENOMEM. */
int vm_fault(struct vmspace *vm, vaddr_t addr, u32 access);
/* Copy into an address space that need not be the active one (exec fills
 * the new image before it commits), faulting pages in like a write from
 * user mode would.  0, -EFAULT or -ENOMEM. */
int vm_write(struct vmspace *vm, vaddr_t addr, const void *src, size_t n);

/* --- User memory ----------------------------------------------------------
 * Work on the current process.  They validate the range, may fault pages in
 * (so they may block) and never oops: a bad pointer yields -EFAULT. */
int copy_from_user(void *dst, const void __user *src, size_t n) __must_check;
int copy_to_user(void __user *dst, const void *src, size_t n) __must_check;
int clear_user(void __user *dst, size_t n) __must_check;
/* Length without NUL; -ENAMETOOLONG if no NUL within size; -EFAULT. */
ssize_t strncpy_from_user(char *dst, const char __user *src, size_t size) __must_check;
bool access_ok(const void __user *ptr, size_t n);
#define get_user(var, uptr) copy_from_user(&(var), (uptr), sizeof(var))
#define put_user(val, uptr)                                                    \
    ({                                                                         \
        __typeof__(*(uptr)) __v = (val);                                       \
        copy_to_user((uptr), &__v, sizeof(__v));                               \
    })
