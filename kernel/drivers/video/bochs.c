/* Bochs VBE extensions ("DISPI"): QEMU -vga std, bochs-display and QXL,
 * VirtualBox. */
#define LOG_CHANNEL "bochs"
#include <arch/io.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/pci.h>
#include <kernel/string.h>

#include "video.h"

#define PORT_INDEX 0x1ce
#define PORT_DATA 0x1cf
#define MMIO_VGA 0x400                  /* BAR 2: VGA ports 0x3c0.. */
#define MMIO_DISPI 0x500                /* BAR 2: DISPI registers */

enum { ID, XRES, YRES, BPP, ENABLE, BANK, VIRT_WIDTH, VIRT_HEIGHT, X_OFFSET, Y_OFFSET, VIDEO_MEMORY };
#define ENABLED 0x01
#define GET_CAPS 0x02
#define LINEAR 0x40
#define NO_CLEAR 0x80

#define MAP_MAX (32u << 20)             /* enough for two 2560x1440 screens */

struct bochs {
    struct fb_device fb;
    u8 *mmio;                           /* NULL: use I/O ports */
    bool vga_ports;
    u32 max_width, max_height;
};

static u16 dispi_read(struct bochs *b, u16 reg)
{
    if (b->mmio) return mmio_read16(b->mmio + MMIO_DISPI + reg * 2);
    outw(PORT_INDEX, reg);
    return inw(PORT_DATA);
}
static void dispi_write(struct bochs *b, u16 reg, u16 value)
{
    if (b->mmio) {
        mmio_write16(b->mmio + MMIO_DISPI + reg * 2, value);
        return;
    }
    outw(PORT_INDEX, reg);
    outw(PORT_DATA, value);
}

/* The VGA core shows nothing unless "palette address source" is set. */
static void vga_enable(struct bochs *b, bool on)
{
    if (b->mmio) {
        mmio_read8(b->mmio + MMIO_VGA + 0x1a);  /* 0x3da resets the flip-flop */
        mmio_write8(b->mmio + MMIO_VGA, on ? 0x20 : 0);
    } else if (b->vga_ports) {
        inb(0x3da);
        outb(0x3c0, on ? 0x20 : 0);
    }
}

static int bochs_set_mode(struct fb_device *fb, u32 width, u32 height)
{
    struct bochs *b = fb->priv;
    u64 bytes = (u64)width * height * 4;
    if (width > b->max_width || height > b->max_height || width % 8 || bytes > fb->info.map_size)
        return -EINVAL;
    u32 pages = fb->info.map_size / bytes >= 2 ? 2 : 1;
    dispi_write(b, ENABLE, 0);
    dispi_write(b, XRES, (u16)width);
    dispi_write(b, YRES, (u16)height);
    dispi_write(b, BPP, 32);
    dispi_write(b, VIRT_WIDTH, (u16)width);
    dispi_write(b, VIRT_HEIGHT, (u16)(height * pages));
    dispi_write(b, X_OFFSET, 0);
    dispi_write(b, Y_OFFSET, 0);
    dispi_write(b, ENABLE, ENABLED | LINEAR | NO_CLEAR);
    if (dispi_read(b, XRES) != width || dispi_read(b, YRES) != height) return -EIO;
    vga_enable(b, true);

    fb->info.width = width, fb->info.height = height;
    fb->info.pitch = width * 4;
    fb->info.virtual_height = height * pages;
    fb->info.flags = FB_FLAG_MODESET | (pages > 1 ? FB_FLAG_PAN : 0);
    return 0;
}
static int bochs_get_mode(struct fb_device *fb, u32 index, struct fb_mode *out)
{
    struct bochs *b = fb->priv;
    return fb_standard_mode(index, b->max_width, b->max_height, fb->info.map_size, out) ? 0 : -ENOENT;
}
static int bochs_pan(struct fb_device *fb, u32 y)
{
    dispi_write(fb->priv, Y_OFFSET, (u16)y);
    return 0;
}
static int bochs_blank(struct fb_device *fb, bool blank)
{
    vga_enable(fb->priv, !blank);
    return 0;
}
static const struct fb_ops bochs_ops = {
    .set_mode = bochs_set_mode, .get_mode = bochs_get_mode,
    .pan = bochs_pan, .blank = bochs_blank,
};

static int bochs_probe(struct pci_device *pdev, const struct pci_id *id)
{
    const struct pci_bar *vram = &pdev->bar[0];
    if (vram->io || vram->size < 1u << 20) return -ENODEV;
    struct bochs *b = kzalloc(sizeof(*b));
    if (!b) return -ENOMEM;
    int error = -ENODEV;
    pci_enable(pdev, PCI_CMD_MEMORY | PCI_CMD_IO);
    b->vga_ports = pdev->class_code == 3 && pdev->subclass == 0;
    if (pdev->vendor == 0x1234 && !pdev->bar[2].io && pdev->bar[2].size >= 0x1000)
        b->mmio = pci_iomap(pdev, 2, IOMAP_UC);
    if (!b->mmio && !b->vga_ports) goto fail;
    u16 version = dispi_read(b, ID);
    if ((version & 0xfff0) != 0xb0c0 || version < 0xb0c2) goto fail;

    /* Ask for the limits; older versions do not know this flag. */
    dispi_write(b, ENABLE, GET_CAPS);
    b->max_width = dispi_read(b, XRES), b->max_height = dispi_read(b, YRES);
    dispi_write(b, ENABLE, 0);
    if (b->max_width < 1024 || b->max_height < 768) b->max_width = 2560, b->max_height = 1600;
    u64 memory = version >= 0xb0c5 ? (u64)dispi_read(b, VIDEO_MEMORY) << 16 : 0;
    if (memory < 1u << 20 || memory > vram->size) memory = vram->size;
    size_t map_size = (size_t)MIN(memory, (u64)MAP_MAX);

    b->fb = (struct fb_device){
        .phys = vram->base, .ops = &bochs_ops, .priv = b, .priority = FB_PRIORITY_BOCHS,
        .info = {.bpp = 32, .red_shift = 16, .green_shift = 8, .map_size = map_size},
    };
    strlcpy(b->fb.info.driver, "bochs", sizeof(b->fb.info.driver));
    error = -ENOMEM;
    b->fb.virt = ioremap(vram->base, map_size, IOMAP_WC);
    if (!b->fb.virt) goto fail;

    u32 width, height;
    fb_preferred_mode(&width, &height);
    error = bochs_set_mode(&b->fb, width, height);
    if (error) {
        kwarn("%ux%u is not possible", width, height);
        if (bochs_set_mode(&b->fb, 1280, 800)) error = bochs_set_mode(&b->fb, 800, 600);
        else error = 0;
    }
    if (!error) error = fb_register(&b->fb);
    if (error) goto fail;
    pdev->priv = b;
    return 0;
fail:
    if (b->fb.virt) iounmap(b->fb.virt);
    if (b->mmio) iounmap(b->mmio);
    kfree(b);
    return error;
}
static const struct pci_id bochs_ids[] = {
    PCI_ID(0x1234, 0x1111), PCI_ID(0x1b36, 0x0100), PCI_ID(0x80ee, 0xbeef), PCI_ID_END,
};
static struct pci_driver bochs_driver = {.name = "bochs", .ids = bochs_ids, .probe = bochs_probe};
PCI_DRIVER(bochs_driver);
