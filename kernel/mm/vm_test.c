/* User address spaces and user copies.  The test thread borrows an address
 * space by making it the kernel process's, exactly what the page-fault
 * handler and the copy routines look at. */
#include <arch/x86.h>
#include <kernel/arch.h>
#include <kernel/file.h>
#include <kernel/ktest.h>
#include <kernel/process.h>
#include <kernel/string.h>
#include <kernel/vm.h>

#define BASE ((vaddr_t)0x10000000)
#define PG PAGE_SIZE
#define UPTR(a) ((void *)(vaddr_t)(a))

static struct vmspace *enter_new(void)
{
    struct vmspace *vm = vmspace_create();
    if (IS_ERR(vm)) return NULL;
    kernel_process.vm = vm;
    vm_activate(vm);
    return vm;
}
static void switch_to(struct vmspace *vm)
{
    kernel_process.vm = vm;
    vm_activate(vm);
}
static void leave(struct vmspace *vm)
{
    kernel_process.vm = NULL;
    vm_activate(NULL);
    vmspace_put(vm);
}
static u64 free_pages(void)
{
    struct mm_stats st;
    mm_get_stats(&st);
    return st.free_pages;
}
static int poke(vaddr_t addr, u32 value) { return copy_to_user(UPTR(addr), &value, sizeof(value)); }
static s64 peek(vaddr_t addr)
{
    u32 value;
    return copy_from_user(&value, UPTR(addr), sizeof(value)) ? -1 : (s64)value;
}

KTEST(vm_anonymous_memory_is_lazy)
{
    struct vmspace *vm = enter_new();
    KEXPECT(vm != NULL);
    vaddr_t addr = BASE;
    u64 before = free_pages();
    KEXPECT_EQ(vm_map_anon(vm, &addr, 64 * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED), 0);
    KEXPECT_EQ(addr, BASE);
    KEXPECT_EQ(vm->total, 64);
    KEXPECT_EQ(vm->resident, 0);
    KEXPECT_EQ(free_pages(), before);           /* nothing allocated yet */
    KEXPECT_EQ(peek(BASE + 5 * PG), 0);         /* fresh memory reads as zero */
    KEXPECT_EQ(vm->resident, 1);
    KEXPECT_EQ(poke(BASE + 9 * PG + 100, 0xABCD1234), 0);
    KEXPECT_EQ(peek(BASE + 9 * PG + 100), 0xABCD1234);
    KEXPECT_EQ(vm->resident, 2);
    /* A copy across a page boundary faults both pages in. */
    u8 pattern[64], back[64];
    for (unsigned i = 0; i < sizeof(pattern); i++) pattern[i] = (u8)(i * 3 + 1);
    KEXPECT_EQ(copy_to_user(UPTR(BASE + 21 * PG - 30), pattern, sizeof(pattern)), 0);
    KEXPECT_EQ(copy_from_user(back, UPTR(BASE + 21 * PG - 30), sizeof(back)), 0);
    KEXPECT(!memcmp(pattern, back, sizeof(back)));
    KEXPECT_EQ(vm->resident, 4);
    struct mm_stats st;
    mm_get_stats(&st);
    KEXPECT(st.user_pages >= 4 && st.page_table_pages >= 2);
    leave(vm);
}

KTEST(vm_map_argument_checks)
{
    struct vmspace *vm = enter_new();
    KEXPECT(vm != NULL);
    vaddr_t addr = BASE;
    const u32 rw = PROT_READ | PROT_WRITE;
    KEXPECT_EQ(vm_map_anon(vm, &addr, 0, rw, MAP_PRIVATE), -EINVAL);
    KEXPECT_EQ(vm_map_anon(vm, &addr, PG + 1, rw, MAP_PRIVATE), -EINVAL);
    KEXPECT_EQ(vm_map_anon(vm, &addr, PG, rw, 0), -EINVAL);
    KEXPECT_EQ(vm_map_anon(vm, &addr, PG, rw, MAP_PRIVATE | MAP_SHARED), -EINVAL);
    KEXPECT_EQ(vm_map_anon(vm, &addr, PG, 0x80, MAP_PRIVATE), -EINVAL);
    addr = BASE + 1;
    KEXPECT_EQ(vm_map_anon(vm, &addr, PG, rw, MAP_PRIVATE | MAP_FIXED), -EINVAL);
    addr = 0;                                   /* page 0 is never mapped */
    KEXPECT_EQ(vm_map_anon(vm, &addr, PG, rw, MAP_PRIVATE | MAP_FIXED), -EINVAL);
    addr = USER_END - PG;                       /* would end beyond user space */
    KEXPECT_EQ(vm_map_anon(vm, &addr, 2 * PG, rw, MAP_PRIVATE | MAP_FIXED), -EINVAL);
    addr = (vaddr_t)&kernel_process & ~(PG - 1);
    KEXPECT_EQ(vm_map_anon(vm, &addr, PG, rw, MAP_PRIVATE | MAP_FIXED), -EINVAL);
    KEXPECT_EQ(vm->total, 0);
    KEXPECT(list_empty(&vm->areas));

    /* Without MAP_FIXED the address is a hint. */
    addr = BASE;
    KEXPECT_EQ(vm_map_anon(vm, &addr, 4 * PG, rw, MAP_PRIVATE), 0);
    KEXPECT_EQ(addr, BASE);
    vaddr_t second = BASE + 2 * PG;             /* overlaps: placed elsewhere */
    KEXPECT_EQ(vm_map_anon(vm, &second, 4 * PG, rw, MAP_PRIVATE), 0);
    KEXPECT(second >= USER_MMAP_BASE && second + 4 * PG <= USER_END);
    vaddr_t third = 0;                          /* no hint */
    KEXPECT_EQ(vm_map_anon(vm, &third, 4 * PG, rw, MAP_PRIVATE), 0);
    KEXPECT(third >= USER_MMAP_BASE && (third >= second + 4 * PG || third + 4 * PG <= second));
    vaddr_t kernel_hint = (vaddr_t)&kernel_process;
    KEXPECT_EQ(vm_map_anon(vm, &kernel_hint, PG, rw, MAP_PRIVATE), 0);
    KEXPECT(kernel_hint < USER_END);
    KEXPECT_EQ(vm->total, 13);

    /* MAP_FIXED replaces what was there. */
    KEXPECT_EQ(poke(BASE + PG, 77), 0);
    addr = BASE + PG;
    KEXPECT_EQ(vm_map_anon(vm, &addr, PG, rw, MAP_PRIVATE | MAP_FIXED), 0);
    KEXPECT_EQ(peek(BASE + PG), 0);
    KEXPECT_EQ(vm->total, 13);
    leave(vm);
}

