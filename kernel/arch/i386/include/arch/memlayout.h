/* i686 virtual memory layout (PAE paging, higher-half kernel).
 *
 *   00000000 - 00000FFF   never mapped (NULL dereference trap)
 *   00001000 - BFFEFFFF   user space
 *   C0000000 - EFFFFFFF   direct map of physical 0 - 768 MiB (kernel image at
 *                         C0100000, mapped with W^X permissions)
 *   F0000000 - FEFFFFFF   vmalloc / ioremap / guarded kernel stacks
 *
 * RAM above 768 MiB is ignored on i686; use the x86_64 build for more. */
#pragma once

#define ARCH_NAME "i686"
#define PAGE_SHIFT 12
#define PAGE_SIZE 4096ul
#define PAGE_MASK (~(PAGE_SIZE - 1))

#define DIRECT_MAP_BASE 0xC0000000ul
#define DIRECT_MAP_SIZE 0x30000000ul
#define KERNEL_IMAGE_BASE 0xC0000000ul  /* image VA = PA + this */
#define VMALLOC_START 0xF0000000ul
#define VMALLOC_END 0xFF000000ul

#define USER_START 0x00001000ul
#define USER_END 0xBFFF0000ul           /* first address users cannot use */
#define USER_STACK_TOP 0xBFFF0000ul
#define USER_MMAP_BASE 0x40000000ul     /* default hint for mmap */
#define KSTACK_SIZE (16 * 1024)
