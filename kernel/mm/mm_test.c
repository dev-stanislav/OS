/* Physical pages, kernel heap, vmalloc, ioremap, DMA memory. */
#include "buddy.h"
#include <arch/io.h>
#include <arch/x86.h>
#include <kernel/init.h>
#include <kernel/internal.h>
#include <kernel/ktest.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/time.h>

extern char __kernel_phys_start[], __kernel_end[], __text_start[];

static u64 free_pages(void)
{
    struct mm_stats st;
    mm_get_stats(&st);
    return st.free_pages;
}

/* --- Pages ------------------------------------------------------------------- */
KTEST(mm_page_orders_and_alignment)
{
    u64 before = free_pages();
    for (unsigned order = 0; order <= MAX_ORDER; order++) {
        struct page *page = page_alloc(order, 0);
        KEXPECT(page != NULL);
        paddr_t pa = page_to_phys(page);
        size_t size = PAGE_SIZE << order;
        KEXPECT(IS_ALIGNED(pa, (paddr_t)size));
        KEXPECT_EQ(page->refcount, 1);
        KEXPECT_EQ(page->order, order);
        KEXPECT(!(page->flags & (PG_FREE | PG_RESERVED)));
        KEXPECT(phys_to_page(pa) == page);
        KEXPECT(phys_to_page(pa + size - 1) == page + (1u << order) - 1);
        u8 *p = page_address(page);
        KEXPECT(virt_to_phys(p) == pa && is_direct_mapped(p));
        p[0] = 0x11, p[size - 1] = 0x22;       /* both ends are real memory */
        KEXPECT(p[0] == 0x11 && p[size - 1] == 0x22);
        KEXPECT_EQ(free_pages(), before - (1u << order));
        page_free(page, order);
        KEXPECT_EQ(free_pages(), before);
    }
    KEXPECT(page_alloc(MAX_ORDER + 1, 0) == NULL);
}

KTEST(mm_page_zero_and_refcount)
{
    u64 before = free_pages();
    struct page *page = page_alloc(1, 0);
    KEXPECT(page != NULL);
    memset(page_address(page), 0xEE, 2 * PAGE_SIZE);
    page_free(page, 1);
    /* The dirty block is the first candidate for the next allocation. */
    page = page_alloc(1, GFP_ZERO);
    KEXPECT(page != NULL);
    const u8 *p = page_address(page);
    for (size_t i = 0; i < 2 * PAGE_SIZE; i++) KEXPECT(p[i] == 0);
    page_free(page, 1);

    page = page_alloc(0, GFP_USER);
    KEXPECT(page != NULL && (page->flags & PG_USER));
    struct mm_stats st;
    mm_get_stats(&st);
    KEXPECT(st.user_pages >= 1);
    page_get(page);
    page_get(page);
    KEXPECT_EQ(page->refcount, 3);
    page_put(page);
    page_put(page);
    KEXPECT_EQ(free_pages(), before - 1);       /* still referenced */
    page_put(page);
    KEXPECT_EQ(free_pages(), before);
    KEXPECT(page->flags & PG_FREE);
}

KTEST(mm_page_zones)
{
    struct page *isa = page_alloc(3, GFP_ISA);
    struct page *dma = page_alloc(3, GFP_DMA32);
    struct page *any = page_alloc(3, 0);
    KEXPECT(isa && dma && any);
    KEXPECT(page_to_phys(isa) + (8 * PAGE_SIZE) <= 16ull << 20);
    KEXPECT(page_to_phys(isa) >= 1ull << 20);   /* never the BIOS area */
    KEXPECT(page_to_phys(dma) + (8 * PAGE_SIZE) <= 1ull << 32);
    /* Ordinary requests leave the scarce low memory alone. */
    struct mm_stats st;
    mm_get_stats(&st);
    if (st.total_pages > 0x4000) KEXPECT(page_to_phys(any) >= 16ull << 20);
    page_free(isa, 3);
    page_free(dma, 3);
    page_free(any, 3);
}

