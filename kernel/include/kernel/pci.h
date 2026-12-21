/* PCI configuration space, enumeration and driver matching. */
#pragma once

#include <kernel/init.h>
#include <kernel/list.h>
#include <kernel/types.h>

struct pci_bar {
    paddr_t base;
    u64 size;                   /* 0 = not implemented */
    bool io, prefetch, is64;
};
struct pci_device {
    u8 bus, dev, fn;
    u16 vendor, device;
    u16 subsys_vendor, subsys_device;
    u8 class_code, subclass, prog_if, revision;
    u8 irq;                     /* usable with irq_request(); 0xff = none */
    struct pci_bar bar[6];
    const char *driver;         /* bound driver name or NULL */
    void *priv;                 /* driver data */
    struct list_node node;
};

#define PCI_ANY_ID 0xffff
#define PCI_ANY_CLASS 0xff
struct pci_id {
    u16 vendor, device;                 /* PCI_ANY_ID wildcard */
    u8 class_code, subclass, prog_if;   /* PCI_ANY_CLASS wildcard */
};
#define PCI_ID(v, d) {(v), (d), PCI_ANY_CLASS, PCI_ANY_CLASS, PCI_ANY_CLASS}
#define PCI_CLASS(c, s, p) {PCI_ANY_ID, PCI_ANY_ID, (c), (s), (p)}
#define PCI_ID_END {0, 0, 0, 0, 0}

struct pci_driver {
    const char *name;
    const struct pci_id *ids;           /* terminated by PCI_ID_END */
    int (*probe)(struct pci_device *pdev, const struct pci_id *id);
    struct pci_driver *next;
};
/* Matches already discovered devices immediately. */
int pci_register_driver(struct pci_driver *driver);
#define PCI_DRIVER(drv)                                                        \
    static int __pci_init_##drv(void) { return pci_register_driver(&drv); }    \
    INITCALL_DRIVER(__pci_init_##drv)

u8 pci_read8(const struct pci_device *d, u8 off);
u16 pci_read16(const struct pci_device *d, u8 off);
u32 pci_read32(const struct pci_device *d, u8 off);
void pci_write8(const struct pci_device *d, u8 off, u8 v);
void pci_write16(const struct pci_device *d, u8 off, u16 v);
void pci_write32(const struct pci_device *d, u8 off, u32 v);
#define PCI_CMD_IO 1
#define PCI_CMD_MEMORY 2
#define PCI_CMD_MASTER 4
void pci_enable(struct pci_device *d, u16 command_bits);
u8 pci_find_capability(const struct pci_device *d, u8 id);      /* 0 = none */
void *pci_iomap(struct pci_device *d, int bar, unsigned cache);
struct pci_device *pci_next(struct pci_device *prev);           /* NULL = first */
struct pci_device *pci_find(u16 vendor, u16 device);
