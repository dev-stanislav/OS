/* Page tables.  i686 (PAE, 3 levels) and x86_64 (4 levels) share the entry
 * format, so one walker serves both.
 *
 * Kernel mappings live in tables that every address space shares: the whole
 * top gigabyte directory on i686, the upper root entries on x86_64 (created
 * here, before the first user address space copies them). */
#define LOG_CHANNEL "mm"
#include <arch/x86.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>

extern char __text_start[], __text_end[], __rodata_start[], __rodata_end[];
extern char __ksyms_start[], __kernel_end[], __kernel_phys_start[];
#ifdef __x86_64__
extern pte_t boot_pml4[];
#define BOOT_ROOT boot_pml4
#else
extern pte_t boot_pdpt[];
#define BOOT_ROOT boot_pdpt
#endif

struct arch_vmspace kernel_space;
static struct arch_vmspace *loaded = &kernel_space;

static pte_t *table_of(pte_t entry) { return phys_to_virt(entry & PTE_ADDR); }

void tlb_flush_page(vaddr_t va) { __asm__ volatile("invlpg (%0)" : : "r"(va) : "memory"); }
void tlb_flush_all(void)
{
    uintptr_t cr4 = read_cr4();
    if (cr4 & CR4_PGE) {                /* global entries survive a CR3 reload */
        write_cr4(cr4 & ~(uintptr_t)CR4_PGE);
        write_cr4(cr4);
    } else {
        write_cr3(read_cr3());
    }
}

/* The entry for `va` at `level` (0 = 4 KiB page).  A 2 MiB mapping on the way
 * is returned as it is, or split into a page table when creating. */
static pte_t *walk(struct arch_vmspace *space, vaddr_t va, unsigned target, bool create)
{
    pte_t *table = space->root_va;
    bool user = va < USER_END;
    for (unsigned level = PT_LEVELS - 1; level > target; level--) {
        pte_t *entry = &table[pt_index(va, level)];
        if (!(*entry & PTE_P)) {
            if (!create) return NULL;
            struct page *page = page_table_alloc();
            if (!page) return NULL;
            pte_t flags = PTE_P | PTE_W | (user ? PTE_U : 0);
#ifndef __x86_64__
            /* PAE: the four root entries have no permission bits. */
            if (level == PT_LEVELS - 1) flags = PTE_P;
#endif
            *entry = page_to_phys(page) | flags;
        } else if (*entry & PTE_PS) {
            if (!create) return entry;
            struct page *page = page_table_alloc();
            if (!page) return NULL;
            pte_t *pt = page_address(page);
            pte_t base = *entry & ~(pte_t)PTE_PS;
            for (unsigned i = 0; i < 512; i++) pt[i] = base + (pte_t)i * PAGE_SIZE;
            *entry = page_to_phys(page) | PTE_P | PTE_W;
            tlb_flush_all();
        }
        table = table_of(*entry);
    }
    return &table[pt_index(va, target)];
}

pte_t *pt_walk(struct arch_vmspace *space, vaddr_t va, bool create)
{
    return walk(space, va, 0, create);
}

bool kernel_address_mapped(uintptr_t address, size_t size)
{
    if (address < DIRECT_MAP_BASE || address + size < address) return false;
    for (vaddr_t va = ALIGN_DOWN(address, PAGE_SIZE); va < address + size; va += PAGE_SIZE) {
        pte_t *pte = kernel_space.root_va ? pt_walk(&kernel_space, va, false) : NULL;
        if (!pte || !(*pte & PTE_P)) return false;
    }
    return true;
}

int kmap_range(vaddr_t va, paddr_t pa, size_t size, pte_t flags)
{
    for (size_t off = 0; off < size; off += PAGE_SIZE) {
        pte_t *pte = pt_walk(&kernel_space, va + off, true);
        if (!pte) return -ENOMEM;
        *pte = (pa + off) | PTE_P | PTE_G | flags;
    }
    return 0;
}

void kunmap_range(vaddr_t va, size_t size)
{
    for (size_t off = 0; off < size; off += PAGE_SIZE) {
        pte_t *pte = pt_walk(&kernel_space, va + off, false);
        if (!pte || (*pte & PTE_PS) || !*pte) continue;
        *pte = 0;
        tlb_flush_page(va + off);
    }
}

void kprotect_range(vaddr_t va, size_t size, pte_t flags)
{
    for (size_t off = 0; off < size; off += PAGE_SIZE) {
        pte_t *pte = pt_walk(&kernel_space, va + off, true);
        if (!pte || !(*pte & PTE_P)) continue;
        *pte = (*pte & PTE_ADDR) | PTE_P | PTE_G | flags;
        tlb_flush_page(va + off);
    }
}

