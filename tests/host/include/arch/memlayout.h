#pragma once
#define ARCH_NAME "host"
#define PAGE_SHIFT 12
#define PAGE_SIZE 4096ul
#define PAGE_MASK (~(PAGE_SIZE - 1))
#define DIRECT_MAP_BASE 0ul
#define USER_START 0x1000ul
#define USER_END (~0ul - 0xffff)
#define USER_STACK_TOP USER_END
#define USER_MMAP_BASE 0x10000ul
#define KSTACK_SIZE (256 * 1024)
