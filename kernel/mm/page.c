/* Physical page frames: the memory map of the boot loader becomes a buddy
 * allocator with one struct page per frame. */
#define LOG_CHANNEL "mm"
#include "buddy.h"
#include <arch/x86.h>
#include <kernel/init.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/string.h>

extern char __kernel_phys_start[], __kernel_end[];

static struct buddy buddy;
static struct spinlock lock = SPINLOCK_INIT;
static u64 ram_pages, managed_pages, user_pages;
u64 mm_page_table_pages, mm_stack_pages, mm_heap_bytes, mm_vmalloc_bytes;
u64 mm_alloc_count, mm_free_count;

/* --- Boot-time range lists ---------------------------------------------- */
struct range {
    u64 start, end;             /* bytes, page aligned */
};
struct range_list {
    struct range r[160];
    unsigned n;
};
static struct range_list usable, available, late;

static void ranges_add(struct range_list *list, u64 start, u64 end)
{
    if (start >= end) return;
    if (list->n == ARRAY_SIZE(list->r)) {
        kwarn("too many memory ranges, ignoring %#llx-%#llx", (unsigned long long)start,
              (unsigned long long)end);
        return;
    }
    list->r[list->n++] = (struct range){start, end};
}
static void ranges_subtract(struct range_list *list, u64 start, u64 end)
{
    for (unsigned i = 0; i < list->n; i++) {
        struct range *r = &list->r[i];
        if (end <= r->start || start >= r->end) continue;
        u64 tail_start = end, tail_end = r->end;
        r->end = MAX(start, r->start);          /* keep the part below */
        if (tail_start < tail_end) ranges_add(list, tail_start, tail_end);
        if (r->start >= r->end) {
            *r = list->r[--list->n];
            i--;
        }
    }
}

/* Highest usable address this architecture can map directly. */
#ifdef __x86_64__
#define PHYS_LIMIT ((u64)DIRECT_MAP_SIZE)
#define BOOT_MAPPED 0x100000000ull      /* boot.asm maps 4 GiB */
#else
#define PHYS_LIMIT ((u64)DIRECT_MAP_SIZE)
#define BOOT_MAPPED ((u64)DIRECT_MAP_SIZE)
#endif

paddr_t direct_map_end = BOOT_MAPPED;

static u64 boot_alloc(u64 size)
{
    size = ALIGN_UP(size, PAGE_SIZE);
    struct range *best = NULL;
    for (unsigned i = 0; i < available.n; i++) {
        struct range *r = &available.r[i];
        if (r->end > BOOT_MAPPED || r->end - r->start < size) continue;
        if (!best || r->end > best->end) best = r;     /* keep low memory free */
    }
    if (!best) panic("no room for %llu KiB of boot memory", (unsigned long long)size / 1024);
    best->end -= size;
    return best->end;
}