/* Permissions of a page of the kernel image, by section. */
static pte_t image_flags(paddr_t pa)
{
    vaddr_t va = (vaddr_t)pa + KERNEL_IMAGE_BASE;
    if (va >= (vaddr_t)__text_start && va < (vaddr_t)__text_end) return 0;
    if ((va >= (vaddr_t)__rodata_start && va < (vaddr_t)__rodata_end) ||
        (va >= (vaddr_t)__ksyms_start && va < (vaddr_t)__kernel_end))
        return pte_nx;
    return PTE_W | pte_nx;
}

void paging_init(void)
{
    kernel_space.root_va = BOOT_ROOT;
    kernel_space.root = virt_to_phys(BOOT_ROOT);

    /* The direct map: 2 MiB pages, never executable.  The kernel image is
     * part of it (on x86_64 through a second window onto the same tables)
     * and gets 4 KiB pages with W^X permissions. */
    paddr_t image_start = (uintptr_t)__kernel_phys_start;
    paddr_t image_end = virt_to_phys(__kernel_end);
    for (paddr_t pa = 0; pa < direct_map_end; pa += LARGE_PAGE) {
        vaddr_t va = DIRECT_MAP_BASE + (vaddr_t)pa;
        if (pa < image_end && pa + LARGE_PAGE > image_start) {
            for (paddr_t page = pa; page < pa + LARGE_PAGE; page += PAGE_SIZE) {
                pte_t *pte = pt_walk(&kernel_space, DIRECT_MAP_BASE + (vaddr_t)page, true);
                if (!pte) panic("no memory for the kernel page tables");
                *pte = page | PTE_P | PTE_G | image_flags(page);
            }
        } else {
            pte_t *pde = walk(&kernel_space, va, 1, true);
            if (!pde) panic("no memory for the direct map");
            *pde = pa | PTE_P | PTE_W | PTE_PS | PTE_G | pte_nx;
        }
    }
#ifdef __x86_64__
    /* Root entries used later must exist before address spaces copy them. */
    if (!walk(&kernel_space, VMALLOC_START, PT_LEVELS - 2, true))
        panic("no memory for the kernel page tables");
#endif
    /* Drop the identity mapping boot.asm needed: from here on low addresses
     * fault, in particular NULL. */
    kernel_space.root_va[0] = 0;
    write_cr3(kernel_space.root);
    if (cpu_has(CPU_PGE)) write_cr4(read_cr4() | CR4_PGE);
    tlb_flush_all();
}

/* --- User address spaces -------------------------------------------------------- */
int arch_vmspace_init(struct arch_vmspace *space)
{
    struct page *root = page_table_alloc();
    if (!root) return -ENOMEM;
    space->root = page_to_phys(root);
    space->root_va = page_address(root);
#ifdef __x86_64__
    memcpy(space->root_va + PT_USER_TOP, kernel_space.root_va + PT_USER_TOP,
           (512 - PT_USER_TOP) * sizeof(pte_t));
#else
    /* The CPU reads the four PAE root entries when CR3 is loaded, so they
     * must never change afterwards: allocate the user directories now. */
    for (unsigned i = 0; i < PT_USER_TOP; i++) {
        struct page *pd = page_table_alloc();
        if (!pd) {
            arch_vmspace_destroy(space);
            return -ENOMEM;
        }
        space->root_va[i] = page_to_phys(pd) | PTE_P;
    }
    space->root_va[PT_USER_TOP] = kernel_space.root_va[PT_USER_TOP];
#endif
    return 0;
}

static void free_tables(pte_t *table, unsigned level, unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        if (!(table[i] & PTE_P)) continue;
        if (level > 1) free_tables(table_of(table[i]), level - 1, 512);
        page_table_free(phys_to_page(table[i] & PTE_ADDR));
        table[i] = 0;
    }
}

void arch_vmspace_destroy(struct arch_vmspace *space)
{
    if (!space->root_va) return;
    if (loaded == space) arch_vmspace_load(NULL);
    free_tables(space->root_va, PT_LEVELS - 1, PT_USER_TOP);
    page_table_free(phys_to_page(space->root));
    space->root_va = NULL;
    space->root = 0;
}

void arch_vmspace_load(struct arch_vmspace *space)
{
    if (!space) space = &kernel_space;
    if (loaded == space) return;
    irqflags_t flags = irq_save();
    loaded = space;
    write_cr3(space->root);
    irq_restore(flags);
}

struct arch_vmspace *arch_vmspace_loaded(void) { return loaded; }