KTEST(mm_page_reserved_regions)
{
    paddr_t image_start = (uintptr_t)__kernel_phys_start;
    paddr_t image_end = virt_to_phys(__kernel_end);
    /* The image is RAM, but never handed out. */
    for (paddr_t pa = image_start; pa < image_end; pa += PAGE_SIZE) {
        struct page *page = phys_to_page(pa);
        KEXPECT(page != NULL);
        KEXPECT((page->flags & PG_RESERVED) && !(page->flags & PG_FREE));
    }
    KEXPECT(virt_to_phys(__text_start) >= image_start && virt_to_phys(__text_start) < image_end);
    KEXPECT(is_direct_mapped(__text_start));
    /* Low memory stays reserved; the video hole is not RAM at all. */
    struct page *low = phys_to_page(0x7000);
    KEXPECT(!low || (low->flags & PG_RESERVED));
    KEXPECT(phys_to_page(0xB8000) == NULL);
    KEXPECT(phys_to_page((paddr_t)1 << 46) == NULL);
    KEXPECT(!is_direct_mapped((void *)VMALLOC_START));
    KEXPECT(!is_direct_mapped((void *)0x1000));
    KEXPECT(virt_to_phys(phys_to_virt(0x123000)) == 0x123000);
}

/* Takes every free page, checks that none of them is something reserved,
 * dirties them, and gives them back in an order that forces merging.  While
 * no memory is left interrupts stay off, so that no other part of the kernel
 * runs into the shortage. */
KTEST(mm_page_exhaustion_and_merging)
{
    struct chain {
        struct chain *next;
        struct page *page;
    };
    paddr_t image_start = (uintptr_t)__kernel_phys_start;
    paddr_t image_end = virt_to_phys(__kernel_end);
    u32 module_crc = 0;
    if (boot_module_count)
        module_crc = crc32(0, boot_modules[0].data, boot_modules[0].size);

    u64 before = free_pages();
    unsigned big = 0;
    struct page *blocks[64];
    while (big < ARRAY_SIZE(blocks) && (blocks[big] = page_alloc(MAX_ORDER, 0))) big++;
    for (unsigned i = 0; i < big; i++) page_free(blocks[i], MAX_ORDER);
    KEXPECT(big > 0);
    KEXPECT_EQ(free_pages(), before);

    struct chain *even = NULL, *odd = NULL;
    u64 count = 0;
    bool bad = false;
    irqflags_t flags = irq_save();
    before = free_pages();
    for (;;) {
        struct page *page = page_alloc(0, 0);
        if (!page) break;
        paddr_t pa = page_to_phys(page);
        bad |= pa < 0x100000 || (pa >= image_start && pa < image_end);
        for (unsigned m = 0; m < boot_module_count; m++)
            bad |= pa + PAGE_SIZE > boot_modules[m].phys &&
                   pa < boot_modules[m].phys + boot_modules[m].size;
        struct chain *link = page_address(page);
        memset(link, 0x5A, PAGE_SIZE);
        link->page = page;
        struct chain **list = count++ & 1 ? &odd : &even;
        link->next = *list;
        *list = link;
    }
    u64 left = free_pages();
    bool none_left = !page_alloc(0, 0) && !page_alloc(4, GFP_ISA) &&
                     !kmalloc(3 * PAGE_SIZE) && !vmalloc(PAGE_SIZE) && !dma_alloc(64, NULL);
    /* Every second page first: nothing can merge until the rest follows. */
    while (even) {
        struct chain *next = even->next;
        page_free(even->page, 0);
        even = next;
    }
    bool fragmented = !page_alloc(1, 0);
    while (odd) {
        struct chain *next = odd->next;
        page_free(odd->page, 0);
        odd = next;
    }
    u64 after = free_pages();
    irq_restore(flags);

    KEXPECT_EQ(count, before);
    KEXPECT_EQ(left, 0);
    KEXPECT(none_left);                         /* every allocator fails cleanly */
    KEXPECT(fragmented);
    KEXPECT(!bad);
    KEXPECT_EQ(after, before);
    /* Fully merged again: the same number of largest blocks exists. */
    unsigned again = 0;
    while (again < ARRAY_SIZE(blocks) && (blocks[again] = page_alloc(MAX_ORDER, 0))) again++;
    for (unsigned i = 0; i < again; i++) page_free(blocks[i], MAX_ORDER);
    KEXPECT_EQ(again, big);
    if (boot_module_count)
        KEXPECT_EQ(crc32(0, boot_modules[0].data, boot_modules[0].size), module_crc);
}

