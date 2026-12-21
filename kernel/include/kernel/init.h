/* Ordered initialisation without a central list: a file registers itself with
 * INITCALL(level, function) and kmain() runs every level in order.  An
 * initcall returns 0 or a negative errno (logged, never fatal). */
#pragma once

#include <kernel/types.h>

enum init_level {
    INIT_CORE = 0,      /* after mm, scheduler and timers are up */
    INIT_BUS = 1,       /* PCI, ACPI */
    INIT_FS = 2,        /* filesystem types, devfs */
    INIT_DRIVER = 3,    /* PCI drivers are matched as they register */
    INIT_NET = 4,
    INIT_LATE = 5
};

struct initcall {
    int (*fn)(void);
    const char *name;
};

#define INITCALL(level, func) __INITCALL(level, func)
#define __INITCALL(level, func)                                                \
    static const struct initcall __initcall_##func                             \
        __used __section(".initcall." #level) __aligned(sizeof(void *)) = {    \
            func, #func}
/* Use the numeric level so the linker script can sort the sections. */
#define INITCALL_CORE(fn) INITCALL(0, fn)
#define INITCALL_BUS(fn) INITCALL(1, fn)
#define INITCALL_FS(fn) INITCALL(2, fn)
#define INITCALL_DRIVER(fn) INITCALL(3, fn)
#define INITCALL_NET(fn) INITCALL(4, fn)
#define INITCALL_LATE(fn) INITCALL(5, fn)

/* Kernel command line ("root=/dev/hda1 loglevel=4 safe"). */
const char *cmdline_get(void);
bool cmdline_has(const char *flag);
/* Copies the value of key=value; returns false when absent. */
bool cmdline_value(const char *key, char *buf, size_t size);

/* Multiboot modules (init ramdisk and friends), direct-mapped. */
struct boot_module {
    const char *name;           /* module command line */
    const void *data;
    size_t size;
    paddr_t phys;
};
extern struct boot_module boot_modules[8];
extern unsigned boot_module_count;

/* Framebuffer provided by the boot loader (GRUB/UEFI), if any. */
struct boot_framebuffer {
    paddr_t phys;
    u32 width, height, pitch, bpp;
    u8 red_shift, green_shift, blue_shift;
    bool valid;
};
extern struct boot_framebuffer boot_fb;
extern char boot_loader_name[32];
/* Physical address of the ACPI RSDP when the boot loader passed one (a copy
 * inside the kernel image for Multiboot 2), else 0: scan the BIOS area. */
extern paddr_t boot_rsdp;
/* Reported to the boot splash: 0..100. */
void boot_progress(unsigned percent, const char *what);
