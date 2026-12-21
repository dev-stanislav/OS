/* ACPI: soft power off, reset register and the power button.  There is no AML
 * interpreter; only the constant _S5_ package is read from the DSDT. */
#define LOG_CHANNEL "acpi"
#include <arch/io.h>
#include <kernel/dev.h>
#include <kernel/init.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/pci.h>
#include <kernel/power.h>
#include <kernel/string.h>
#include <kernel/time.h>

#include "acpi_tables.h"

#define PM1_STATUS_POWER_BUTTON BIT(8)
#define PM1_CONTROL_SCI_ENABLE BIT(0)
#define PM1_CONTROL_SLEEP_ENABLE BIT(13)
#define PM1_SLEEP_TYPE_SHIFT 10
#define PM1_SLEEP_TYPE_MASK (7u << PM1_SLEEP_TYPE_SHIFT)
#define TABLE_MAX (4u << 20)

static struct acpi_fadt_info fadt;
static bool have_fadt, have_s5;
static u8 s5_type_a, s5_type_b;
/* Register blocks in memory are mapped once: no mapping in interrupts. */
static struct mapped {
    struct acpi_address reg;
    u8 *va;
} pm1a_event, pm1b_event, pm1a_control, pm1b_control, reset_register;

/* --- Tables ----------------------------------------------------------------- */
/* Copies a table to the heap (kfree); NULL when it is damaged. */
static struct acpi_header *load_table(paddr_t pa)
{
    size_t offset = (size_t)(pa & (PAGE_SIZE - 1));
    paddr_t page = pa - offset;
    u8 *map = pa ? ioremap(page, offset + sizeof(struct acpi_header), IOMAP_WB) : NULL;
    if (!map) return NULL;
    u32 length = ((struct acpi_header *)(map + offset))->length;
    iounmap(map);
    if (length < sizeof(struct acpi_header) || length > TABLE_MAX) return NULL;
    if (!(map = ioremap(page, offset + length, IOMAP_WB))) return NULL;
    struct acpi_header *copy = kmalloc(length);
    if (copy) {
        memcpy(copy, map + offset, length);
        if (!acpi_table_valid(copy, length)) {
            kwarn("table %.4s has a bad checksum", copy->signature);
            kfree(copy);
            copy = NULL;
        }
    }
    iounmap(map);
    return copy;
}
static bool find_root_in(paddr_t start, size_t size, paddr_t *root, u32 *entry_size)
{
    size_t offset = (size_t)(start & (PAGE_SIZE - 1));
    u8 *map = ioremap(start - offset, size + offset, IOMAP_WB);
    if (!map) return false;
    const void *rsdp = acpi_find_rsdp(map + offset, size);
    *root = rsdp ? acpi_root_table(rsdp, entry_size) : 0;
    iounmap(map);
    return *root != 0;
}
static bool find_root(paddr_t *root, u32 *entry_size)
{
    /* From the boot loader (UEFI has no other place), the first KiB of the
     * extended BIOS data area, then the BIOS ROM. */
    if (boot_rsdp && find_root_in(boot_rsdp, 36, root, entry_size)) return true;
    u8 *low = ioremap(0, PAGE_SIZE, IOMAP_WB);
    paddr_t ebda = 0;
    if (low) {
        ebda = (paddr_t)(low[0x40e] | low[0x40f] << 8) << 4;
        iounmap(low);
    }
    if (ebda >= 0x80000 && ebda < 0xa0000 && find_root_in(ebda, 1024, root, entry_size))
        return true;
    return find_root_in(0xe0000, 0x20000, root, entry_size);
}
static void map_register(struct mapped *m, struct acpi_address reg, size_t size)
{
    m->reg = reg;
    if (reg.space != ACPI_MEMORY) return;
    size_t offset = (size_t)(reg.address & (PAGE_SIZE - 1));
    u8 *map = ioremap(reg.address - offset, offset + size, IOMAP_UC);
    m->va = map ? map + offset : NULL;
    if (!map) m->reg.space = ACPI_NONE;
}

/* --- PM1 registers -------------------------------------------------------------- */
static u16 pm_read(const struct mapped *m, u32 offset)
{
    if (m->reg.space == ACPI_IO) return inw((u16)(m->reg.address + offset));
    if (m->reg.space == ACPI_MEMORY) return mmio_read16(m->va + offset);
    return 0;
}
static void pm_write(const struct mapped *m, u32 offset, u16 value)
{
    if (m->reg.space == ACPI_IO) outw((u16)(m->reg.address + offset), value);
    else if (m->reg.space == ACPI_MEMORY) mmio_write16(m->va + offset, value);
}

