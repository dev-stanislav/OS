/* Names of the PCI devices found in common virtual machines and PCs. */
#include "pci_names.h"

static const struct {
    u16 vendor, device;
    const char *name;
} products[] = {
    {0x8086, 0x1237, "Intel 440FX host bridge"},
    {0x8086, 0x7000, "Intel PIIX3 ISA bridge"},
    {0x8086, 0x7010, "Intel PIIX3 IDE controller"},
    {0x8086, 0x7020, "Intel PIIX3 USB controller"},
    {0x8086, 0x7110, "Intel PIIX4 ISA bridge"},
    {0x8086, 0x7111, "Intel PIIX4 IDE controller"},
    {0x8086, 0x7112, "Intel PIIX4 USB controller"},
    {0x8086, 0x7113, "Intel PIIX4 ACPI and power management"},
    {0x8086, 0x7190, "Intel 440BX host bridge"},
    {0x8086, 0x7191, "Intel 440BX AGP bridge"},
    {0x8086, 0x29c0, "Intel Q35 host bridge"},
    {0x8086, 0x2918, "Intel ICH9 LPC bridge"},
    {0x8086, 0x2922, "Intel ICH9 AHCI SATA controller"},
    {0x8086, 0x2930, "Intel ICH9 SMBus controller"},
    {0x8086, 0x2934, "Intel ICH9 USB UHCI #1"},
    {0x8086, 0x2935, "Intel ICH9 USB UHCI #2"},
    {0x8086, 0x2936, "Intel ICH9 USB UHCI #3"},
    {0x8086, 0x293a, "Intel ICH9 USB2 EHCI"},
    {0x8086, 0x293e, "Intel ICH9 HD Audio"},
    {0x8086, 0x2668, "Intel ICH6 HD Audio"},
    {0x8086, 0x2415, "Intel 82801AA AC'97 Audio"},
    {0x8086, 0x2425, "Intel 82801AB AC'97 Audio"},
    {0x8086, 0x244e, "Intel 82801 PCI bridge"},
    {0x8086, 0x100e, "Intel 82540EM Gigabit Ethernet"},
    {0x8086, 0x100f, "Intel 82545EM Gigabit Ethernet"},
    {0x8086, 0x10d3, "Intel 82574L Gigabit Ethernet"},
    {0x8086, 0x1209, "Intel 82551 Fast Ethernet"},
    {0x8086, 0x10c9, "Intel 82576 Gigabit Ethernet"},
    {0x8086, 0x5845, "QEMU NVM Express controller"},
    {0x10ec, 0x8139, "Realtek RTL8139 Fast Ethernet"},
    {0x10ec, 0x8168, "Realtek RTL8168 Gigabit Ethernet"},
    {0x1022, 0x2000, "AMD PCnet Ethernet"},
    {0x1234, 0x1111, "QEMU/Bochs VGA"},
    {0x1013, 0x00b8, "Cirrus Logic GD5446 VGA"},
    {0x15ad, 0x0405, "VMware SVGA II"},
    {0x15ad, 0x0740, "VMware VMCI"},
    {0x15ad, 0x0790, "VMware PCI bridge"},
    {0x15ad, 0x07a0, "VMware PCI Express root port"},
    {0x15ad, 0x07b0, "VMware VMXNET3 Ethernet"},
    {0x80ee, 0xbeef, "VirtualBox graphics adapter"},
    {0x80ee, 0xcafe, "VirtualBox guest service"},
    {0x1b36, 0x0001, "QEMU PCI bridge"},
    {0x1b36, 0x0008, "QEMU PCIe host bridge"},
    {0x1b36, 0x000c, "QEMU PCIe root port"},
    {0x1b36, 0x000d, "QEMU XHCI USB controller"},
    {0x1b36, 0x0010, "QEMU NVM Express controller"},
    {0x1b36, 0x0100, "QXL paravirtual graphics"},
    {0x1033, 0x0194, "NEC uPD720200 USB 3.0 controller"},
    {0x1274, 0x5000, "Ensoniq ES1370 AudioPCI"},
    {0x1af4, 0x1000, "Virtio network device"},
    {0x1af4, 0x1001, "Virtio block device"},
    {0x1af4, 0x1002, "Virtio memory balloon"},
    {0x1af4, 0x1003, "Virtio console"},
    {0x1af4, 0x1004, "Virtio SCSI controller"},
    {0x1af4, 0x1005, "Virtio entropy source"},
    {0x1af4, 0x1009, "Virtio 9P filesystem"},
    {0x1af4, 0x1041, "Virtio network device"},
    {0x1af4, 0x1042, "Virtio block device"},
    {0x1af4, 0x1043, "Virtio console"},
    {0x1af4, 0x1044, "Virtio entropy source"},
    {0x1af4, 0x1045, "Virtio memory balloon"},
    {0x1af4, 0x1048, "Virtio SCSI controller"},
    {0x1af4, 0x1050, "Virtio GPU"},
    {0x1af4, 0x1052, "Virtio input device"},
    {0x1af4, 0x1053, "Virtio socket device"},
    {0x1af4, 0x1059, "Virtio sound device"},
    {0x1af4, 0x1110, "Inter-VM shared memory"},
};