KTEST(vm_protect_and_none)
{
    struct vmspace *vm = enter_new();
    KEXPECT(vm != NULL);
    vaddr_t addr = BASE;
    const u32 rw = PROT_READ | PROT_WRITE;
    KEXPECT_EQ(vm_map_anon(vm, &addr, 8 * PG, rw, MAP_PRIVATE | MAP_FIXED), 0);
    for (unsigned i = 0; i < 8; i++) KEXPECT_EQ(poke(BASE + i * PG, 100 + i), 0);

    KEXPECT_EQ(vm_protect(vm, BASE + 2 * PG, 3 * PG, PROT_READ), 0);
    KEXPECT_EQ(poke(BASE + 2 * PG, 1), -EFAULT);
    KEXPECT_EQ(poke(BASE + 4 * PG, 1), -EFAULT);
    KEXPECT_EQ(peek(BASE + 3 * PG), 103);       /* still readable, data intact */
    KEXPECT_EQ(poke(BASE + 1 * PG, 201), 0);    /* neighbours keep their rights */
    KEXPECT_EQ(poke(BASE + 5 * PG, 205), 0);

    KEXPECT_EQ(vm_protect(vm, BASE + 3 * PG, PG, PROT_NONE), 0);
    KEXPECT_EQ(peek(BASE + 3 * PG), -1);
    KEXPECT_EQ(poke(BASE + 3 * PG, 1), -EFAULT);
    KEXPECT_EQ(vm->resident, 8);                /* the page is kept */

    KEXPECT_EQ(vm_protect(vm, BASE, 8 * PG, rw), 0);
    KEXPECT_EQ(peek(BASE + 3 * PG), 103);
    KEXPECT_EQ(poke(BASE + 3 * PG, 303), 0);
    KEXPECT_EQ(peek(BASE + 3 * PG), 303);
    KEXPECT_EQ(peek(BASE + 2 * PG), 102);
    KEXPECT_EQ(vm->total, 8);

    /* A page first touched while read-only is created on demand, zeroed. */
    addr = BASE + 16 * PG;
    KEXPECT_EQ(vm_map_anon(vm, &addr, 2 * PG, PROT_READ, MAP_PRIVATE | MAP_FIXED), 0);
    KEXPECT_EQ(peek(addr), 0);
    KEXPECT_EQ(poke(addr, 1), -EFAULT);
    KEXPECT_EQ(vm_protect(vm, addr, 2 * PG, rw), 0);
    KEXPECT_EQ(poke(addr, 5), 0);

    KEXPECT_EQ(vm_protect(vm, BASE + 6 * PG, 4 * PG, PROT_READ), -ENOMEM);     /* hole */
    KEXPECT_EQ(vm_protect(vm, BASE + 100 * PG, PG, PROT_READ), -ENOMEM);
    KEXPECT_EQ(vm_protect(vm, BASE + 1, PG, PROT_READ), -EINVAL);
    KEXPECT_EQ(vm_protect(vm, BASE, PG, 0x40), -EINVAL);
    KEXPECT_EQ(poke(BASE + 7 * PG, 9), 0);      /* failed calls changed nothing */
    leave(vm);
}

KTEST(vm_page_table_bits)
{
    struct vmspace *vm = enter_new();
    KEXPECT(vm != NULL);
    vaddr_t data = BASE, code = BASE + 16 * PG, ro = BASE + 32 * PG;
    KEXPECT_EQ(vm_map_anon(vm, &data, PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED), 0);
    KEXPECT_EQ(vm_map_anon(vm, &code, PG, PROT_READ | PROT_EXEC, MAP_PRIVATE | MAP_FIXED), 0);
    KEXPECT_EQ(vm_map_anon(vm, &ro, PG, PROT_READ, MAP_PRIVATE | MAP_FIXED), 0);
    KEXPECT(pt_walk(&vm->arch, data, false) == NULL || !*pt_walk(&vm->arch, data, false));
    KEXPECT(peek(data) == 0 && peek(code) == 0 && peek(ro) == 0);
    pte_t d = *pt_walk(&vm->arch, data, false), c = *pt_walk(&vm->arch, code, false);
    pte_t r = *pt_walk(&vm->arch, ro, false);
    KEXPECT((d & (PTE_P | PTE_W | PTE_U)) == (PTE_P | PTE_W | PTE_U));
    KEXPECT((c & (PTE_P | PTE_W | PTE_U)) == (PTE_P | PTE_U));
    KEXPECT((r & (PTE_P | PTE_W | PTE_U)) == (PTE_P | PTE_U));
    /* W^X for users: only PROT_EXEC pages lack the no-execute bit. */
    KEXPECT((d & PTE_NX) == pte_nx && (r & PTE_NX) == pte_nx && !(c & PTE_NX));
    KEXPECT(!(d & PTE_G) && !(c & PTE_G));
    /* The kernel half is shared, never user accessible. */
    pte_t *k = pt_walk(&vm->arch, (vaddr_t)&kernel_process, false);
    KEXPECT(k && (*k & PTE_P) && !(*k & PTE_U));
    leave(vm);
}

