/* PCI: configuration mechanism #1, bus enumeration, driver matching. */
#define LOG_CHANNEL "pci"
#include <kernel/pci.h>

#include <arch/io.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/string.h>
#include <kernel/sync.h>
#include <kernel/sysinfo.h>

#include "pci_names.h"

#define CONFIG_ADDRESS 0xcf8
#define CONFIG_DATA 0xcfc

#define REG_COMMAND 0x04
#define REG_STATUS 0x06
#define REG_REVISION 0x08
#define REG_HEADER_TYPE 0x0e
#define REG_BAR0 0x10
#define REG_SECONDARY_BUS 0x19
#define REG_SUBSYSTEM 0x2c
#define REG_CAPABILITIES 0x34
#define REG_INTERRUPT_LINE 0x3c
#define REG_INTERRUPT_PIN 0x3d

#define STATUS_CAPABILITIES 0x10
#define CMD_INTX_DISABLE 0x400
#define CAP_POWER 0x01

static list_t devices = LIST_INIT(devices);
static struct pci_driver *drivers;
static u32 scanned[256 / 32];           /* buses already visited */
/* The address/data pair must not be torn apart by an interrupt handler. */
static struct spinlock config_lock = SPINLOCK_INIT;

static u32 config_address(const struct pci_device *d, u8 off)
{
    return 0x80000000u | (u32)d->bus << 16 | (u32)d->dev << 11 | (u32)d->fn << 8 | (off & 0xfc);
}
u32 pci_read32(const struct pci_device *d, u8 off)
{
    irqflags_t flags = spin_lock(&config_lock);
    outl(CONFIG_ADDRESS, config_address(d, off));
    u32 v = inl(CONFIG_DATA);
    spin_unlock(&config_lock, flags);
    return v;
}
u16 pci_read16(const struct pci_device *d, u8 off)
{
    return (u16)(pci_read32(d, off) >> (off & 2) * 8);
}
u8 pci_read8(const struct pci_device *d, u8 off)
{
    return (u8)(pci_read32(d, off) >> (off & 3) * 8);
}
void pci_write32(const struct pci_device *d, u8 off, u32 v)
{
    irqflags_t flags = spin_lock(&config_lock);
    outl(CONFIG_ADDRESS, config_address(d, off));
    outl(CONFIG_DATA, v);
    spin_unlock(&config_lock, flags);
}
/* Narrow writes use narrow port accesses: a read-modify-write of the whole
 * dword would clear write-one-to-clear bits in neighbouring registers. */
void pci_write16(const struct pci_device *d, u8 off, u16 v)
{
    irqflags_t flags = spin_lock(&config_lock);
    outl(CONFIG_ADDRESS, config_address(d, off));
    outw(CONFIG_DATA + (off & 2), v);
    spin_unlock(&config_lock, flags);
}
void pci_write8(const struct pci_device *d, u8 off, u8 v)
{
    irqflags_t flags = spin_lock(&config_lock);
    outl(CONFIG_ADDRESS, config_address(d, off));
    outb(CONFIG_DATA + (off & 3), v);
    spin_unlock(&config_lock, flags);
}

u8 pci_find_capability(const struct pci_device *d, u8 id)
{
    if (!(pci_read16(d, REG_STATUS) & STATUS_CAPABILITIES)) return 0;
    u8 off = pci_read8(d, REG_CAPABILITIES) & 0xfc;
    /* At most 48 capabilities fit: a longer chain is a loop. */
    for (int i = 0; i < 48 && off >= 0x40; i++) {
        u16 header = pci_read16(d, off);
        if ((header & 0xff) == 0xff) break;
        if ((header & 0xff) == id) return off;
        off = (header >> 8) & 0xfc;
    }
    return 0;
}

void pci_enable(struct pci_device *d, u16 command_bits)
{
    u8 pm = pci_find_capability(d, CAP_POWER);
    if (pm) {
        u16 control = pci_read16(d, pm + 4);
        if (control & 3) {                      /* leave D1-D3 */
            pci_write16(d, pm + 4, control & ~3u);
            for (int i = 0; i < 10000; i++) io_wait();
        }
    }
    u16 command = pci_read16(d, REG_COMMAND);
    pci_write16(d, REG_COMMAND, (command | command_bits) & ~CMD_INTX_DISABLE);
}

