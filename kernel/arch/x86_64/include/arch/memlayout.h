/* x86_64 virtual memory layout (4-level paging).
 *
 *   0000000000000000 - 00007FFFFFFEFFFF   user space (page 0 never mapped)
 *   FFFF800000000000 - ...                direct map of all physical memory
 *   FFFFC90000000000 - FFFFC97FFFFFFFFF   vmalloc / ioremap / kernel stacks
 *   FFFFFFFF80000000 - ...                kernel image (at +1 MiB), W^X */
#pragma once

#define ARCH_NAME "x86_64"
#define PAGE_SHIFT 12
#define PAGE_SIZE 4096ul
#define PAGE_MASK (~(PAGE_SIZE - 1))

#define DIRECT_MAP_BASE 0xFFFF800000000000ul
#define DIRECT_MAP_SIZE 0x0000400000000000ul
#define KERNEL_IMAGE_BASE 0xFFFFFFFF80000000ul
#define VMALLOC_START 0xFFFFC90000000000ul
#define VMALLOC_END 0xFFFFC98000000000ul

#define USER_START 0x0000000000001000ul
#define USER_END 0x00007FFFFFFF0000ul
#define USER_STACK_TOP 0x00007FFFFFFF0000ul
#define USER_MMAP_BASE 0x0000100000000000ul
#define KSTACK_SIZE (16 * 1024)