/* --- Heap ---------------------------------------------------------------------- */
static void fill(u8 *p, size_t n, unsigned seed)
{
    for (size_t i = 0; i < n; i++) p[i] = (u8)(seed + i * 7);
}
static bool check(const u8 *p, size_t n, unsigned seed)
{
    for (size_t i = 0; i < n; i++)
        if (p[i] != (u8)(seed + i * 7)) return false;
    return true;
}

KTEST(heap_sizes_and_alignment)
{
    static const size_t sizes[] = {1, 2, 7, 8, 15, 16, 17, 31, 32, 33, 47, 48, 63, 64, 65, 100,
                                   127, 128, 129, 200, 255, 256, 300, 500, 512, 700, 1000, 1024,
                                   1500, 2000, 2024, 2040, 2048, 2049, 3000, 4095, 4096, 4097,
                                   8192, 10000, 65536, 100000, 1 << 20};
    struct mm_stats before, after;
    void *ptrs[ARRAY_SIZE(sizes) * 2];
    mm_get_stats(&before);
    for (unsigned i = 0; i < ARRAY_SIZE(ptrs); i++) {
        size_t size = sizes[i / 2];
        u8 *p = ptrs[i] = kmalloc(size);
        KEXPECT(p != NULL);
        KEXPECT(IS_ALIGNED((uintptr_t)p, size >= PAGE_SIZE ? PAGE_SIZE : 16));
        KEXPECT(ksize(p) >= size);
        KEXPECT(is_direct_mapped(p) && is_direct_mapped(p + size - 1));
        fill(p, size, i);
    }
    /* Nothing overlapped: every block still holds its own pattern. */
    for (unsigned i = 0; i < ARRAY_SIZE(ptrs); i++) KEXPECT(check(ptrs[i], sizes[i / 2], i));
    mm_get_stats(&after);
    KEXPECT_EQ(after.alloc_count - before.alloc_count, ARRAY_SIZE(ptrs));
    KEXPECT(after.heap_bytes > before.heap_bytes + (2 << 20));
    for (unsigned i = 0; i < ARRAY_SIZE(ptrs); i += 2) kfree(ptrs[i]);
    for (unsigned i = 1; i < ARRAY_SIZE(ptrs); i += 2) kfree(ptrs[i]);
    mm_get_stats(&after);
    KEXPECT_EQ(after.heap_bytes, before.heap_bytes);
    KEXPECT_EQ(after.free_count - before.free_count, ARRAY_SIZE(ptrs));
    kfree(NULL);
    KEXPECT_EQ(ksize(NULL), 0);
}

KTEST(heap_many_small_objects)
{
    enum { N = 3000 };
    u64 before = free_pages();
    void **ptrs = kcalloc(N, sizeof(void *));
    KEXPECT(ptrs != NULL);
    for (unsigned round = 0; round < 2; round++) {
        for (unsigned i = 0; i < N; i++) {
            size_t size = 8 + (i * 37) % 900;
            ptrs[i] = kmalloc(size);
            if (!ptrs[i]) ktest_fail(__FILE__, __LINE__, "kmalloc(%zu) failed", size);
            else fill(ptrs[i], size, i);
        }
        /* Free in a scattered order; slabs empty out and are returned. */
        for (unsigned step = 0; step < 7; step++)
            for (unsigned i = step; i < N; i += 7) {
                size_t size = 8 + (i * 37) % 900;
                if (ptrs[i] && !check(ptrs[i], size, i))
                    ktest_fail(__FILE__, __LINE__, "object %u was overwritten", i);
                kfree(ptrs[i]);
            }
    }
    kfree(ptrs);
    /* At most one cached empty slab per size class stays behind. */
    KEXPECT(before - free_pages() <= 16);
}

