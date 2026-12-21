#include <kernel/ktest.h>
#include <kernel/pci.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>

#include "pci_names.h"

KTEST(pci_devices_are_sane)
{
    unsigned count = 0;
    for (struct pci_device *d = pci_next(NULL); d; d = pci_next(d)) {
        KEXPECT(d->vendor != 0xffff && d->vendor != 0);
        KEXPECT_EQ(pci_read32(d, 0), (u32)d->device << 16 | d->vendor);
        KEXPECT_EQ(pci_read16(d, 2), d->device);
        KEXPECT_EQ(pci_read8(d, 0x0b), d->class_code);
        KEXPECT(d->irq == 0xff || d->irq < 16);
        for (int i = 0; i < 6; i++) {
            const struct pci_bar *b = &d->bar[i];
            KEXPECT((b->size & (b->size - 1)) == 0);
            if (b->size) KEXPECT((b->base & (b->size - 1)) == 0);
            /* 256 by the book, but emulated sound cards decode more. */
            if (b->io) KEXPECT(b->size <= 4096 || d->class_code == 0x06);
        }
        KEXPECT(strlen(pci_describe(d)) > 0);
        count++;
    }
    KEXPECT(count >= 2);
    KEXPECT_EQ(pci_next(NULL)->class_code, 0x06);       /* host bridge first */
}

KTEST(pci_find_and_match)
{
    struct pci_device *first = pci_next(NULL);
    KEXPECT(first != NULL);
    KEXPECT(pci_find(first->vendor, first->device) != NULL);
    KEXPECT(pci_find(first->vendor, PCI_ANY_ID) == first);
    KEXPECT(pci_find(0x1234, 0x9999) == NULL);
    KEXPECT(pci_find_capability(first, 0xfe) == 0);
    KEXPECT(pci_iomap(first, 6, 0) == NULL && pci_iomap(first, -1, 0) == NULL);
}

static unsigned probes;
static int fake_probe(struct pci_device *pdev, const struct pci_id *id)
{
    if (id->class_code != 0x06 || pdev->class_code != 0x06) probes += 1000;
    probes++;
    return -ENODEV;                     /* never keep the device */
}
KTEST(pci_register_driver_probes_existing)
{
    static const struct pci_id ids[] = {PCI_CLASS(0x06, 0x00, 0xff), PCI_ID_END};
    static struct pci_driver driver = {.name = "ktest", .ids = ids, .probe = fake_probe};
    static bool registered;
    static struct pci_driver bad = {.name = "bad"};
    if (registered) return;
    registered = true;
    unsigned expected = 0;
    for (struct pci_device *d = pci_next(NULL); d; d = pci_next(d))
        if (d->class_code == 0x06 && d->subclass == 0 && !d->driver) expected++;
    KEXPECT_EQ(pci_register_driver(&driver), 0);
    KEXPECT_EQ(probes, expected);
    KEXPECT_EQ(pci_register_driver(&bad), -EINVAL);
}