KTEST(vm_unmap_and_split)
{
    struct vmspace *vm = enter_new();
    KEXPECT(vm != NULL);
    vaddr_t addr = BASE;
    u64 before = free_pages();
    KEXPECT_EQ(vm_map_anon(vm, &addr, 10 * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED), 0);
    for (unsigned i = 0; i < 10; i++) KEXPECT_EQ(poke(BASE + i * PG, 500 + i), 0);
    u64 populated = free_pages();
    KEXPECT(before - populated >= 10);

    KEXPECT_EQ(vm_unmap(vm, BASE + 3 * PG, 2 * PG), 0);         /* a hole in the middle */
    KEXPECT_EQ(vm->total, 8);
    KEXPECT_EQ(vm->resident, 8);
    KEXPECT_EQ(free_pages(), populated + 2);
    KEXPECT_EQ(peek(BASE + 3 * PG), -1);
    KEXPECT_EQ(poke(BASE + 4 * PG, 1), -EFAULT);
    KEXPECT_EQ(peek(BASE + 2 * PG), 502);
    KEXPECT_EQ(peek(BASE + 5 * PG), 505);

    KEXPECT_EQ(vm_unmap(vm, BASE, PG), 0);                      /* head */
    KEXPECT_EQ(vm_unmap(vm, BASE + 9 * PG, PG), 0);             /* tail */
    KEXPECT_EQ(vm_unmap(vm, BASE + 2 * PG, 5 * PG), 0);         /* across the hole */
    KEXPECT_EQ(vm->total, 3);
    KEXPECT_EQ(peek(BASE), -1);
    KEXPECT_EQ(peek(BASE + PG), 501);
    KEXPECT_EQ(peek(BASE + 6 * PG), -1);
    KEXPECT_EQ(peek(BASE + 7 * PG), 507);
    KEXPECT_EQ(peek(BASE + 8 * PG), 508);
    KEXPECT_EQ(peek(BASE + 9 * PG), -1);

    KEXPECT_EQ(vm_unmap(vm, BASE + 50 * PG, 4 * PG), 0);        /* nothing there: fine */
    KEXPECT_EQ(vm_unmap(vm, BASE + 1, PG), -EINVAL);
    KEXPECT_EQ(vm_unmap(vm, BASE, 0), -EINVAL);
    KEXPECT_EQ(vm_unmap(vm, BASE, PG + 7), -EINVAL);
    KEXPECT_EQ(vm_unmap(vm, USER_END, PG), -EINVAL);
    KEXPECT_EQ(vm_unmap(vm, BASE, 64 * PG), 0);
    KEXPECT_EQ(vm->total, 0);
    KEXPECT_EQ(vm->resident, 0);
    KEXPECT(list_empty(&vm->areas));
    leave(vm);
}

KTEST(vm_fork_copies_on_write)
{
    struct vmspace *parent = enter_new();
    KEXPECT(parent != NULL);
    vaddr_t addr = BASE;
    KEXPECT_EQ(vm_map_anon(parent, &addr, 6 * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED), 0);
    for (unsigned i = 0; i < 4; i++) KEXPECT_EQ(poke(BASE + i * PG, 0xA0 + i), 0);
    KEXPECT_EQ(vm_protect(parent, BASE + 3 * PG, PG, PROT_NONE), 0);    /* parked page */

    struct mm_stats st0, st1;
    mm_get_stats(&st0);
    struct vmspace *child = vmspace_fork(parent);
    KEXPECT(!IS_ERR(child));
    mm_get_stats(&st1);
    KEXPECT_EQ(st1.user_pages, st0.user_pages); /* shared, not copied */
    KEXPECT_EQ(child->total, 6);
    KEXPECT_EQ(child->resident, 4);

    switch_to(child);
    KEXPECT_EQ(peek(BASE), 0xA0);
    KEXPECT_EQ(peek(BASE + 2 * PG), 0xA2);
    KEXPECT_EQ(peek(BASE + 3 * PG), -1);        /* protection was inherited */
    KEXPECT_EQ(poke(BASE, 0xB0), 0);            /* child writes: gets a copy */
    KEXPECT_EQ(peek(BASE), 0xB0);
    mm_get_stats(&st1);
    KEXPECT_EQ(st1.user_pages, st0.user_pages + 1);
    KEXPECT_EQ(poke(BASE + 4 * PG, 0xB4), 0);   /* untouched at fork: private */

    switch_to(parent);
    KEXPECT_EQ(peek(BASE), 0xA0);
    KEXPECT_EQ(peek(BASE + 4 * PG), 0);
    KEXPECT_EQ(poke(BASE + PG, 0xC1), 0);       /* parent writes: child keeps old */
    KEXPECT_EQ(vm_protect(parent, BASE + 3 * PG, PG, PROT_READ | PROT_WRITE), 0);
    KEXPECT_EQ(poke(BASE + 3 * PG, 0xC3), 0);
    switch_to(child);
    KEXPECT_EQ(peek(BASE + PG), 0xA1);
    KEXPECT_EQ(vm_protect(child, BASE + 3 * PG, PG, PROT_READ), 0);
    KEXPECT_EQ(peek(BASE + 3 * PG), 0xA3);

    /* Once the child is gone the parent owns its pages again: writing the
     * still-shared page 2 needs no copy. */
    switch_to(parent);
    vmspace_put(child);
    mm_get_stats(&st0);
    KEXPECT_EQ(poke(BASE + 2 * PG, 0xD2), 0);
    mm_get_stats(&st1);
    KEXPECT_EQ(st1.user_pages, st0.user_pages);
    KEXPECT_EQ(peek(BASE + 2 * PG), 0xD2);
    leave(parent);
}