static void sleep_s5(const struct mapped *control, u8 type)
{
    u16 value = pm_read(control, 0) & ~(PM1_SLEEP_TYPE_MASK | PM1_CONTROL_SLEEP_ENABLE);
    value |= (u16)(type << PM1_SLEEP_TYPE_SHIFT);
    pm_write(control, 0, value);
    pm_write(control, 0, value | PM1_CONTROL_SLEEP_ENABLE);
}
static void acpi_poweroff(void)
{
    if (!have_s5) return;
    irq_disable();
    sleep_s5(&pm1a_control, s5_type_a);
    if (pm1b_control.reg.space != ACPI_NONE) sleep_s5(&pm1b_control, s5_type_b);
    udelay(200000);
}
static void acpi_restart(void)
{
    const struct acpi_address *reg = &reset_register.reg;
    if (!fadt.has_reset) return;
    if (reg->space == ACPI_IO) {
        outb((u16)reg->address, fadt.reset_value);
    } else if (reg->space == ACPI_MEMORY) {
        mmio_write8(reset_register.va, fadt.reset_value);
    } else if (reg->space == ACPI_PCI_CONFIG) {
        struct pci_device d = {.dev = (u8)(reg->address >> 32 & 31), .fn = (u8)(reg->address >> 16 & 7)};
        pci_write8(&d, (u8)reg->address, fadt.reset_value);
    }
    udelay(50000);
}

/* --- Power button ------------------------------------------------------------------ */
static bool sci_irq(int irq, void *ctx)
{
    bool handled = false;
    const struct mapped *blocks[] = {&pm1a_event, &pm1b_event};
    for (int i = 0; i < 2; i++) {
        u16 status = pm_read(blocks[i], 0) & pm_read(blocks[i], fadt.pm1_event_length / 2);
        if (!status) continue;
        pm_write(blocks[i], 0, status);         /* write one to clear */
        handled = true;
        if (!(status & PM1_STATUS_POWER_BUTTON)) continue;
        input_key(KEY_POWER, true);
        input_sync();
        input_key(KEY_POWER, false);
        input_sync();
    }
    return handled;
}
static void enable_events(void)
{
    if (!(pm_read(&pm1a_control, 0) & PM1_CONTROL_SCI_ENABLE)) {
        if (!fadt.smi_command || !fadt.acpi_enable) return;
        outb((u16)fadt.smi_command, fadt.acpi_enable);
        for (int i = 0; i < 300 && !(pm_read(&pm1a_control, 0) & PM1_CONTROL_SCI_ENABLE); i++) udelay(1000);
        if (!(pm_read(&pm1a_control, 0) & PM1_CONTROL_SCI_ENABLE)) {
            kwarn("cannot enter ACPI mode");
            return;
        }
    }
    if (!fadt.power_button || fadt.pm1_event_length < 4 || pm1a_event.reg.space == ACPI_NONE ||
        fadt.sci_irq == 0 || fadt.sci_irq > 15)
        return;
    u32 enable = fadt.pm1_event_length / 2;
    if (pm1b_event.reg.space != ACPI_NONE) pm_write(&pm1b_event, enable, 0);
    pm_write(&pm1a_event, enable, 0);
    pm_write(&pm1a_event, 0, 0xffff);
    int error = irq_request(fadt.sci_irq, sci_irq, &fadt, "acpi");
    if (error) {
        kwarn("irq %u: error %d", fadt.sci_irq, -error);
        return;
    }
    pm_write(&pm1a_event, enable, PM1_STATUS_POWER_BUTTON);
}

/* --- Initialisation -------------------------------------------------------------------- */
static void use_fadt(const struct acpi_header *table)
{
    if (acpi_parse_fadt(table, table->length, &fadt) || fadt.hardware_reduced) return;
    have_fadt = true;
    map_register(&pm1a_event, fadt.pm1a_event, fadt.pm1_event_length);
    map_register(&pm1b_event, fadt.pm1b_event, fadt.pm1_event_length);
    map_register(&pm1a_control, fadt.pm1a_control, 2);
    map_register(&pm1b_control, fadt.pm1b_control, 2);
    map_register(&reset_register, fadt.reset, 1);
    struct acpi_header *dsdt = load_table(fadt.dsdt);
    if (dsdt && pm1a_control.reg.space != ACPI_NONE)
        have_s5 = acpi_find_s5(dsdt + 1, dsdt->length - sizeof(*dsdt), &s5_type_a, &s5_type_b);
    kfree(dsdt);
}
static int acpi_init(void)
{
    paddr_t root_address = 0;
    u32 entry_size = 4;
    if (!find_root(&root_address, &entry_size)) {
        kinfo("no ACPI tables");
        return 0;
    }
    struct acpi_header *root = load_table(root_address);
    if (!root || memcmp(root->signature, entry_size == 8 ? "XSDT" : "RSDT", 4)) {
        kfree(root);
        return -EINVAL;
    }
    struct acpi_madt_info madt = {0};
    u32 entries = (u32)(root->length - sizeof(*root)) / entry_size;
    const u8 *p = (const u8 *)(root + 1);
    for (u32 i = 0; i < entries && i < 128; i++, p += entry_size) {
        u64 address = 0;
        memcpy(&address, p, entry_size);
        struct acpi_header *table = load_table(address);
        if (!table) continue;
        if (!memcmp(table->signature, "FACP", 4) && !have_fadt) use_fadt(table);
        else if (!memcmp(table->signature, "APIC", 4)) acpi_parse_madt(table, table->length, &madt);
        kfree(table);
    }
    kfree(root);
    kinfo("%u processors, %u I/O APICs%s%s", madt.cpus, madt.ioapics,
          have_s5 ? ", soft off" : "", fadt.has_reset ? ", reset register" : "");
    if (have_s5) power_set_off_handler(acpi_poweroff);
    if (fadt.has_reset) power_set_restart_handler(acpi_restart);
    if (have_fadt) enable_events();
    return 0;
}
INITCALL_BUS(acpi_init);
