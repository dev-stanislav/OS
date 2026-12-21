/* Physical pages, kernel heap and kernel mappings. */
#pragma once

#include <arch/memlayout.h>
#include <kernel/list.h>
#include <kernel/types.h>

/* --- Physical pages (buddy allocator) ----------------------------------- */
enum page_flags {
    PG_RESERVED = 1,            /* firmware, kernel image, MMIO holes */
    PG_FREE = 2,                /* head of a free buddy block */
    PG_SLAB = 4,
    PG_USER = 8
};
struct page {
    struct list_node node;      /* free list, or free for the owner */
    u32 refcount;
    u16 flags;
    u8 order;
    u8 __pad;
    void *priv;                 /* owner private (slab, block cache, ...) */
};
#define MAX_ORDER 10            /* largest block: 4 MiB */

#define GFP_ZERO 1              /* clear the memory */
#define GFP_DMA32 2             /* below 4 GiB */
#define GFP_ISA 4               /* below 16 MiB */
#define GFP_USER 8              /* account as user memory */

/* Returns 2^order contiguous pages with refcount 1, or NULL. */
struct page *page_alloc(unsigned order, unsigned gfp) __must_check;
void page_free(struct page *page, unsigned order);
/* Reference counting for order-0 pages; the last put frees the page. */
void page_get(struct page *page);
void page_put(struct page *page);

struct page *phys_to_page(paddr_t pa);  /* NULL when not RAM */
paddr_t page_to_phys(const struct page *page);
void *page_address(const struct page *page);    /* direct-map address */
/* Only for the direct map and the kernel image (not vmalloc). */
static inline void *phys_to_virt(paddr_t pa) { return (void *)((vaddr_t)pa + DIRECT_MAP_BASE); }
paddr_t virt_to_phys(const void *va);
bool is_direct_mapped(const void *va);

/* --- Kernel heap ---------------------------------------------------------
 * Any size; NULL when out of memory; kfree(NULL) is a no-op.  Alignment is at
 * least 16 bytes, and page alignment for sizes >= PAGE_SIZE.  Memory is
 * physically contiguous (usable for DMA) up to 4 MiB.  Callable from
 * interrupt context.  Debug builds add canaries, poison freed memory and
 * panic on double free / overflow with the caller's address. */
void *kmalloc(size_t size) __must_check;
void *kzalloc(size_t size) __must_check;
void *kcalloc(size_t n, size_t size) __must_check;      /* overflow checked */
void *krealloc(void *ptr, size_t size) __must_check;
void kfree(const void *ptr);
size_t ksize(const void *ptr);
char *kstrdup(const char *s) __must_check;
char *kasprintf(const char *fmt, ...) __printf(1, 2);

/* Virtually contiguous memory with guard pages; thread context only. */
void *vmalloc(size_t size) __must_check;
void *vzalloc(size_t size) __must_check;
void vfree(const void *ptr);

/* Device registers and frame buffers. */
#define IOMAP_UC 0
#define IOMAP_WC 1              /* write combining when PAT is available */
#define IOMAP_WB 2
void *ioremap(paddr_t pa, size_t size, unsigned cache) __must_check;
void iounmap(void *va);

/* Zeroed, page aligned, physically contiguous, below 4 GiB. */
void *dma_alloc(size_t size, paddr_t *pa) __must_check;
void dma_free(void *va, size_t size);

struct mm_stats {
    u64 total_pages, free_pages, reserved_pages;
    u64 heap_bytes, vmalloc_bytes, page_table_pages, user_pages, stack_pages;
    u64 alloc_count, free_count;
};
void mm_get_stats(struct mm_stats *out);
/* Caches register here to give memory back; returns pages released. */
void mm_register_shrinker(size_t (*shrink)(size_t want_pages));
size_t mm_reclaim(size_t want_pages);