KTEST(vm_shared_objects)
{
    struct vmspace *vm = enter_new();
    KEXPECT(vm != NULL);
    const u32 rw = PROT_READ | PROT_WRITE;
    struct vm_object *obj = vm_object_create("ktest", 3 * PG - 10);
    KEXPECT(!IS_ERR(obj));
    KEXPECT_EQ(obj->npages, 3);
    vaddr_t a = BASE, b = BASE + 64 * PG, c = BASE + 128 * PG;
    KEXPECT_EQ(vm_map_object(vm, &a, 3 * PG, rw, MAP_SHARED | MAP_FIXED, obj, 0), 0);
    KEXPECT_EQ(vm_map_object(vm, &b, 2 * PG, rw, MAP_SHARED | MAP_FIXED, obj, PG), 0);
    KEXPECT_EQ(obj->refcount, 3);
    KEXPECT_EQ(vm_map_object(vm, &c, PG, rw, MAP_SHARED | MAP_FIXED, obj, 100), -EINVAL);
    KEXPECT_EQ(vm_map_object(vm, &c, PG, rw, MAP_SHARED | MAP_FIXED, NULL, 0), -EINVAL);

    /* Two windows onto the same pages. */
    KEXPECT_EQ(poke(a + PG + 8, 0x5EED), 0);
    KEXPECT_EQ(peek(b + 8), 0x5EED);
    KEXPECT_EQ(poke(b + PG, 0xFACE), 0);
    KEXPECT_EQ(peek(a + 2 * PG), 0xFACE);
    KEXPECT_EQ(vm->shared, 4);
    KEXPECT(obj->pages[1] && obj->pages[2] && !obj->pages[0]);
    KEXPECT_EQ(obj->pages[1]->refcount, 3);     /* object + two mappings */

    /* fork keeps sharing: a write in the child is seen by the parent. */
    struct vmspace *child = vmspace_fork(vm);
    KEXPECT(!IS_ERR(child));
    switch_to(child);
    KEXPECT_EQ(peek(a + PG + 8), 0x5EED);
    KEXPECT_EQ(poke(a, 0xC41D), 0);
    switch_to(vm);
    KEXPECT_EQ(peek(a), 0xC41D);
    vmspace_put(child);

    /* A private mapping of the object sees its data, but writes stay local. */
    KEXPECT_EQ(vm_map_object(vm, &c, 3 * PG, rw, MAP_PRIVATE | MAP_FIXED, obj, 0), 0);
    KEXPECT_EQ(peek(c), 0xC41D);
    KEXPECT_EQ(poke(c, 0x1111), 0);
    KEXPECT_EQ(peek(a), 0xC41D);
    KEXPECT_EQ(vm_unmap(vm, c, 3 * PG), 0);

    /* A mapping larger than the object faults beyond its end, until the
     * object grows. */
    KEXPECT_EQ(vm_map_object(vm, &c, 4 * PG, rw, MAP_SHARED | MAP_FIXED, obj, 0), 0);
    KEXPECT_EQ(peek(c + 3 * PG), -1);
    KEXPECT_EQ(vm_object_resize(obj, 4 * PG), 0);
    KEXPECT_EQ(poke(c + 3 * PG, 0x4444), 0);
    KEXPECT_EQ(vm_object_resize(obj, PG), 0);   /* shrinking keeps mapped pages alive */
    KEXPECT_EQ(obj->npages, 1);
    KEXPECT_EQ(peek(c + 3 * PG), 0x4444);

    /* Shared anonymous memory behaves the same across fork. */
    vaddr_t s = BASE + 256 * PG;
    KEXPECT_EQ(vm_map_anon(vm, &s, 2 * PG, rw, MAP_SHARED | MAP_ANONYMOUS | MAP_FIXED), 0);
    KEXPECT_EQ(poke(s, 1), 0);
    child = vmspace_fork(vm);
    KEXPECT(!IS_ERR(child));
    switch_to(child);
    KEXPECT_EQ(poke(s, 2), 0);
    KEXPECT_EQ(poke(s + PG, 3), 0);
    switch_to(vm);
    KEXPECT_EQ(peek(s), 2);
    KEXPECT_EQ(peek(s + PG), 3);
    vmspace_put(child);

    leave(vm);
    KEXPECT_EQ(obj->refcount, 1);               /* all mappings released theirs */
    vm_object_put(obj);
}

