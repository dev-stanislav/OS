/* Binary buddy allocator: free blocks of 2^order pages, split on demand and
 * merged with their neighbour ("buddy") when both are free. */
#include "buddy.h"

static unsigned zone_of(u64 pfn)
{
    return pfn < ZONE_ISA_PAGES ? ZONE_ISA : pfn < ZONE_DMA32_PAGES ? ZONE_DMA32 : ZONE_NORMAL;
}

void buddy_init(struct buddy *b, struct page *pages, u64 npages)
{
    b->pages = pages;
    b->npages = npages;
    b->free_pages = 0;
    for (unsigned z = 0; z < ZONE_COUNT; z++)
        for (unsigned o = 0; o <= MAX_ORDER; o++) list_init(&b->free[z][o]);
    for (u64 i = 0; i < npages; i++) {
        pages[i] = (struct page){.flags = PG_RESERVED};
        list_init(&pages[i].node);
    }
}

static void insert_free(struct buddy *b, u64 pfn, unsigned order)
{
    /* Zone limits are multiples of the largest block, so a block and its
     * buddy are always in the same zone. */
    list_t *lists = b->free[zone_of(pfn)];
    while (order < MAX_ORDER) {
        u64 other = pfn ^ (1ull << order);
        if (other + (1ull << order) > b->npages) break;
        struct page *buddy = &b->pages[other];
        if (!(buddy->flags & PG_FREE) || buddy->order != order) break;
        list_remove(&buddy->node);
        buddy->flags &= ~PG_FREE;
        pfn &= ~(1ull << order);
        order++;
    }
    struct page *head = &b->pages[pfn];
    head->flags = (head->flags & PG_RAM) | PG_FREE;
    head->order = (u8)order;
    head->refcount = 0;
    list_push_front(&lists[order], &head->node);
}

void buddy_add_range(struct buddy *b, u64 start, u64 end)
{
    if (end > b->npages) end = b->npages;
    while (start < end) {
        unsigned order = 0;
        while (order < MAX_ORDER && !(start & (1ull << order)) &&
               start + (2ull << order) <= end)
            order++;
        for (u64 i = start; i < start + (1ull << order); i++)
            b->pages[i].flags &= ~PG_RESERVED;
        insert_free(b, start, order);
        b->free_pages += 1ull << order;
        start += 1ull << order;
    }
}

struct page *buddy_alloc(struct buddy *b, unsigned order, unsigned max_zone)
{
    if (order > MAX_ORDER) return NULL;
    for (int zone = (int)max_zone; zone >= 0; zone--) {
        for (unsigned have = order; have <= MAX_ORDER; have++) {
            if (list_empty(&b->free[zone][have])) continue;
            struct page *page = list_entry(list_pop_front(&b->free[zone][have]),
                                           struct page, node);
            u64 pfn = (u64)(page - b->pages);
            page->flags &= ~PG_FREE;
            while (have > order) {              /* give the upper halves back */
                have--;
                struct page *half = &b->pages[pfn + (1ull << have)];
                half->flags = (half->flags & PG_RAM) | PG_FREE;
                half->order = (u8)have;
                list_push_front(&b->free[zone][have], &half->node);
            }
            page->order = (u8)order;
            b->free_pages -= 1ull << order;
            return page;
        }
    }
    return NULL;
}

int buddy_free(struct buddy *b, struct page *page, unsigned order)
{
    u64 pfn = (u64)(page - b->pages);
    if (page < b->pages || pfn >= b->npages || order > MAX_ORDER ||
        (pfn & ((1ull << order) - 1)) || pfn + (1ull << order) > b->npages)
        return -EINVAL;
    if ((page->flags & (PG_FREE | PG_RESERVED)) || page->order != order) return -EINVAL;
    /* Part of a larger free block?  Its head would sit at an aligned frame
     * below and cover this one. */
    for (unsigned o = order + 1; o <= MAX_ORDER; o++) {
        struct page *head = &b->pages[pfn & ~((1ull << o) - 1)];
        if (head != page && (head->flags & PG_FREE) && head->order >= o) return -EINVAL;
    }
    insert_free(b, pfn, order);
    b->free_pages += 1ull << order;
    return 0;
}
