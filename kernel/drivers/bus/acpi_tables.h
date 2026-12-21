/* Parsing of ACPI tables: pure functions on memory, tested on the host.
 * Firmware tables are untrusted: every length is checked. */
#pragma once

#include <kernel/types.h>

struct acpi_header {
    char signature[4];
    u32 length;
    u8 revision, checksum;
    char oem_id[6], oem_table_id[8];
    u32 oem_revision, creator_id, creator_revision;
} __packed;

/* 16-byte aligned "RSD PTR " with a valid checksum, or NULL. */
const void *acpi_find_rsdp(const void *area, size_t size);
/* Physical address of the root table; *entry_size is 8 (XSDT) or 4 (RSDT). */
paddr_t acpi_root_table(const void *rsdp, u32 *entry_size);
bool acpi_table_valid(const struct acpi_header *h, size_t available);

struct acpi_address {
    enum { ACPI_NONE, ACPI_MEMORY = 1, ACPI_IO, ACPI_PCI_CONFIG } space;
    u64 address;
};
struct acpi_fadt_info {
    paddr_t dsdt;
    u16 sci_irq;
    u32 smi_command;
    u8 acpi_enable;
    struct acpi_address pm1a_event, pm1b_event, pm1a_control, pm1b_control;
    u8 pm1_event_length;        /* status + enable registers, bytes */
    bool power_button;          /* fixed-hardware button present */
    struct acpi_address reset;
    u8 reset_value;
    bool has_reset;
    bool hardware_reduced;
};
int acpi_parse_fadt(const void *table, size_t size, struct acpi_fadt_info *out);

struct acpi_madt_info {
    u32 cpus;                   /* enabled processors */
    u32 ioapics;
    paddr_t local_apic, first_ioapic;
};
int acpi_parse_madt(const void *table, size_t size, struct acpi_madt_info *out);

/* Finds "_S5_" in AML and evaluates its package of constants. */
bool acpi_find_s5(const void *aml, size_t size, u8 *type_a, u8 *type_b);
