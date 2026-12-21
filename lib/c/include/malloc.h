#ifndef _MALLOC_H
#define _MALLOC_H

#include <stdlib.h>

struct mallinfo2 {
    size_t arena;               /* bytes obtained from the kernel in heaps */
    size_t ordblks;             /* free chunks */
    size_t hblks, hblkhd;       /* separately mapped blocks and their bytes */
    size_t uordblks, fordblks;  /* bytes in use and free inside the heaps */
};

__BEGIN_DECLS
void *memalign(size_t align, size_t size) __malloclike;
void *valloc(size_t size) __malloclike;
size_t malloc_usable_size(void *p);
int malloc_trim(size_t pad);
struct mallinfo2 mallinfo2(void);
__END_DECLS

#endif