KTEST(heap_zero_calloc_realloc)
{
    u8 *z = kzalloc(777);
    KEXPECT(z != NULL);
    for (unsigned i = 0; i < 777; i++) KEXPECT(z[i] == 0);
    kfree(z);
    u32 *c = kcalloc(100, sizeof(u32));
    KEXPECT(c != NULL && c[0] == 0 && c[99] == 0);
    kfree(c);
    KEXPECT(kcalloc(SIZE_MAX / 2, 4) == NULL);  /* multiplication overflows */
    KEXPECT(kcalloc(SIZE_MAX, SIZE_MAX) == NULL);

    static const size_t steps[] = {10, 100, 90, 2000, 5000, 70000, 300, 16};
    u8 *p = krealloc(NULL, steps[0]);
    KEXPECT(p != NULL);
    fill(p, steps[0], 9);
    size_t valid = steps[0];
    for (unsigned i = 1; i < ARRAY_SIZE(steps); i++) {
        p = krealloc(p, steps[i]);
        KEXPECT(p != NULL);
        valid = MIN(valid, steps[i]);
        KEXPECT(check(p, valid, 9));
        KEXPECT(ksize(p) >= steps[i]);
    }
    KEXPECT(krealloc(p, 0) == NULL);            /* frees */

    char *s = kstrdup("MiniOS");
    char *f = kasprintf("%s-%d-%x", "heap", 42, 0xbeef);
    KEXPECT(s && f && !strcmp(s, "MiniOS") && !strcmp(f, "heap-42-beef"));
    kfree(s);
    kfree(f);
}

KTEST(heap_huge_and_impossible)
{
    u64 before = free_pages();
    /* More than the largest contiguous block: virtually contiguous instead. */
    size_t size = (PAGE_SIZE << MAX_ORDER) + 12345;
    u8 *big = kmalloc(size);
    KEXPECT(big != NULL);
    KEXPECT(ksize(big) >= size);
    big[0] = 1, big[size - 1] = 2;
    u8 *bigger = krealloc(big, size * 2);
    KEXPECT(bigger != NULL && bigger[0] == 1 && bigger[size - 1] == 2);
    kfree(bigger);
    /* Only page tables for that part of the vmalloc range stay behind. */
    KEXPECT(before - free_pages() <= 16);
    before = free_pages();

    struct mm_stats st;
    mm_get_stats(&st);
    KEXPECT(kmalloc((size_t)st.total_pages * PAGE_SIZE + (64 << 20)) == NULL);
    KEXPECT(kmalloc(SIZE_MAX) == NULL);
    KEXPECT(kmalloc(SIZE_MAX - PAGE_SIZE) == NULL);
    KEXPECT(vmalloc(0) == NULL);
    KEXPECT_EQ(free_pages(), before);
}

static void *irq_object;
static volatile bool irq_alloc_ok, irq_alloc_done;
static void alloc_in_irq(struct ktimer *timer)
{
    (void)timer;
    void *p = kmalloc(200), *q = kmalloc(5000);
    irq_alloc_ok = in_interrupt() && p && q;
    kfree(q);
    kfree(irq_object);                          /* allocated by the thread */
    irq_object = p;
    irq_alloc_done = true;
}