void *pci_iomap(struct pci_device *d, int bar, unsigned cache)
{
    if (bar < 0 || bar >= 6) return NULL;
    const struct pci_bar *b = &d->bar[bar];
    if (b->io || !b->base || !b->size || b->size > SIZE_MAX / 2) return NULL;
    return ioremap(b->base, (size_t)b->size, cache);
}

struct pci_device *pci_next(struct pci_device *prev)
{
    struct list_node *node = prev ? prev->node.next : devices.next;
    return node == &devices ? NULL : list_entry(node, struct pci_device, node);
}
struct pci_device *pci_find(u16 vendor, u16 device)
{
    struct pci_device *d;
    list_for_each(d, &devices, node)
        if (d->vendor == vendor && (device == PCI_ANY_ID || d->device == device)) return d;
    return NULL;
}

/* --- Driver matching --------------------------------------------------------- */
static const struct pci_id *match(const struct pci_driver *driver, const struct pci_device *d)
{
    for (const struct pci_id *id = driver->ids; id->vendor || id->device; id++)
        if ((id->vendor == PCI_ANY_ID || id->vendor == d->vendor) &&
            (id->device == PCI_ANY_ID || id->device == d->device) &&
            (id->class_code == PCI_ANY_CLASS || id->class_code == d->class_code) &&
            (id->subclass == PCI_ANY_CLASS || id->subclass == d->subclass) &&
            (id->prog_if == PCI_ANY_CLASS || id->prog_if == d->prog_if))
            return id;
    return NULL;
}
static void try_bind(struct pci_driver *driver, struct pci_device *d)
{
    const struct pci_id *id = d->driver ? NULL : match(driver, d);
    if (!id) return;
    int error = driver->probe(d, id);
    if (error == 0) {
        d->driver = driver->name;
        kdebug("%02x:%02x.%u: bound to %s", d->bus, d->dev, d->fn, driver->name);
    } else {
        d->priv = NULL;
        if (error != -ENODEV)
            kwarn("%02x:%02x.%u: %s failed: error %d", d->bus, d->dev, d->fn, driver->name, -error);
    }
}
int pci_register_driver(struct pci_driver *driver)
{
    if (!driver->ids || !driver->probe) return -EINVAL;
    driver->next = drivers;
    drivers = driver;
    struct pci_device *d;
    list_for_each(d, &devices, node) try_bind(driver, d);
    return 0;
}

/* --- Enumeration --------------------------------------------------------------- */
static void read_bars(struct pci_device *d, int count)
{
    /* Sizing moves the windows around: the device must not decode meanwhile. */
    u16 command = pci_read16(d, REG_COMMAND);
    pci_write16(d, REG_COMMAND, command & ~(PCI_CMD_IO | PCI_CMD_MEMORY));
    for (int i = 0; i < count; i++) {
        struct pci_bar *bar = &d->bar[i];
        u8 reg = (u8)(REG_BAR0 + i * 4);
        u32 lo = pci_read32(d, reg), hi = 0;
        pci_write32(d, reg, 0xffffffffu);
        u32 mask = pci_read32(d, reg);
        pci_write32(d, reg, lo);
        if (mask == 0 || mask == 0xffffffffu) continue;
        if (mask & 1) {
            /* Many devices do not implement the upper 16 address bits. */
            u32 bits = (mask & ~3u) | 0xffff0000u;
            bar->io = true;
            bar->base = lo & 0xfffc;
            bar->size = (u16)(~bits + 1);
            continue;
        }
        u64 bits = (mask & ~0xfu) | 0xffffffff00000000ull;
        bar->prefetch = mask & 8;
        if ((mask & 6) == 4 && i + 1 < count) {
            bar->is64 = true;
            hi = pci_read32(d, reg + 4);
            pci_write32(d, reg + 4, 0xffffffffu);
            bits = (u64)pci_read32(d, reg + 4) << 32 | (mask & ~0xfu);
            pci_write32(d, reg + 4, hi);
            i++;                                /* the next register is ours */
        }
        bar->base = (u64)hi << 32 | (lo & ~0xfu);
        bar->size = ~bits + 1;
    }
    pci_write16(d, REG_COMMAND, command);
}

static void scan_bus(u8 bus);

