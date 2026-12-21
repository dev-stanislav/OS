/* Port and memory-mapped I/O (shared by i686 and x86_64). */
#pragma once

#include <kernel/types.h>

static inline void outb(u16 port, u8 v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port)); }
static inline void outw(u16 port, u16 v) { __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(port)); }
static inline void outl(u16 port, u32 v) { __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"(port)); }
static inline u8 inb(u16 port) { u8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline u16 inw(u16 port) { u16 v; __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline u32 inl(u16 port) { u32 v; __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }

/* String I/O: `count` units, much faster than loops under emulation. */
static inline void insw(u16 port, void *buf, size_t count)
{ __asm__ volatile("cld; rep insw" : "+D"(buf), "+c"(count) : "d"(port) : "memory"); }
static inline void outsw(u16 port, const void *buf, size_t count)
{ __asm__ volatile("cld; rep outsw" : "+S"(buf), "+c"(count) : "d"(port) : "memory"); }
static inline void insl(u16 port, void *buf, size_t count)
{ __asm__ volatile("cld; rep insl" : "+D"(buf), "+c"(count) : "d"(port) : "memory"); }
static inline void outsl(u16 port, const void *buf, size_t count)
{ __asm__ volatile("cld; rep outsl" : "+S"(buf), "+c"(count) : "d"(port) : "memory"); }

static inline void io_wait(void) { outb(0x80, 0); }

static inline u8 mmio_read8(const volatile void *p) { return *(const volatile u8 *)p; }
static inline u16 mmio_read16(const volatile void *p) { return *(const volatile u16 *)p; }
static inline u32 mmio_read32(const volatile void *p) { return *(const volatile u32 *)p; }
static inline void mmio_write8(volatile void *p, u8 v) { *(volatile u8 *)p = v; }
static inline void mmio_write16(volatile void *p, u16 v) { *(volatile u16 *)p = v; }
static inline void mmio_write32(volatile void *p, u32 v) { *(volatile u32 *)p = v; }

/* Compiler and CPU barriers for descriptor rings. */
#define barrier() __asm__ volatile("" : : : "memory")
#define mb() __sync_synchronize()
#define wmb() barrier()
#define rmb() barrier()