/* Most specific entries first; 0xff matches everything. */
static const struct {
    u8 class_code, subclass, prog_if;
    const char *name;
} classes[] = {
    {0x00, 0x01, 0xff, "VGA-compatible device"},
    {0x01, 0x00, 0xff, "SCSI controller"},
    {0x01, 0x01, 0xff, "IDE controller"},
    {0x01, 0x02, 0xff, "Floppy controller"},
    {0x01, 0x04, 0xff, "RAID controller"},
    {0x01, 0x06, 0x01, "AHCI SATA controller"},
    {0x01, 0x06, 0xff, "SATA controller"},
    {0x01, 0x07, 0xff, "SAS controller"},
    {0x01, 0x08, 0xff, "NVM Express controller"},
    {0x01, 0xff, 0xff, "Storage controller"},
    {0x02, 0x00, 0xff, "Ethernet controller"},
    {0x02, 0x80, 0xff, "Network controller"},
    {0x02, 0xff, 0xff, "Network controller"},
    {0x03, 0x00, 0xff, "VGA graphics adapter"},
    {0x03, 0x02, 0xff, "3D graphics controller"},
    {0x03, 0xff, 0xff, "Display controller"},
    {0x04, 0x01, 0xff, "Audio device"},
    {0x04, 0x03, 0xff, "HD Audio controller"},
    {0x04, 0xff, 0xff, "Multimedia controller"},
    {0x05, 0xff, 0xff, "Memory controller"},
    {0x06, 0x00, 0xff, "Host bridge"},
    {0x06, 0x01, 0xff, "ISA bridge"},
    {0x06, 0x04, 0xff, "PCI bridge"},
    {0x06, 0xff, 0xff, "Bridge"},
    {0x07, 0x00, 0xff, "Serial controller"},
    {0x07, 0x01, 0xff, "Parallel port"},
    {0x07, 0xff, 0xff, "Communication controller"},
    {0x08, 0x05, 0xff, "SD host controller"},
    {0x08, 0xff, 0xff, "System peripheral"},
    {0x09, 0xff, 0xff, "Input device"},
    {0x0c, 0x03, 0x00, "USB UHCI controller"},
    {0x0c, 0x03, 0x10, "USB OHCI controller"},
    {0x0c, 0x03, 0x20, "USB2 EHCI controller"},
    {0x0c, 0x03, 0x30, "USB3 XHCI controller"},
    {0x0c, 0x03, 0xff, "USB controller"},
    {0x0c, 0x05, 0xff, "SMBus controller"},
    {0x0c, 0xff, 0xff, "Serial bus controller"},
    {0x0d, 0xff, 0xff, "Wireless controller"},
    {0x10, 0xff, 0xff, "Encryption controller"},
    {0x11, 0xff, 0xff, "Signal processing controller"},
};

const char *pci_describe(const struct pci_device *d)
{
    for (size_t i = 0; i < ARRAY_SIZE(products); i++)
        if (products[i].vendor == d->vendor && products[i].device == d->device)
            return products[i].name;
    for (size_t i = 0; i < ARRAY_SIZE(classes); i++)
        if (classes[i].class_code == d->class_code &&
            (classes[i].subclass == 0xff || classes[i].subclass == d->subclass) &&
            (classes[i].prog_if == 0xff || classes[i].prog_if == d->prog_if))
            return classes[i].name;
    return "Unknown device";
}