KTEST(heap_from_interrupt_context)
{
    struct ktimer timer;
    ktimer_init(&timer, alloc_in_irq);
    irq_object = kmalloc(64);
    irq_alloc_done = false;
    ktimer_start(&timer, ktime_ns() + 4 * NSEC_PER_MSEC);
    for (int i = 0; i < 50 && !irq_alloc_done; i++) msleep(4);
    KEXPECT(irq_alloc_done && irq_alloc_ok);
    memset(irq_object, 0x33, 200);
    kfree(irq_object);
}

/* --- vmalloc, ioremap, DMA --------------------------------------------------------- */
KTEST(vmalloc_guard_pages)
{
    u64 before = free_pages();
    struct mm_stats st;
    size_t size = 5 * PAGE_SIZE + 100;
    u8 *p = vmalloc(size);
    KEXPECT(p != NULL);
    KEXPECT((vaddr_t)p >= VMALLOC_START && (vaddr_t)p + size <= VMALLOC_END);
    KEXPECT(IS_ALIGNED((vaddr_t)p, PAGE_SIZE) && !is_direct_mapped(p));
    fill(p, size, 3);
    KEXPECT(check(p, size, 3));
    KEXPECT(kernel_address_mapped((vaddr_t)p, 6 * PAGE_SIZE));
    KEXPECT(!kernel_address_mapped((vaddr_t)p - 1, 1));         /* guard below */
    KEXPECT(!kernel_address_mapped((vaddr_t)p + 6 * PAGE_SIZE, 1));     /* and above */
    mm_get_stats(&st);
    KEXPECT(st.vmalloc_bytes >= 6 * PAGE_SIZE);
    KEXPECT(before - free_pages() >= 6);

    u8 *z = vzalloc(2 * PAGE_SIZE);
    KEXPECT(z != NULL && z != p);
    for (size_t i = 0; i < 2 * PAGE_SIZE; i++) KEXPECT(z[i] == 0);
    KEXPECT(z + 2 * PAGE_SIZE <= p - PAGE_SIZE || z >= p + 7 * PAGE_SIZE);
    vfree(z);
    vfree(p);
    KEXPECT(!kernel_address_mapped((vaddr_t)p, 1));
    vfree(NULL);
    /* Page tables for the range may remain; the pages themselves return. */
    KEXPECT(before - free_pages() <= 2);
}

KTEST(vmalloc_many_areas)
{
    enum { N = 40 };
    u8 *areas[N];
    u64 before = free_pages();
    for (unsigned i = 0; i < N; i++) {
        size_t size = (1 + i % 5) * PAGE_SIZE;
        areas[i] = vmalloc(size);
        KEXPECT(areas[i] != NULL);
        fill(areas[i], size, i);
    }
    for (unsigned i = 0; i < N; i += 2) vfree(areas[i]);        /* punch holes */
    for (unsigned i = 0; i < N; i += 2) {
        size_t size = (1 + i % 3) * PAGE_SIZE;
        areas[i] = vzalloc(size);                               /* refill them */
        KEXPECT(areas[i] != NULL);
    }
    for (unsigned i = 1; i < N; i += 2) KEXPECT(check(areas[i], (1 + i % 5) * PAGE_SIZE, i));
    for (unsigned i = 0; i < N; i++) vfree(areas[i]);
    KEXPECT(before - free_pages() <= 2);
}

