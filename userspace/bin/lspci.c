/* lspci - devices on the PCI bus. */
#include <cmd.h>
#include <minios.h>
#include <stdlib.h>
#include <string.h>

static const char help[] =
    "Usage: lspci [-n] [-k]\n"
    "List the devices on the PCI bus.\n\n"
    "  -n  numbers only   -k  also the driver and the interrupt\n";

static const char *class_name(const struct si_pci *d)
{
    static const struct { uint8_t class_code, subclass; const char *name; } names[] = {
        {1, 0, "SCSI storage"}, {1, 1, "IDE controller"}, {1, 6, "SATA controller"}, {1, 8, "NVMe controller"},
        {2, 0, "Ethernet controller"}, {3, 0, "VGA display"}, {4, 1, "Audio device"}, {4, 3, "HD audio device"},
        {6, 0, "Host bridge"}, {6, 1, "ISA bridge"}, {6, 4, "PCI bridge"}, {12, 3, "USB controller"},
        {12, 5, "SMBus"},
    };
    static const char *const classes[] = {
        "Unclassified device", "Storage controller", "Network controller", "Display controller", "Multimedia device",
        "Memory controller", "Bridge", "Communication controller", "System device", "Input device", "Docking station",
        "Processor", "Serial bus controller", "Wireless controller",
    };
    for (size_t i = 0; i < CMD_COUNT(names); i++)
        if (names[i].class_code == d->class_code && names[i].subclass == d->subclass) return names[i].name;
    return d->class_code < CMD_COUNT(classes) ? classes[d->class_code] : "Device";
}

int main(int argc, char **argv)
{
    int c;
    bool numbers = false, kernel = false;
    size_t n = 0;
    cmd_init(argc, argv, help);
    while ((c = cmd_getopt(argc, argv, "nkv", "")) != -1) {
        if (c == 'n') numbers = true;
        else kernel = true;
    }
    struct si_pci *d = minios_sysinfo_list(SYSINFO_PCI, sizeof(*d), 0, &n);
    if (!d) cmd_die(1, "no information about devices");
    for (size_t i = 0; i < n; i++) {
        printf("%02x:%02x.%x ", d[i].bus, d[i].dev, d[i].fn);
        if (numbers) printf("%02x%02x: %04x:%04x", d[i].class_code, d[i].subclass, d[i].vendor, d[i].device);
        else {
            printf("%s: ", class_name(&d[i]));
            if (d[i].name[0]) printf("%s [%04x:%04x]", d[i].name, d[i].vendor, d[i].device);
            else printf("%04x:%04x", d[i].vendor, d[i].device);
        }
        if (d[i].revision) printf(" (rev %02x)", d[i].revision);
        putchar('\n');
        if (!kernel) continue;
        printf("        driver %s", d[i].driver[0] ? d[i].driver : "none");
        if (d[i].irq && d[i].irq != 255) printf(", interrupt %d", d[i].irq);
        putchar('\n');
    }
    free(d);
    return cmd_finish();
}
