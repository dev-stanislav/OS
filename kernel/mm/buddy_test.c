/* The buddy algorithm on a made-up page array; runs in the kernel and
 * natively under the sanitizers (tests/host/mm). */
#include "buddy.h"
#include <kernel/ktest.h>
#include <kernel/string.h>

#define NPAGES (ZONE_ISA_PAGES + 3072)  /* crosses the 16 MiB zone limit */

static struct buddy *make(u64 start, u64 end)
{
    struct buddy *b = kmalloc(sizeof(*b));
    struct page *pages = kmalloc(NPAGES * sizeof(struct page));
    if (!b || !pages) {
        kfree(b);
        kfree(pages);
        return NULL;
    }
    buddy_init(b, pages, NPAGES);
    buddy_add_range(b, start, end);
    return b;
}
static void destroy(struct buddy *b)
{
    kfree(b->pages);
    kfree(b);
}
static u64 pfn_of(struct buddy *b, struct page *p) { return (u64)(p - b->pages); }
static unsigned count_largest(struct buddy *b)
{
    struct page *blocks[16];
    unsigned n = 0;
    while (n < ARRAY_SIZE(blocks) && (blocks[n] = buddy_alloc(b, MAX_ORDER, ZONE_NORMAL))) n++;
    for (unsigned i = 0; i < n; i++) buddy_free(b, blocks[i], MAX_ORDER);
    return n;
}

KTEST(buddy_orders_alignment_and_merging)
{
    struct buddy *b = make(16, NPAGES - 40);
    KEXPECT(b != NULL);
    u64 total = NPAGES - 56;
    KEXPECT_EQ(b->free_pages, total);
    unsigned largest = count_largest(b);
    KEXPECT_EQ(largest, 5);                     /* five whole 4 MiB blocks: 1024..6143 */

    struct page *got[MAX_ORDER + 1];
    for (unsigned order = 0; order <= MAX_ORDER; order++) {
        got[order] = buddy_alloc(b, order, ZONE_NORMAL);
        KEXPECT(got[order] != NULL);
        u64 pfn = pfn_of(b, got[order]);
        KEXPECT(IS_ALIGNED(pfn, 1ull << order));
        KEXPECT(pfn >= 16 && pfn + (1ull << order) <= NPAGES - 40);
        KEXPECT_EQ(got[order]->order, order);
        KEXPECT(!(got[order]->flags & (PG_FREE | PG_RESERVED)));
        for (unsigned other = 0; other < order; other++) {     /* no overlap */
            u64 o = pfn_of(b, got[other]);
            KEXPECT(o + (1ull << other) <= pfn || pfn + (1ull << order) <= o);
        }
    }
    KEXPECT_EQ(b->free_pages, total - 2047);
    KEXPECT(buddy_alloc(b, MAX_ORDER + 1, ZONE_NORMAL) == NULL);
    for (unsigned order = 0; order <= MAX_ORDER; order += 2) KEXPECT_EQ(buddy_free(b, got[order], order), 0);
    for (unsigned order = 1; order <= MAX_ORDER; order += 2) KEXPECT_EQ(buddy_free(b, got[order], order), 0);
    KEXPECT_EQ(b->free_pages, total);
    KEXPECT_EQ(count_largest(b), largest);      /* everything merged back */
    destroy(b);
}

KTEST(buddy_zones_and_fallback)
{
    struct buddy *b = make(256, NPAGES);
    KEXPECT(b != NULL);
    /* Device requests are confined to their zone. */
    struct page *isa = buddy_alloc(b, 2, ZONE_ISA);
    KEXPECT(isa && pfn_of(b, isa) + 4 <= ZONE_ISA_PAGES);
    /* Ordinary requests take the highest zone and spare low memory... */
    struct page *high = buddy_alloc(b, 2, ZONE_NORMAL);
    KEXPECT(high && pfn_of(b, high) >= ZONE_ISA_PAGES);
    /* ...until the high zone is used up. */
    unsigned n = 0;
    struct page *page, *last = NULL;
    while ((page = buddy_alloc(b, 0, ZONE_NORMAL)) && pfn_of(b, page) >= ZONE_ISA_PAGES) n++;
    KEXPECT_EQ(n, 3072 - 4);
    KEXPECT(page && pfn_of(b, page) < ZONE_ISA_PAGES);
    last = page;
    u64 isa_left = b->free_pages;
    KEXPECT_EQ(isa_left, ZONE_ISA_PAGES - 256 - 4 - 1);
    while (buddy_alloc(b, 0, ZONE_ISA)) {}
    KEXPECT_EQ(b->free_pages, 0);
    KEXPECT(buddy_alloc(b, 0, ZONE_NORMAL) == NULL);
    KEXPECT_EQ(buddy_free(b, last, 0), 0);
    KEXPECT(buddy_alloc(b, 0, ZONE_DMA32) == last);
    destroy(b);
}