KTEST(ioremap_maps_given_frames)
{
    struct page *page = page_alloc(1, GFP_ZERO);
    KEXPECT(page != NULL);
    paddr_t pa = page_to_phys(page);
    u8 *direct = page_address(page);
    /* An unaligned register block that crosses into the second page. */
    u8 *io = ioremap(pa + 0xFF0, 0x40, IOMAP_UC);
    KEXPECT(io != NULL);
    KEXPECT(((vaddr_t)io & (PAGE_SIZE - 1)) == 0xFF0 && (vaddr_t)io >= VMALLOC_START);
    mmio_write32(io, 0xCAFEF00D);
    mmio_write8(io + 0x3F, 0x77);
    KEXPECT(direct[0xFF0] == 0x0D && direct[0xFF3] == 0xCA && direct[0x102F] == 0x77);
    direct[0xFF8] = 0x99;
    KEXPECT_EQ(mmio_read8(io + 8), 0x99);
    iounmap(io);
    KEXPECT(!kernel_address_mapped((vaddr_t)io, 1));

    static const unsigned modes[] = {IOMAP_WC, IOMAP_WB};
    for (unsigned i = 0; i < ARRAY_SIZE(modes); i++) {
        u32 *fb = ioremap(pa, 2 * PAGE_SIZE, modes[i]);
        KEXPECT(fb != NULL);
        pte_t *pte = pt_walk(&kernel_space, (vaddr_t)fb, false);
        KEXPECT(pte && (*pte & PTE_P) && (*pte & PTE_W) && (*pte & PTE_ADDR) == pa);
        /* Write combining is PAT entry 1; never executable. */
        if (modes[i] == IOMAP_WC && cpu_has(CPU_PAT))
            KEXPECT((*pte & (PTE_PWT | PTE_PCD)) == PTE_PWT);
        if (modes[i] == IOMAP_WB) KEXPECT(!(*pte & (PTE_PWT | PTE_PCD)));
        KEXPECT((*pte & PTE_NX) == pte_nx);
        fb[1] = 0x12345678 + i;
        KEXPECT_EQ(*(u32 *)(direct + 4), 0x12345678 + i);
        iounmap(fb);
    }
    KEXPECT(ioremap(pa, 0, IOMAP_UC) == NULL);
    KEXPECT(ioremap(pa, PAGE_SIZE, 99) == NULL);
    KEXPECT(ioremap(~(paddr_t)0 - 100, PAGE_SIZE, IOMAP_UC) == NULL);  /* wraps */
    iounmap(NULL);
    page_free(page, 1);
}

KTEST(dma_alloc_low_zeroed_contiguous)
{
    u64 before = free_pages();
    paddr_t pa = 0;
    u8 *p = dma_alloc(3 * PAGE_SIZE + 1, &pa);  /* rounds up to 4 pages */
    KEXPECT(p != NULL);
    KEXPECT(IS_ALIGNED(pa, PAGE_SIZE) && pa + 4 * PAGE_SIZE <= 1ull << 32);
    KEXPECT(virt_to_phys(p) == pa && virt_to_phys(p + 3 * PAGE_SIZE) == pa + 3 * PAGE_SIZE);
    for (size_t i = 0; i < 4 * PAGE_SIZE; i++) KEXPECT(p[i] == 0);
    memset(p, 0xAB, 4 * PAGE_SIZE);
    dma_free(p, 3 * PAGE_SIZE + 1);
    KEXPECT_EQ(free_pages(), before);
    KEXPECT(dma_alloc(0, &pa) == NULL);
    KEXPECT(dma_alloc((PAGE_SIZE << MAX_ORDER) + 1, &pa) == NULL);
    p = dma_alloc(64, NULL);                    /* the address is optional */
    KEXPECT(p != NULL);
    dma_free(p, 64);
    dma_free(NULL, 64);
    KEXPECT_EQ(free_pages(), before);
}

KTEST(mm_kernel_stack_is_guarded)
{
    struct thread *t = current;
    KEXPECT(t->kstack >= VMALLOC_START && t->kstack_size == KSTACK_SIZE);
    KEXPECT(kernel_address_mapped(t->kstack, t->kstack_size));
    KEXPECT(!kernel_address_mapped(t->kstack - 1, 1));
    KEXPECT(!kernel_address_mapped(t->kstack + t->kstack_size, 1));
    vaddr_t sp = (vaddr_t)__builtin_frame_address(0);
    KEXPECT(sp > t->kstack && sp < t->kstack + t->kstack_size);
    struct mm_stats st;
    mm_get_stats(&st);
    KEXPECT(st.stack_pages >= KSTACK_SIZE / PAGE_SIZE);
    KEXPECT(st.total_pages >= st.free_pages + st.reserved_pages);
}