/* --- File mappings ----------------------------------------------------------------- */
static unsigned file_reads;
static u64 file_fail_at = UINT64_MAX;
static ssize_t pattern_read(struct file *f, void *buf, size_t n, u64 *pos)
{
    (void)f;
    file_reads++;
    if (*pos <= file_fail_at && file_fail_at < *pos + n) return -EIO;
    for (size_t i = 0; i < n; i++) ((u8 *)buf)[i] = (u8)((*pos + i) % 251);
    *pos += n;
    return (ssize_t)n;
}
static const struct file_ops pattern_ops = {.read = pattern_read};

KTEST(vm_file_mappings)
{
    static struct file file;
    file = (struct file){.refcount = 1, .ops = &pattern_ops};
    mutex_init(&file.pos_lock);
    struct vmspace *vm = enter_new();
    KEXPECT(vm != NULL);
    vaddr_t addr = BASE;
    const u32 rw = PROT_READ | PROT_WRITE;
    /* Three pages from file offset one page; the file ends 1.5 pages in. */
    KEXPECT_EQ(vm_map_file(vm, &addr, 3 * PG, rw, MAP_PRIVATE | MAP_FIXED, &file, PG, PG + PG / 2), 0);
    KEXPECT_EQ(file.refcount, 2);
    file_reads = 0;
    file_fail_at = UINT64_MAX;
    u8 buf[16];
    KEXPECT_EQ(copy_from_user(buf, UPTR(BASE + 10), sizeof(buf)), 0);
    for (unsigned i = 0; i < sizeof(buf); i++) KEXPECT_EQ(buf[i], (PG + 10 + i) % 251);
    KEXPECT_EQ(file_reads, 1);
    /* Second page: file data up to the end, then zeros. */
    KEXPECT_EQ(copy_from_user(buf, UPTR(BASE + PG + PG / 2 - 8), sizeof(buf)), 0);
    for (unsigned i = 0; i < 8; i++) KEXPECT_EQ(buf[i], (2 * PG + PG / 2 - 8 + i) % 251);
    for (unsigned i = 8; i < 16; i++) KEXPECT_EQ(buf[i], 0);
    /* Third page: beyond the file, zero-filled without asking the file. */
    KEXPECT_EQ(file_reads, 2);
    KEXPECT_EQ(peek(BASE + 2 * PG), 0);
    KEXPECT_EQ(file_reads, 2);
    /* Writes go to the private copy only; cached pages are not read again. */
    KEXPECT_EQ(poke(BASE, 0x12345678), 0);
    KEXPECT_EQ(peek(BASE), 0x12345678);
    KEXPECT_EQ(file_reads, 2);

    /* A read error surfaces as a fault, and can be retried. */
    vaddr_t bad = BASE + 16 * PG;
    KEXPECT_EQ(vm_map_file(vm, &bad, PG, PROT_READ, MAP_PRIVATE | MAP_FIXED, &file, 8 * PG, PG), 0);
    file_fail_at = 8 * PG + 5;
    KEXPECT_EQ(peek(bad), -1);
    KEXPECT_EQ(vm_fault(vm, bad, VM_ACCESS_READ), -EIO);
    file_fail_at = UINT64_MAX;
    KEXPECT(peek(bad) >= 0);

    /* Shared file mappings exist only as read-only views. */
    vaddr_t shared = BASE + 32 * PG;
    KEXPECT_EQ(vm_map_file(vm, &shared, PG, rw, MAP_SHARED | MAP_FIXED, &file, 0, PG), -ENODEV);
    KEXPECT_EQ(vm_map_file(vm, &shared, PG, PROT_READ, MAP_SHARED | MAP_FIXED, &file, 0, PG), 0);
    KEXPECT(peek(shared) >= 0);
    KEXPECT_EQ(vm_protect(vm, shared, PG, rw), -EACCES);
    KEXPECT_EQ(poke(shared, 1), -EFAULT);
    KEXPECT_EQ(vm_map_file(vm, &shared, PG, rw, MAP_PRIVATE | MAP_FIXED, &file, 77, PG), -EINVAL);
    KEXPECT_EQ(vm_map_file(vm, &shared, PG, rw, MAP_PRIVATE | MAP_FIXED, NULL, 0, PG), -EINVAL);

    /* Splitting an area keeps both halves backed by the right file bytes. */
    KEXPECT_EQ(file.refcount, 4);
    KEXPECT_EQ(vm_unmap(vm, BASE + PG, PG), 0);
    KEXPECT_EQ(file.refcount, 5);               /* one area became two */
    KEXPECT_EQ(peek(BASE), 0x12345678);
    KEXPECT_EQ(peek(BASE + 2 * PG), 0);
    struct vmspace *child = vmspace_fork(vm);
    KEXPECT(!IS_ERR(child));
    KEXPECT_EQ(file.refcount, 9);               /* four areas, copied */
    vmspace_put(child);
    KEXPECT_EQ(file.refcount, 5);
    leave(vm);
    KEXPECT_EQ(file.refcount, 1);
}

