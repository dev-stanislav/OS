/* Boot loader information: Multiboot 1, Multiboot 2 and PVH.  Everything
 * needed later is copied out, so the loader's structures need not be
 * preserved. */
#define LOG_CHANNEL "boot"
#include <arch/x86.h>
#include <kernel/init.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>

#define MB1_LOADER_MAGIC 0x2BADB002u
#define MB2_LOADER_MAGIC 0x36D76289u
#define PVH_LOADER_MAGIC 0x336EC578u
#define MAX_REGIONS 128

struct boot_mem_region boot_mem[MAX_REGIONS];
unsigned boot_mem_count;
struct boot_module boot_modules[8];
unsigned boot_module_count;
struct boot_framebuffer boot_fb;
char boot_loader_name[32];
char boot_cmdline[1024];
paddr_t boot_rsdp;

static char module_names[ARRAY_SIZE(boot_modules)][64];
static u8 rsdp_copy[64];

/* Loader data sits in low memory, which boot.asm mapped: the first 768 MiB
 * on i686, 4 GiB on x86_64.  Anything else cannot be trusted or reached. */
#ifdef __x86_64__
#define BOOT_MAPPED 0x100000000ull
#else
#define BOOT_MAPPED ((paddr_t)DIRECT_MAP_SIZE)
#endif
static const void *boot_ptr(paddr_t pa, size_t size)
{
    if (!pa || pa >= BOOT_MAPPED || size > BOOT_MAPPED - pa) return NULL;
    return phys_to_virt(pa);
}
/* A NUL-terminated loader string, copied with a length limit. */
static void boot_string(char *dst, size_t size, paddr_t pa)
{
    const char *src = boot_ptr(pa, 1);
    size_t n = 0;
    while (src && n + 1 < size && pa + n < BOOT_MAPPED && src[n]) {
        dst[n] = src[n];
        n++;
    }
    dst[n] = 0;
}

static void add_region(u64 start, u64 size, u32 type)
{
    if (!size || boot_mem_count == MAX_REGIONS) return;
    u64 end = start + size < start ? UINT64_MAX : start + size;
    boot_mem[boot_mem_count++] = (struct boot_mem_region){start, end, type};
}

static void add_module(u64 start, u64 end, paddr_t name)
{
    if (boot_module_count == ARRAY_SIZE(boot_modules)) return;
    if (end <= start || !boot_ptr(start, (size_t)(end - start))) {
        kwarn("ignoring module at %#llx-%#llx (not reachable)", (unsigned long long)start,
              (unsigned long long)end);
        return;
    }
    struct boot_module *m = &boot_modules[boot_module_count];
    boot_string(module_names[boot_module_count], sizeof(module_names[0]), name);
    m->name = module_names[boot_module_count++];
    m->phys = start;
    m->size = (size_t)(end - start);
    m->data = phys_to_virt(start);
}

static void set_framebuffer(u64 addr, u32 pitch, u32 width, u32 height, u8 bpp, u8 type,
                            const u8 *colors)
{
    /* Type 1 is direct RGB; anything else (text, palette) is not a canvas. */
    if (type != 1 || !addr || !width || !height || (bpp != 32 && bpp != 24 && bpp != 16)) return;
    if (pitch < width * (bpp / 8u)) return;
    boot_fb = (struct boot_framebuffer){
        .phys = addr, .width = width, .height = height, .pitch = pitch, .bpp = bpp,
        .red_shift = colors[0], .green_shift = colors[2], .blue_shift = colors[4],
        .valid = true};
}

static u32 get32(const void *p) { u32 v; memcpy(&v, p, 4); return v; }
static u64 get64(const void *p) { u64 v; memcpy(&v, p, 8); return v; }

static void parse_multiboot1(paddr_t info)
{
    const u8 *mbi = boot_ptr(info, 116);
    if (!mbi) return;
    u32 flags = get32(mbi);
    if (flags & BIT(2)) boot_string(boot_cmdline, sizeof(boot_cmdline), get32(mbi + 16));
    if (flags & BIT(9)) boot_string(boot_loader_name, sizeof(boot_loader_name), get32(mbi + 64));
    if (flags & BIT(3)) {
        u32 count = get32(mbi + 20);
        const u8 *mods = boot_ptr(get32(mbi + 24), (size_t)count * 16);
        for (u32 i = 0; mods && i < count; i++)
            add_module(get32(mods + i * 16), get32(mods + i * 16 + 4), get32(mods + i * 16 + 8));
    }
    if (flags & BIT(6)) {
        u32 length = get32(mbi + 44);
        const u8 *map = boot_ptr(get32(mbi + 48), length);
        for (u32 off = 0; map && off + 24 <= length;) {
            u32 size = get32(map + off);
            add_region(get64(map + off + 4), get64(map + off + 12), get32(map + off + 20));
            if (size < 20) break;
            off += size + 4;
        }
    } else if (flags & BIT(0)) {
        add_region(0, (u64)get32(mbi + 4) * 1024, BOOT_MEM_USABLE);
        add_region(0x100000, (u64)get32(mbi + 8) * 1024, BOOT_MEM_USABLE);
    }
    if (flags & BIT(12))
        set_framebuffer(get64(mbi + 88), get32(mbi + 96), get32(mbi + 100), get32(mbi + 104),
                        mbi[108], mbi[109], mbi + 110);
}

