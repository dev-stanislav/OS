/* Host replacement for <arch/io.h>: only the memory barriers exist. */
#pragma once
#include <kernel/types.h>
#define barrier() __asm__ volatile("" : : : "memory")
#define mb() __sync_synchronize()
#define wmb() barrier()
#define rmb() barrier()
