#pragma once

#include <kernel/types.h>

/* i686 uses PAE, so page table entries are 64-bit with an NX bit on both
 * architectures and the walker is shared (3 versus 4 levels). */
struct arch_vmspace {
    paddr_t root;               /* CR3: PDPT (i686) or PML4 (x86_64) */
    u64 *root_va;
};