KTEST(vm_physical_mappings)
{
    struct vmspace *vm = enter_new();
    KEXPECT(vm != NULL);
    struct page *page = page_alloc(1, GFP_ZERO);
    KEXPECT(page != NULL);
    paddr_t pa = page_to_phys(page);
    u32 *direct = page_address(page);
    vaddr_t addr = BASE;
    const u32 rw = PROT_READ | PROT_WRITE;
    KEXPECT_EQ(vm_map_phys(vm, &addr, 2 * PG, rw, MAP_PRIVATE | MAP_FIXED, pa, IOMAP_WC), -EINVAL);
    KEXPECT_EQ(vm_map_phys(vm, &addr, 2 * PG, rw | PROT_EXEC, MAP_SHARED | MAP_FIXED, pa, IOMAP_WC),
               -EINVAL);
    KEXPECT_EQ(vm_map_phys(vm, &addr, 2 * PG, rw, MAP_SHARED | MAP_FIXED, pa + 5, IOMAP_WC), -EINVAL);
    KEXPECT_EQ(vm_map_phys(vm, &addr, 2 * PG, rw, MAP_SHARED | MAP_FIXED, pa, 7), -EINVAL);
    KEXPECT_EQ(vm_map_phys(vm, &addr, 2 * PG, rw, MAP_SHARED | MAP_FIXED, pa, IOMAP_WC), 0);
    KEXPECT_EQ(poke(BASE + PG + 4, 0xF00DF00D), 0);
    KEXPECT_EQ(direct[PG / 4 + 1], 0xF00DF00D);
    direct[2] = 0x600DCAFE;
    KEXPECT_EQ(peek(BASE + 8), 0x600DCAFE);
    pte_t *pte = pt_walk(&vm->arch, BASE, false);
    KEXPECT(pte && (*pte & PTE_ADDR) == pa && (*pte & PTE_U) && (*pte & PTE_NX) == pte_nx);
    if (cpu_has(CPU_PAT)) KEXPECT((*pte & (PTE_PWT | PTE_PCD)) == PTE_PWT);
    KEXPECT_EQ(vm->resident, 0);                /* device memory is not counted */
    KEXPECT_EQ(vm_protect(vm, BASE, PG, PROT_READ | PROT_EXEC), -EACCES);
    /* fork maps the same frames again on demand. */
    struct vmspace *child = vmspace_fork(vm);
    KEXPECT(!IS_ERR(child));
    switch_to(child);
    KEXPECT_EQ(peek(BASE + 8), 0x600DCAFE);
    switch_to(vm);
    vmspace_put(child);
    leave(vm);
    /* Unmapping never frees the frames: they are still ours. */
    KEXPECT_EQ(page->refcount, 1);
    KEXPECT_EQ(direct[2], 0x600DCAFE);
    page_free(page, 1);
}

KTEST(vm_stack_grows_down_to_a_guard)
{
    struct vmspace *vm = enter_new();
    KEXPECT(vm != NULL);
    const u32 rw = PROT_READ | PROT_WRITE;
    vaddr_t stack = USER_STACK_TOP - 4 * PG;
    KEXPECT_EQ(vm_map_anon(vm, &stack, 4 * PG, rw, MAP_PRIVATE | MAP_FIXED | VMA_STACK), 0);
    KEXPECT_EQ(poke(USER_STACK_TOP - 8, 1), 0);
    KEXPECT_EQ(poke(stack - 16, 2), 0);                 /* just below: grows */
    KEXPECT_EQ(vm->total, 5);
    KEXPECT_EQ(poke(stack - 300 * PG, 3), 0);           /* a big frame */
    KEXPECT_EQ(vm->total, 304);
    KEXPECT_EQ(vm->resident, 3);
    KEXPECT_EQ(peek(stack - 150 * PG), 0);
    KEXPECT_EQ(poke(USER_STACK_TOP - (8ul << 20) - PG, 4), -EFAULT);    /* over the limit */
    KEXPECT_EQ(vm->total, 304);

    /* A mapping below stops the growth one guard page early. */
    vaddr_t below = stack - 400 * PG;
    KEXPECT_EQ(vm_map_anon(vm, &below, 4 * PG, rw, MAP_PRIVATE | MAP_FIXED), 0);
    KEXPECT_EQ(poke(below + 5 * PG, 5), 0);             /* room for a guard remains */
    KEXPECT_EQ(poke(below + 4 * PG, 6), -EFAULT);       /* this would touch */
    KEXPECT_EQ(poke(below + 3 * PG, 7), 0);             /* the other mapping works */
    /* Ordinary areas do not grow. */
    KEXPECT_EQ(poke(below - 8, 8), -EFAULT);
    leave(vm);

    /* mmap keeps out of the space a stack may still grow into. */
    vm = enter_new();
    KEXPECT(vm != NULL);
    stack = USER_STACK_TOP - 4 * PG;
    KEXPECT_EQ(vm_map_anon(vm, &stack, 4 * PG, rw, MAP_PRIVATE | MAP_FIXED | VMA_STACK), 0);
    vaddr_t hint = stack - 64 * PG, placed = 0;
    KEXPECT_EQ(vm_map_anon(vm, &hint, 16 * PG, rw, MAP_PRIVATE), 0);   /* explicit: allowed */
    KEXPECT_EQ(hint, stack - 64 * PG);
    vm->mmap_hint = stack - 1024 * PG;          /* as if everything below were taken */
    KEXPECT_EQ(vm_map_anon(vm, &placed, 16 * PG, rw, MAP_PRIVATE), 0);
    KEXPECT(placed + 16 * PG <= stack - 64 * PG);
    vm->mmap_hint = stack - 40 * PG;            /* only the reserve is left: look elsewhere */
    placed = 0;
    KEXPECT_EQ(vm_map_anon(vm, &placed, 16 * PG, rw, MAP_PRIVATE), 0);
    KEXPECT(placed + 16 * PG <= stack - 64 * PG);
    leave(vm);
}