void page_init(void)
{
    u64 ignored = 0, top = 0;
    for (unsigned i = 0; i < boot_mem_count; i++) {
        const struct boot_mem_region *m = &boot_mem[i];
        if (m->type != BOOT_MEM_USABLE) continue;
        u64 start = ALIGN_UP(m->start, (u64)PAGE_SIZE), end = ALIGN_DOWN(m->end, (u64)PAGE_SIZE);
        if (end > PHYS_LIMIT) {
            ignored += end - MAX(start, PHYS_LIMIT);
            end = PHYS_LIMIT;
        }
        /* Firmware maps may overlap: a later entry replaces the overlap. */
        ranges_subtract(&usable, start, end);
        ranges_add(&usable, start, end);
    }
    /* ... and anything not plainly usable wins over usable. */
    for (unsigned i = 0; i < boot_mem_count; i++)
        if (boot_mem[i].type != BOOT_MEM_USABLE)
            ranges_subtract(&usable, ALIGN_DOWN(boot_mem[i].start, (u64)PAGE_SIZE),
                            ALIGN_UP(boot_mem[i].end, (u64)PAGE_SIZE));
    for (unsigned i = 0; i < usable.n; i++) {
        ram_pages += (usable.r[i].end - usable.r[i].start) / PAGE_SIZE;
        top = MAX(top, usable.r[i].end);
    }
    if (ignored)
        kwarn("ignoring %llu MiB of RAM above %llu MiB%s", (unsigned long long)(ignored >> 20),
              (unsigned long long)(PHYS_LIMIT >> 20),
              sizeof(void *) == 4 ? " (use the x86_64 build)" : "");

    /* What may be handed out: usable minus low memory (BIOS data, video),
     * the kernel image and the boot modules. */
    available = usable;
    ranges_subtract(&available, 0, 0x100000);
    ranges_subtract(&available, (u64)(uintptr_t)__kernel_phys_start,
                    ALIGN_UP(virt_to_phys(__kernel_end), (u64)PAGE_SIZE));
    for (unsigned i = 0; i < boot_module_count; i++)
        ranges_subtract(&available, ALIGN_DOWN(boot_modules[i].phys, (u64)PAGE_SIZE),
                        ALIGN_UP(boot_modules[i].phys + boot_modules[i].size, (u64)PAGE_SIZE));

    u64 npages = top / PAGE_SIZE;
    struct page *pages = phys_to_virt(boot_alloc(npages * sizeof(struct page)));
    buddy_init(&buddy, pages, npages);
    for (unsigned i = 0; i < usable.n; i++)
        for (u64 pfn = usable.r[i].start / PAGE_SIZE; pfn < usable.r[i].end / PAGE_SIZE; pfn++)
            pages[pfn].flags |= PG_RAM;
    for (unsigned i = 0; i < available.n; i++) {
        struct range r = available.r[i];
        if (r.end > BOOT_MAPPED) {              /* not reachable yet */
            ranges_add(&late, MAX(r.start, BOOT_MAPPED), r.end);
            r.end = MAX(r.start, BOOT_MAPPED);
        }
        buddy_add_range(&buddy, r.start / PAGE_SIZE, r.end / PAGE_SIZE);
    }
    managed_pages = buddy.free_pages;
    direct_map_end = MAX(top, BOOT_MAPPED);
}

/* After paging_init() extended the direct map over all RAM. */
void page_init_late(void)
{
    irqflags_t flags = spin_lock(&lock);
    u64 before = buddy.free_pages;
    for (unsigned i = 0; i < late.n; i++)
        buddy_add_range(&buddy, late.r[i].start / PAGE_SIZE, late.r[i].end / PAGE_SIZE);
    managed_pages += buddy.free_pages - before;
    spin_unlock(&lock, flags);
    kinfo("%llu MiB RAM, %llu MiB free, kernel image %lu KiB",
          (unsigned long long)(ram_pages >> 8), (unsigned long long)(buddy.free_pages >> 8),
          (unsigned long)((virt_to_phys(__kernel_end) - (uintptr_t)__kernel_phys_start) >> 10));
}

/* --- Reclaim --------------------------------------------------------------- */
#define MAX_SHRINKERS 16
static size_t (*shrinkers[MAX_SHRINKERS])(size_t);
static struct waitq reclaim_wait = WAITQ_INIT(reclaim_wait);
static bool reclaim_wanted;

void mm_register_shrinker(size_t (*shrink)(size_t want_pages))
{
    for (unsigned i = 0; i < MAX_SHRINKERS; i++) {
        if (shrinkers[i] == shrink) return;
        if (!shrinkers[i]) {
            shrinkers[i] = shrink;
            return;
        }
    }
    kwarn("too many shrinkers");
}

size_t mm_reclaim(size_t want_pages)
{
    size_t got = 0;
    for (unsigned i = 0; i < MAX_SHRINKERS && shrinkers[i] && got < want_pages; i++)
        got += shrinkers[i](want_pages - got);
    return got;
}

/* Memory is low when less than 1/32 of it (at least 64 pages) is free. */
static u64 low_water(void) { return MAX(managed_pages / 32, (u64)64); }

/* page_alloc() never blocks, shrinkers may: they run in this thread. */
static void reclaim_thread(void *arg)
{
    (void)arg;
    for (;;) {
        wait_event(&reclaim_wait, reclaim_wanted);
        reclaim_wanted = false;
        u64 target = 2 * low_water();
        if (buddy.free_pages < target) mm_reclaim((size_t)(target - buddy.free_pages));
    }
}
static int reclaim_init(void)
{
    struct thread *t = kthread_create("kreclaim", reclaim_thread, NULL);
    return IS_ERR(t) ? (int)PTR_ERR(t) : 0;
}
INITCALL_CORE(reclaim_init);

