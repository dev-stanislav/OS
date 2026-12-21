/* Kernel virtual address space above the direct map: vmalloc, ioremap and
 * kernel stacks.  Every area has an unmapped guard page on both sides, so
 * running off either end faults instead of corrupting a neighbour. */
#define LOG_CHANNEL "mm"
#include <arch/x86.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>

enum { AREA_VMALLOC, AREA_IOREMAP, AREA_STACK };
struct area {
    struct list_node node;      /* sorted by address */
    vaddr_t start;              /* first mapped byte */
    size_t size;                /* mapped bytes, page aligned */
    unsigned kind;
};
static list_t areas = LIST_INIT(areas);
static struct spinlock lock = SPINLOCK_INIT;

/* First fit.  The area list is short (stacks, frame buffers, a few tables). */
static struct area *area_reserve(size_t size, unsigned kind)
{
    if (!size || size > VMALLOC_END - VMALLOC_START - 2 * PAGE_SIZE) return NULL;
    size = ALIGN_UP(size, PAGE_SIZE);
    struct area *area = kmalloc(sizeof(*area));
    if (!area) return NULL;
    area->size = size;
    area->kind = kind;

    irqflags_t flags = spin_lock(&lock);
    vaddr_t candidate = VMALLOC_START + PAGE_SIZE;
    struct area *next;
    list_for_each(next, &areas, node) {
        if (next->start - PAGE_SIZE >= candidate + size) break;
        candidate = next->start + next->size + PAGE_SIZE;
    }
    if (candidate + size + PAGE_SIZE > VMALLOC_END || candidate + size < candidate) {
        spin_unlock(&lock, flags);
        kfree(area);
        return NULL;
    }
    area->start = candidate;
    list_insert_before(&next->node, &area->node);
    spin_unlock(&lock, flags);
    return area;
}

/* Finds and unlinks (when `take`) the area that contains `va`. */
static struct area *area_find(vaddr_t va, bool take)
{
    irqflags_t flags = spin_lock(&lock);
    struct area *area, *found = NULL;
    list_for_each(area, &areas, node) {
        if (va >= area->start && va - area->start < area->size) {
            found = area;
            if (take) list_remove(&area->node);
            break;
        }
    }
    spin_unlock(&lock, flags);
    return found;
}

static void area_release_pages(struct area *area, size_t mapped)
{
    for (size_t off = 0; off < mapped; off += PAGE_SIZE) {
        pte_t *pte = pt_walk(&kernel_space, area->start + off, false);
        if (!pte || !(*pte & PTE_P)) continue;
        struct page *page = phys_to_page(*pte & PTE_ADDR);
        kunmap_range(area->start + off, PAGE_SIZE);
        if (page) page_free(page, 0);
    }
}

static void *area_alloc_pages(size_t size, unsigned kind, bool zero)
{
    /* A request that cannot succeed should not first eat all memory. */
    if (size / PAGE_SIZE >= page_free_count()) return NULL;
    struct area *area = area_reserve(size, kind);
    if (!area) return NULL;
    for (size_t off = 0; off < area->size; off += PAGE_SIZE) {
        struct page *page = page_alloc(0, zero ? GFP_ZERO : 0);
        if (!page || kmap_range(area->start + off, page_to_phys(page), PAGE_SIZE,
                                PTE_W | pte_nx)) {
            if (page) page_free(page, 0);
            area_release_pages(area, off);
            area_find(area->start, true);
            kfree(area);
            return NULL;
        }
    }
    return (void *)area->start;
}

static size_t area_free(const void *ptr, unsigned kind, const char *who)
{
    struct area *area = area_find((vaddr_t)ptr, true);
    if (!area || area->start != ALIGN_DOWN((vaddr_t)ptr, PAGE_SIZE) || area->kind != kind)
        panic("%s: %p is not an allocated area", who, ptr);
    size_t size = area->size;
    if (kind == AREA_IOREMAP) kunmap_range(area->start, size);
    else area_release_pages(area, size);
    kfree(area);
    return size;
}

void *vmalloc(size_t size)
{
    void *p = area_alloc_pages(size, AREA_VMALLOC, false);
    if (p) mm_vmalloc_bytes += ALIGN_UP(size, PAGE_SIZE);
    return p;
}
void *vzalloc(size_t size)
{
    void *p = area_alloc_pages(size, AREA_VMALLOC, true);
    if (p) mm_vmalloc_bytes += ALIGN_UP(size, PAGE_SIZE);
    return p;
}
void vfree(const void *ptr)
{
    if (ptr) mm_vmalloc_bytes -= area_free(ptr, AREA_VMALLOC, "vfree");
}

bool vmalloc_owns(const void *ptr)
{
    return (vaddr_t)ptr >= VMALLOC_START && (vaddr_t)ptr < VMALLOC_END;
}
size_t vmalloc_size(const void *ptr)
{
    struct area *area = area_find((vaddr_t)ptr, false);
    return area && area->start == (vaddr_t)ptr ? area->size : 0;
}

void *kstack_alloc(size_t size)
{
    void *p = area_alloc_pages(size, AREA_STACK, false);
    if (p) mm_stack_pages += ALIGN_UP(size, PAGE_SIZE) / PAGE_SIZE;
    return p;
}
void kstack_free(void *stack)
{
    if (stack) mm_stack_pages -= area_free(stack, AREA_STACK, "kstack_free") / PAGE_SIZE;
}

/* PAT entry 1 was programmed as write combining (cpu_init), entry 3 is
 * uncached; without PAT the same bits select the strongest uncached mode. */
void *ioremap(paddr_t pa, size_t size, unsigned cache)
{
    size_t offset = (size_t)(pa & (PAGE_SIZE - 1));
    if (!size || size + offset < size || pa + size < pa) return NULL;
    pte_t flags = PTE_W | pte_nx;
    if (cache == IOMAP_UC || (cache == IOMAP_WC && !cpu_has(CPU_PAT))) flags |= PTE_PCD | PTE_PWT;
    else if (cache == IOMAP_WC) flags |= PTE_PWT;
    else if (cache != IOMAP_WB) return NULL;

    struct area *area = area_reserve(size + offset, AREA_IOREMAP);
    if (!area) return NULL;
    if (kmap_range(area->start, pa - offset, area->size, flags)) {
        kunmap_range(area->start, area->size);
        area_find(area->start, true);
        kfree(area);
        return NULL;
    }
    return (void *)(area->start + offset);
}
void iounmap(void *va)
{
    if (va) area_free(va, AREA_IOREMAP, "iounmap");
}

static int dma_order(size_t size)
{
    for (unsigned order = 0; order <= MAX_ORDER; order++)
        if ((PAGE_SIZE << order) >= size) return (int)order;
    return -1;
}
void *dma_alloc(size_t size, paddr_t *pa)
{
    int order = size ? dma_order(size) : -1;
    if (order < 0) return NULL;
    struct page *page = page_alloc((unsigned)order, GFP_DMA32 | GFP_ZERO);
    if (!page) return NULL;
    if (pa) *pa = page_to_phys(page);
    return page_address(page);
}
void dma_free(void *va, size_t size)
{
    if (!va) return;
    int order = dma_order(size);
    struct page *page = is_direct_mapped(va) ? phys_to_page(virt_to_phys(va)) : NULL;
    if (order < 0 || !page) panic("dma_free: %p (%zu bytes) is not a DMA buffer", va, size);
    page_free(page, (unsigned)order);
}