static void churn(void)
{
    struct vmspace *vm = enter_new();
    if (!vm) return;
    const u32 rw = PROT_READ | PROT_WRITE;
    vaddr_t a = BASE, s = USER_STACK_TOP - 2 * PG, o = BASE + 4096 * PG, far = 0;
    struct vm_object *obj = vm_object_create("churn", 8 * PG);
    vm_map_anon(vm, &a, 600 * PG, rw, MAP_PRIVATE | MAP_FIXED);
    vm_map_anon(vm, &s, 2 * PG, rw, MAP_PRIVATE | MAP_FIXED | VMA_STACK);
    vm_map_anon(vm, &far, 64 * PG, rw, MAP_SHARED);
    if (!IS_ERR(obj)) vm_map_object(vm, &o, 8 * PG, rw, MAP_SHARED | MAP_FIXED, obj, 0);
    for (unsigned i = 0; i < 600; i += 3) (void)poke(a + i * PG, i);
    for (unsigned i = 0; i < 8; i++) (void)poke(o + i * PG, i);
    (void)poke(s - 40 * PG, 1);
    (void)poke(far + 9 * PG, 1);
    struct vmspace *child = vmspace_fork(vm);
    if (!IS_ERR(child)) {
        switch_to(child);
        for (unsigned i = 0; i < 600; i += 6) (void)poke(a + i * PG, i + 1);
        vm_protect(child, a + 100 * PG, 50 * PG, PROT_READ);
        vm_unmap(child, a + 200 * PG, 100 * PG);
        switch_to(vm);
        for (unsigned i = 3; i < 600; i += 6) (void)poke(a + i * PG, i + 2);
        vmspace_put(child);
    }
    vm_protect(vm, a, 10 * PG, PROT_NONE);
    vm_unmap(vm, a + 300 * PG, 7 * PG);
    leave(vm);
    if (!IS_ERR(obj)) vm_object_put(obj);
}

KTEST(vm_no_leaks_after_exit)
{
    struct mm_stats before, after;
    churn();                                    /* warms up slab caches */
    mm_get_stats(&before);
    for (int i = 0; i < 3; i++) churn();
    mm_get_stats(&after);
    KEXPECT_EQ(after.free_pages, before.free_pages);
    KEXPECT_EQ(after.user_pages, before.user_pages);
    KEXPECT_EQ(after.page_table_pages, before.page_table_pages);
    KEXPECT_EQ(after.heap_bytes, before.heap_bytes);
    KEXPECT(arch_vmspace_loaded() == &kernel_space);
}

/* --- User copies -------------------------------------------------------------------- */
KTEST(usercopy_bad_pointers)
{
    char buf[64];
    /* Without an address space every user pointer is bad. */
    KEXPECT_EQ(copy_from_user(buf, UPTR(BASE), 8), -EFAULT);
    KEXPECT_EQ(copy_to_user(UPTR(BASE), "x", 1), -EFAULT);

    struct vmspace *vm = enter_new();
    KEXPECT(vm != NULL);
    vaddr_t addr = BASE;
    KEXPECT_EQ(vm_map_anon(vm, &addr, 2 * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED), 0);
    vaddr_t end = BASE + 2 * PG;

    KEXPECT_EQ(copy_from_user(buf, NULL, 8), -EFAULT);
    KEXPECT_EQ(copy_to_user(NULL, buf, 8), -EFAULT);
    KEXPECT_EQ(copy_from_user(buf, UPTR(16), 8), -EFAULT);
    KEXPECT_EQ(copy_from_user(buf, UPTR(BASE + 100 * PG), 8), -EFAULT);
    KEXPECT_EQ(copy_from_user(buf, NULL, 0), 0);        /* nothing to touch */
    KEXPECT_EQ(copy_to_user(UPTR(1), buf, 0), 0);

    /* Kernel addresses are refused before anything is touched. */
    static char secret[32] = "kernel secret";
    KEXPECT_EQ(copy_from_user(buf, secret, sizeof(secret)), -EFAULT);
    KEXPECT_EQ(copy_to_user(secret, "overwritten!", 12), -EFAULT);
    KEXPECT(!strcmp(secret, "kernel secret"));
    KEXPECT_EQ(clear_user(secret, sizeof(secret)), -EFAULT);
    KEXPECT(!strcmp(secret, "kernel secret"));
    KEXPECT_EQ(copy_from_user(buf, UPTR(USER_END - 4), 8), -EFAULT);
    KEXPECT_EQ(copy_from_user(buf, UPTR(USER_END), 1), -EFAULT);
    KEXPECT_EQ(copy_from_user(buf, UPTR(BASE), (size_t)-1), -EFAULT);
    KEXPECT_EQ(copy_from_user(buf, UPTR((vaddr_t)-8), 16), -EFAULT);   /* wraps around */
#ifdef __x86_64__
    KEXPECT_EQ(copy_from_user(buf, UPTR(0x0000800000000000ul), 8), -EFAULT);    /* non-canonical */
    KEXPECT_EQ(copy_from_user(buf, UPTR(0x8000000000001000ul), 8), -EFAULT);
#endif

    /* A copy that runs off the end of a mapping fails, and what could not
     * be read is zeroed, not left as stale kernel stack. */
    KEXPECT_EQ(poke(end - 4, 0x41414141), 0);
    memset(buf, 0x7F, sizeof(buf));
    KEXPECT_EQ(copy_from_user(buf, UPTR(end - 4), 16), -EFAULT);
    KEXPECT(buf[0] == 0x41 && buf[3] == 0x41);
    for (unsigned i = 4; i < 16; i++) KEXPECT_EQ(buf[i], 0);
    KEXPECT_EQ(buf[16], 0x7F);
    KEXPECT_EQ(copy_to_user(UPTR(end - 4), buf, 16), -EFAULT);
    KEXPECT_EQ(clear_user(UPTR(end - 4), 16), -EFAULT);
    KEXPECT_EQ(clear_user(UPTR(end - 16), 16), 0);
    KEXPECT_EQ(peek(end - 4), 0);

    /* Read-only memory cannot be written through the kernel either. */
    KEXPECT_EQ(vm_protect(vm, BASE, PG, PROT_READ), 0);
    KEXPECT_EQ(copy_to_user(UPTR(BASE), buf, 8), -EFAULT);
    KEXPECT_EQ(clear_user(UPTR(BASE), 8), -EFAULT);
    KEXPECT_EQ(copy_from_user(buf, UPTR(BASE), 8), 0);

    KEXPECT(access_ok(UPTR(BASE), PG) && access_ok(UPTR(USER_END - 1), 1));
    KEXPECT(access_ok(NULL, 0));
    KEXPECT(!access_ok(NULL, 1) && !access_ok(UPTR(USER_END - 1), 2));
    KEXPECT(!access_ok(UPTR(BASE), (size_t)-1) && !access_ok(secret, 1));
    leave(vm);
}

