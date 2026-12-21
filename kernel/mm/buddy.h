/* The buddy algorithm on its own, without locks or hardware, so that the
 * host tests can run it on a made-up page array. */
#pragma once

#include <kernel/mm.h>

#define PG_RAM 0x8000           /* internal: the frame exists (usable RAM) */
#define PG_LARGE 0x4000         /* internal: head of a multi-page kmalloc */
#define PG_HEAD 0x2000          /* internal: first page of an allocated block */

enum { ZONE_ISA, ZONE_DMA32, ZONE_NORMAL, ZONE_COUNT };
#define ZONE_ISA_PAGES 0x1000ull        /* 16 MiB */
#define ZONE_DMA32_PAGES 0x100000ull    /* 4 GiB */

struct buddy {
    struct page *pages;         /* one per frame, index = frame number */
    u64 npages;
    list_t free[ZONE_COUNT][MAX_ORDER + 1];
    u64 free_pages;
};

/* Every frame starts reserved. */
void buddy_init(struct buddy *b, struct page *pages, u64 npages);
/* Hand the frames [start, end) to the allocator. */
void buddy_add_range(struct buddy *b, u64 start, u64 end);
/* Highest zone first, so that low memory stays available for devices. */
struct page *buddy_alloc(struct buddy *b, unsigned order, unsigned max_zone);
/* 0, or -EINVAL when the block is not an allocated block of this order. */
int buddy_free(struct buddy *b, struct page *page, unsigned order);