/* --- Allocation -------------------------------------------------------------- */
struct page *page_alloc(unsigned order, unsigned gfp)
{
    unsigned zone = gfp & GFP_ISA ? ZONE_ISA : gfp & GFP_DMA32 ? ZONE_DMA32 : ZONE_NORMAL;
    irqflags_t flags = spin_lock(&lock);
    struct page *page = buddy_alloc(&buddy, order, zone);
    if (page) {
        page->refcount = 1;
        page->priv = NULL;
        page->flags = (page->flags & (PG_RAM | PG_HEAD)) | (gfp & GFP_USER ? PG_USER : 0);
        if (gfp & GFP_USER) user_pages += 1ull << order;
    }
    bool low = buddy.free_pages < low_water() && !reclaim_wanted && shrinkers[0];
    if (low) reclaim_wanted = true;
    spin_unlock(&lock, flags);
    if (low) waitq_wake_one(&reclaim_wait);
    if (page && (gfp & GFP_ZERO)) memset(page_address(page), 0, PAGE_SIZE << order);
    return page;
}

void page_free(struct page *page, unsigned order)
{
    if (!page) return;
    irqflags_t flags = spin_lock(&lock);
    bool user = page->flags & PG_USER;
    int error = buddy_free(&buddy, page, order);
    if (!error && user) user_pages -= 1ull << order;
    spin_unlock(&lock, flags);
    if (error)
        panic("page_free: frame %#llx order %u is not an allocated block (flags %#x, order %u)",
              (unsigned long long)(page - buddy.pages), order, page->flags, page->order);
}

void page_get(struct page *page)
{
    irqflags_t flags = irq_save();
    ASSERT(page->refcount > 0);
    page->refcount++;
    irq_restore(flags);
}

void page_put(struct page *page)
{
    irqflags_t flags = irq_save();
    ASSERT(page->refcount > 0);
    bool last = --page->refcount == 0;
    irq_restore(flags);
    if (last) page_free(page, 0);
}

struct page *page_table_alloc(void)
{
    struct page *page = page_alloc(0, GFP_ZERO);
    if (page) mm_page_table_pages++;
    return page;
}
void page_table_free(struct page *page)
{
    mm_page_table_pages--;
    page_free(page, 0);
}

/* --- Address conversions ------------------------------------------------------ */
struct page *phys_to_page(paddr_t pa)
{
    u64 pfn = pa >> PAGE_SHIFT;
    if (pfn >= buddy.npages || !(buddy.pages[pfn].flags & PG_RAM)) return NULL;
    return &buddy.pages[pfn];
}
paddr_t page_to_phys(const struct page *page)
{
    return (paddr_t)(page - buddy.pages) << PAGE_SHIFT;
}
void *page_address(const struct page *page) { return phys_to_virt(page_to_phys(page)); }

paddr_t virt_to_phys(const void *va)
{
#ifdef __x86_64__
    if ((vaddr_t)va >= KERNEL_IMAGE_BASE) return (vaddr_t)va - KERNEL_IMAGE_BASE;
#endif
    return (vaddr_t)va - DIRECT_MAP_BASE;
}
bool is_direct_mapped(const void *va)
{
#ifdef __x86_64__
    if ((vaddr_t)va >= KERNEL_IMAGE_BASE) return (vaddr_t)va < (vaddr_t)__kernel_end;
#endif
    return (vaddr_t)va >= DIRECT_MAP_BASE && (vaddr_t)va - DIRECT_MAP_BASE < direct_map_end;
}

u64 page_free_count(void) { return buddy.free_pages; }

/* --- Statistics ------------------------------------------------------------------ */
void mm_get_stats(struct mm_stats *out)
{
    irqflags_t flags = irq_save();
    *out = (struct mm_stats){
        .total_pages = ram_pages, .free_pages = buddy.free_pages,
        .reserved_pages = ram_pages - managed_pages, .heap_bytes = mm_heap_bytes,
        .vmalloc_bytes = mm_vmalloc_bytes, .page_table_pages = mm_page_table_pages,
        .user_pages = user_pages, .stack_pages = mm_stack_pages,
        .alloc_count = mm_alloc_count, .free_count = mm_free_count};
    irq_restore(flags);
}