KTEST(usercopy_strings_and_blocks)
{
    struct vmspace *vm = enter_new();
    KEXPECT(vm != NULL);
    vaddr_t addr = BASE;
    KEXPECT_EQ(vm_map_anon(vm, &addr, 300 * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED), 0);
    char buf[32];
    KEXPECT_EQ(copy_to_user(UPTR(BASE + 100), "hello, user", 12), 0);
    KEXPECT_EQ(strncpy_from_user(buf, UPTR(BASE + 100), sizeof(buf)), 11);
    KEXPECT(!strcmp(buf, "hello, user"));
    KEXPECT_EQ(strncpy_from_user(buf, UPTR(BASE + 100), 12), 11);      /* exact fit */
    KEXPECT_EQ(strncpy_from_user(buf, UPTR(BASE + 100), 11), -ENAMETOOLONG);
    KEXPECT_EQ(strncpy_from_user(buf, UPTR(BASE + 100), 0), -ENAMETOOLONG);
    KEXPECT_EQ(strncpy_from_user(buf, UPTR(BASE + 5000), sizeof(buf)), 0);     /* empty */
    KEXPECT_EQ(buf[0], 0);
    KEXPECT_EQ(strncpy_from_user(buf, NULL, sizeof(buf)), -EFAULT);
    KEXPECT_EQ(strncpy_from_user(buf, (const char *)&kernel_process, sizeof(buf)), -EFAULT);
    /* An unterminated string that runs into unmapped memory. */
    vaddr_t end = BASE + 300 * PG;
    KEXPECT_EQ(copy_to_user(UPTR(end - 6), "abcdef", 6), 0);
    KEXPECT_EQ(strncpy_from_user(buf, UPTR(end - 6), sizeof(buf)), -EFAULT);
    KEXPECT_EQ(strncpy_from_user(buf, UPTR(end - 6), 6), -ENAMETOOLONG);

    /* A megabyte in one call, faulting in 256 pages on the way; odd sizes
     * exercise the word and byte tails. */
    size_t size = (1 << 20) + 3;
    u8 *block = kmalloc(size), *back = kmalloc(size);
    KEXPECT(block && back);
    for (size_t i = 0; i < size; i++) block[i] = (u8)(i ^ (i >> 8));
    KEXPECT_EQ(copy_to_user(UPTR(BASE + 20 * PG + 1), block, size), 0);
    KEXPECT_EQ(copy_from_user(back, UPTR(BASE + 20 * PG + 1), size), 0);
    KEXPECT(!memcmp(block, back, size));
    for (size_t n = 0; n < 20; n++) {
        memset(back, 0xEE, 32);
        KEXPECT_EQ(copy_from_user(back, UPTR(BASE + 20 * PG + 1 + n), n), 0);
        KEXPECT(!memcmp(back, block + n, n) && back[n] == 0xEE);
    }
    KEXPECT_EQ(clear_user(UPTR(BASE + 20 * PG + 3), 4099), 0);
    KEXPECT_EQ(copy_from_user(back, UPTR(BASE + 20 * PG + 1), 4200), 0);
    KEXPECT(back[0] == block[0] && back[1] == block[1] && back[2] == 0 && back[4100] == 0);
    KEXPECT_EQ(back[4101], block[4101]);
    kfree(block);
    kfree(back);

    int value = 0;
    KEXPECT_EQ(put_user(1234, (int *)UPTR(BASE + 8)), 0);
    KEXPECT_EQ(get_user(value, (int *)UPTR(BASE + 8)), 0);
    KEXPECT_EQ(value, 1234);
    KEXPECT_EQ(put_user(1, (int *)NULL), -EFAULT);
    leave(vm);
}