KTEST(mm_kernel_image_is_write_protected)
{
    extern char __rodata_start[], __data_start[];
    pte_t *text = pt_walk(&kernel_space, (vaddr_t)__text_start, false);
    pte_t *rodata = pt_walk(&kernel_space, (vaddr_t)__rodata_start, false);
    pte_t *data = pt_walk(&kernel_space, (vaddr_t)__data_start, false);
    pte_t *heap = pt_walk(&kernel_space, (vaddr_t)phys_to_virt(64ul << 20), false);
    KEXPECT(text && rodata && data && heap);
    KEXPECT((*text & (PTE_P | PTE_W | PTE_U | PTE_PS)) == PTE_P && !(*text & PTE_NX));
    KEXPECT((*rodata & (PTE_P | PTE_W | PTE_U)) == PTE_P);
    KEXPECT((*data & (PTE_P | PTE_W | PTE_U)) == (PTE_P | PTE_W));
    KEXPECT((*heap & (PTE_P | PTE_W | PTE_U)) == (PTE_P | PTE_W));
    /* Only text is executable when the CPU can tell the difference. */
    KEXPECT((*rodata & PTE_NX) == pte_nx && (*data & PTE_NX) == pte_nx &&
            (*heap & PTE_NX) == pte_nx);
    /* NULL and the rest of the old identity mapping are gone. */
    KEXPECT(!kernel_address_mapped(0, 1));
    pte_t *null = pt_walk(&kernel_space, 0x1000, false);
    KEXPECT(!null || !(*null & PTE_P));
}

/* --- Shrinkers -------------------------------------------------------------------- */
static struct page *cache[96];
static unsigned cached, shrink_calls;
static size_t test_shrinker(size_t want)
{
    size_t freed = 0;
    shrink_calls++;
    while (cached && freed < want) {
        page_free(cache[--cached], 0);
        freed++;
    }
    return freed;
}

KTEST(mm_shrinkers_give_memory_back)
{
    mm_register_shrinker(test_shrinker);
    mm_register_shrinker(test_shrinker);        /* registering twice: once */
    for (cached = 0; cached < ARRAY_SIZE(cache); cached++) {
        cache[cached] = page_alloc(0, 0);
        if (!cache[cached]) break;
    }
    KEXPECT_EQ(cached, ARRAY_SIZE(cache));
    u64 before = free_pages();
    shrink_calls = 0;
    KEXPECT_EQ(mm_reclaim(10), 10);
    KEXPECT_EQ(shrink_calls, 1);
    KEXPECT_EQ(free_pages(), before + 10);
    KEXPECT_EQ(mm_reclaim(0), 0);
    KEXPECT_EQ(cached, 86);

    /* Memory runs low: the reclaim thread asks the caches by itself, without
     * the allocating thread ever blocking. */
    struct chain {
        struct chain *next;
        struct page *page;
    } *taken = NULL;
    struct mm_stats st;
    mm_get_stats(&st);
    /* Just below the low-water mark (1/32 of the managed memory): enough
     * for the rest of the kernel to carry on meanwhile. */
    u64 low = MAX((st.total_pages - st.reserved_pages) / 32, (u64)64);
    u64 keep = low - 16;
    while (free_pages() > keep) {
        struct page *page = page_alloc(0, 0);
        if (!page) break;
        struct chain *link = page_address(page);
        link->page = page;
        link->next = taken;
        taken = link;
    }
    unsigned held = cached;
    for (int i = 0; i < 50 && cached == held; i++) msleep(4);
    KEXPECT(cached < held);
    while (taken) {
        struct chain *next = taken->next;
        page_free(taken->page, 0);
        taken = next;
    }
    KEXPECT_EQ(mm_reclaim(1000), cached ? cached : 0);
    KEXPECT_EQ(cached, 0);
    KEXPECT(mm_reclaim(5) == 0);                /* nothing left to give */
}