static bool scan_function(u8 bus, u8 dev, u8 fn, bool *multifunction)
{
    struct pci_device probe = {.bus = bus, .dev = dev, .fn = fn};
    u32 id = pci_read32(&probe, 0);
    if ((id & 0xffff) == 0xffff || (id & 0xffff) == 0) return false;

    struct pci_device *d = kzalloc(sizeof(*d));
    if (!d) return false;
    d->bus = bus, d->dev = dev, d->fn = fn;
    d->vendor = (u16)id;
    d->device = (u16)(id >> 16);
    u32 class = pci_read32(d, REG_REVISION);
    d->revision = (u8)class;
    d->prog_if = (u8)(class >> 8);
    d->subclass = (u8)(class >> 16);
    d->class_code = (u8)(class >> 24);
    u8 header = pci_read8(d, REG_HEADER_TYPE);
    if (multifunction) *multifunction = header & 0x80;

    u8 line = pci_read8(d, REG_INTERRUPT_LINE), pin = pci_read8(d, REG_INTERRUPT_PIN);
    d->irq = pin && line > 0 && line < 16 ? line : 0xff;
    if ((header & 0x7f) == 0) {
        read_bars(d, 6);
        d->subsys_vendor = pci_read16(d, REG_SUBSYSTEM);
        d->subsys_device = pci_read16(d, REG_SUBSYSTEM + 2);
    } else if ((header & 0x7f) == 1) {
        read_bars(d, 2);
    }
    list_push_back(&devices, &d->node);
    const char *name = pci_describe(d);
    kinfo("%02x:%02x.%u %04x:%04x class %02x%02x%02x irq %d %s", bus, dev, fn, d->vendor,
          d->device, d->class_code, d->subclass, d->prog_if, d->irq == 0xff ? -1 : d->irq, name);
    if ((header & 0x7f) == 1 && d->class_code == 0x06) scan_bus(pci_read8(d, REG_SECONDARY_BUS));
    return true;
}

/* A malicious or unconfigured bridge may name any bus: visit each once.  The
 * recursion is therefore bounded, in practice by a handful of bridges. */
static void scan_bus(u8 bus)
{
    if (scanned[bus / 32] & BIT(bus % 32)) return;
    scanned[bus / 32] |= BIT(bus % 32);
    for (u8 dev = 0; dev < 32; dev++) {
        bool multifunction = false;
        if (!scan_function(bus, dev, 0, &multifunction) || !multifunction) continue;
        for (u8 fn = 1; fn < 8; fn++) scan_function(bus, dev, fn, NULL);
    }
}

static ssize_t pci_sysinfo(void *buf, size_t size, uintptr_t arg)
{
    struct si_pci *out = buf;
    size_t count = 0, room = size / sizeof(*out);
    struct pci_device *d;
    list_for_each(d, &devices, node) {
        if (count < room) {
            struct si_pci *si = &out[count];
            memset(si, 0, sizeof(*si));
            si->bus = d->bus, si->dev = d->dev, si->fn = d->fn, si->irq = d->irq;
            si->vendor = d->vendor, si->device = d->device;
            si->class_code = d->class_code, si->subclass = d->subclass;
            si->prog_if = d->prog_if, si->revision = d->revision;
            strlcpy(si->driver, d->driver ? d->driver : "", sizeof(si->driver));
            strlcpy(si->name, pci_describe(d), sizeof(si->name));
        }
        count++;
    }
    return (ssize_t)(count * sizeof(*out));
}

static int pci_init(void)
{
    u32 saved = inl(CONFIG_ADDRESS);
    outl(CONFIG_ADDRESS, 0x80000000u);
    bool present = inl(CONFIG_ADDRESS) == 0x80000000u;
    outl(CONFIG_ADDRESS, saved);
    sysinfo_register(SYSINFO_PCI, pci_sysinfo);
    if (!present) {
        kwarn("no PCI bus");
        return -ENODEV;
    }
    /* Several host bridges appear as functions of 00:00; function n = bus n. */
    struct pci_device root = {0};
    if (pci_read8(&root, REG_HEADER_TYPE) & 0x80) {
        for (u8 fn = 0; fn < 8; fn++) {
            root.fn = fn;
            if (pci_read16(&root, 0) != 0xffff && (fn == 0 || pci_read16(&root, 0x0a) == 0x0600))
                scan_bus(fn);
        }
    } else {
        scan_bus(0);
    }
    struct pci_device *d;
    list_for_each(d, &devices, node)
        for (struct pci_driver *driver = drivers; driver; driver = driver->next) try_bind(driver, d);
    return 0;
}
INITCALL_BUS(pci_init);