KTEST(buddy_reserved_holes_stay_reserved)
{
    struct buddy *b = make(100, 200);
    KEXPECT(b != NULL);
    buddy_add_range(b, 300, 427);
    buddy_add_range(b, 5000, NPAGES + 500);     /* clipped to the array */
    KEXPECT_EQ(b->free_pages, 100 + 127 + (NPAGES - 5000));
    bool bad = false;
    u64 count = 0;
    struct page *page;
    while ((page = buddy_alloc(b, 0, ZONE_NORMAL))) {
        u64 pfn = pfn_of(b, page);
        bad |= !((pfn >= 100 && pfn < 200) || (pfn >= 300 && pfn < 427) || pfn >= 5000);
        count++;
    }
    KEXPECT(!bad);
    KEXPECT_EQ(count, 100 + 127 + (NPAGES - 5000));
    /* Blocks next to a hole never merge into it. */
    for (u64 pfn = 100; pfn < 200; pfn++) KEXPECT_EQ(buddy_free(b, &b->pages[pfn], 0), 0);
    KEXPECT(buddy_alloc(b, 7, ZONE_NORMAL) == NULL);            /* 128 pages: no */
    struct page *block = buddy_alloc(b, 6, ZONE_NORMAL);         /* 128..191 */
    KEXPECT(block && pfn_of(b, block) == 128);
    KEXPECT(b->pages[250].flags & PG_RESERVED);
    KEXPECT_EQ(buddy_free(b, &b->pages[250], 0), -EINVAL);
    destroy(b);
}

KTEST(buddy_rejects_bad_frees)
{
    struct buddy *b = make(0, 4096);
    KEXPECT(b != NULL);
    struct page *page = buddy_alloc(b, 3, ZONE_NORMAL);
    KEXPECT(page != NULL);
    u64 before = b->free_pages;
    KEXPECT_EQ(buddy_free(b, page, 2), -EINVAL);                /* wrong order */
    KEXPECT_EQ(buddy_free(b, page + 1, 0), -EINVAL);            /* inside the block */
    KEXPECT_EQ(buddy_free(b, page, MAX_ORDER + 1), -EINVAL);
    KEXPECT_EQ(buddy_free(b, b->pages + NPAGES, 0), -EINVAL);   /* outside the array */
    KEXPECT_EQ(buddy_free(b, b->pages - 1, 0), -EINVAL);
    KEXPECT_EQ(buddy_free(b, &b->pages[5000], 0), -EINVAL);     /* reserved */
    KEXPECT_EQ(b->free_pages, before);
    KEXPECT_EQ(buddy_free(b, page, 3), 0);
    KEXPECT_EQ(buddy_free(b, page, 3), -EINVAL);                /* double free */
    /* A page in the middle of a free block is not allocated either. */
    KEXPECT_EQ(buddy_free(b, &b->pages[777], 0), -EINVAL);
    KEXPECT_EQ(b->free_pages, 4096);
    destroy(b);
}

KTEST(buddy_random_workload)
{
    enum { SLOTS = 200 };
    struct buddy *b = make(64, NPAGES);
    u8 *owner = kzalloc(NPAGES);
    struct { struct page *page; u8 order; } slots[SLOTS] = {{0}};
    KEXPECT(b && owner);
    u64 total = b->free_pages;
    unsigned largest = count_largest(b);
    u32 seed = 12345;
    bool overlap = false;
    for (unsigned step = 0; step < 20000; step++) {
        seed = seed * 1664525 + 1013904223;
        unsigned i = (seed >> 8) % SLOTS;
        if (slots[i].page) {
            u64 pfn = pfn_of(b, slots[i].page);
            memset(owner + pfn, 0, 1u << slots[i].order);
            if (buddy_free(b, slots[i].page, slots[i].order)) overlap = true;
            slots[i].page = NULL;
            continue;
        }
        unsigned order = (seed >> 20) % 7;
        struct page *page = buddy_alloc(b, order, (seed >> 28) % 3);
        if (!page) continue;
        u64 pfn = pfn_of(b, page);
        for (u64 p = pfn; p < pfn + (1ull << order); p++) {
            if (owner[p] || p < 64) overlap = true;             /* handed out twice */
            owner[p] = 1;
        }
        slots[i].page = page;
        slots[i].order = (u8)order;
    }
    KEXPECT(!overlap);
    u64 held = 0;
    for (unsigned i = 0; i < SLOTS; i++)
        if (slots[i].page) held += 1ull << slots[i].order;
    KEXPECT_EQ(b->free_pages, total - held);
    for (unsigned i = 0; i < SLOTS; i++)
        if (slots[i].page) KEXPECT_EQ(buddy_free(b, slots[i].page, slots[i].order), 0);
    KEXPECT_EQ(b->free_pages, total);
    KEXPECT_EQ(count_largest(b), largest);
    kfree(owner);
    destroy(b);
}