static void parse_multiboot2(paddr_t info)
{
    const u8 *base = boot_ptr(info, 8);
    if (!base) return;
    u32 total = get32(base);
    if (total < 16 || !(base = boot_ptr(info, total))) return;
    for (u32 off = 8; off + 8 <= total;) {
        const u8 *tag = base + off;
        u32 type = get32(tag), size = get32(tag + 4);
        if (type == 0 || size < 8 || size > total - off) break;
        switch (type) {
        case 1:
            memset(boot_cmdline, 0, sizeof(boot_cmdline));
            memcpy(boot_cmdline, tag + 8, MIN(size - 8, (u32)sizeof(boot_cmdline) - 1));
            break;
        case 2:
            memset(boot_loader_name, 0, sizeof(boot_loader_name));
            memcpy(boot_loader_name, tag + 8, MIN(size - 8, (u32)sizeof(boot_loader_name) - 1));
            break;
        case 3:
            if (size >= 17) add_module(get32(tag + 8), get32(tag + 12), info + off + 16);
            break;
        case 6: {
            u32 entry = size >= 16 ? get32(tag + 8) : 0;
            for (u32 e = 16; entry >= 24 && e + entry <= size; e += entry)
                add_region(get64(tag + e), get64(tag + e + 8), get32(tag + e + 16));
            break;
        }
        case 8:
            if (size >= 38)
                set_framebuffer(get64(tag + 8), get32(tag + 16), get32(tag + 20),
                                get32(tag + 24), tag[28], tag[29], tag + 32);
            break;
        case 14:
        case 15:
            /* The tag holds a copy of the RSDP; version 2 wins over 1. */
            if (size - 8 >= 20 && size - 8 <= sizeof(rsdp_copy) && (type == 15 || !boot_rsdp)) {
                memcpy(rsdp_copy, tag + 8, size - 8);
                boot_rsdp = virt_to_phys(rsdp_copy);
            }
            break;
        }
        off += ALIGN_UP(size, 8u);
    }
}

static void parse_pvh(paddr_t info)
{
    const u8 *start = boot_ptr(info, 40);
    if (!start || get32(start) != PVH_LOADER_MAGIC) return;
    u32 version = get32(start + 4), modules = get32(start + 12);
    strlcpy(boot_loader_name, "PVH", sizeof(boot_loader_name));
    boot_string(boot_cmdline, sizeof(boot_cmdline), get64(start + 24));
    boot_rsdp = get64(start + 32);
    const u8 *mods = boot_ptr(get64(start + 16), (size_t)modules * 32);
    for (u32 i = 0; mods && i < modules; i++) {
        u64 pa = get64(mods + i * 32), size = get64(mods + i * 32 + 8);
        add_module(pa, pa + size, get64(mods + i * 32 + 16));
    }
    if (version >= 1 && (start = boot_ptr(info, 56))) {
        u32 entries = get32(start + 48);
        const u8 *map = boot_ptr(get64(start + 40), (size_t)entries * 24);
        for (u32 i = 0; map && i < entries; i++)
            add_region(get64(map + i * 24), get64(map + i * 24 + 8), get32(map + i * 24 + 16));
    }
}

void boot_info_parse(uintptr_t magic, uintptr_t info)
{
    const char *protocol = "unknown loader";
    if (magic == MB1_LOADER_MAGIC) {
        protocol = "Multiboot 1";
        parse_multiboot1(info);
    } else if (magic == MB2_LOADER_MAGIC) {
        protocol = "Multiboot 2";
        parse_multiboot2(info);
    } else if (magic == PVH_LOADER_MAGIC) {
        protocol = "PVH";
        parse_pvh(info);
    }
    if (!boot_loader_name[0]) strlcpy(boot_loader_name, "unknown", sizeof(boot_loader_name));
    kinfo("%s, loader \"%s\", %u memory regions, %u modules", protocol, boot_loader_name,
          boot_mem_count, boot_module_count);
    kinfo("command line: %s", boot_cmdline);
    if (boot_fb.valid)
        kinfo("framebuffer %ux%u, %u bpp at %#llx", boot_fb.width, boot_fb.height, boot_fb.bpp,
              (unsigned long long)boot_fb.phys);
    if (boot_rsdp) kinfo("ACPI RSDP at %#llx", (unsigned long long)boot_rsdp);
    if (!boot_mem_count) panic("the boot loader (magic %#lx) gave no memory map",
                               (unsigned long)magic);
}
