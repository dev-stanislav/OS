#include <kernel/ktest.h>
#include <kernel/string.h>

#include "acpi_tables.h"

static void fix_checksum(u8 *p, size_t n, size_t at)
{
    u8 total = 0;
    p[at] = 0;
    for (size_t i = 0; i < n; i++) total += p[i];
    p[at] = (u8)-total;
}
static void put32(u8 *p, u32 v)
{
    for (int i = 0; i < 4; i++) p[i] = (u8)(v >> (8 * i));
}
static void make_header(u8 *t, const char *signature, u32 length)
{
    memset(t, 0, length);
    memcpy(t, signature, 4);
    put32(t + 4, length);
}

KTEST(acpi_rsdp_search)
{
    static u8 area[256];
    u32 entry;
    memset(area, 0, sizeof(area));
    KEXPECT(acpi_find_rsdp(area, sizeof(area)) == NULL);
    memcpy(area + 32, "RSD PTR ", 8);           /* wrong checksum */
    area[40] = 1;
    memcpy(area + 96, "RSD PTR ", 8);
    put32(area + 96 + 16, 0x1234560);
    fix_checksum(area + 96, 20, 8);
    KEXPECT(acpi_find_rsdp(area, sizeof(area)) == area + 96);
    KEXPECT(acpi_root_table(area + 96, &entry) == 0x1234560 && entry == 4);
    area[96 + 15] = 2;
    put32(area + 96 + 20, 36);
    put32(area + 96 + 24, 0xabc000);
    fix_checksum(area + 96, 20, 8);
    KEXPECT(acpi_find_rsdp(area, sizeof(area)) == NULL);        /* extended sum */
    fix_checksum(area + 96, 36, 32);
    KEXPECT(acpi_find_rsdp(area, sizeof(area)) == area + 96);
    KEXPECT(acpi_root_table(area + 96, &entry) == 0xabc000 && entry == 8);
    KEXPECT(acpi_find_rsdp(area, 96 + 30) == NULL);             /* cut off */
}
KTEST(acpi_fadt_fields)
{
    static u8 t[244];
    struct acpi_fadt_info f;
    make_header(t, "FACP", 116);
    put32(t + 40, 0x7fe0000);
    t[46] = 9;
    put32(t + 48, 0xb2);
    t[52] = 0xf1;
    put32(t + 56, 0x600);
    put32(t + 64, 0x604);
    t[88] = 4;
    fix_checksum(t, 116, 9);
    KEXPECT_EQ(acpi_parse_fadt(t, 116, &f), 0);
    KEXPECT(f.dsdt == 0x7fe0000 && f.sci_irq == 9 && f.smi_command == 0xb2 && f.acpi_enable == 0xf1);
    KEXPECT(f.pm1a_control.space == ACPI_IO && f.pm1a_control.address == 0x604);
    KEXPECT(f.pm1b_control.space == ACPI_NONE && f.power_button && !f.has_reset);

    put32(t + 4, 244);
    t[113] = 0x04;                              /* RESET_REG_SUP */
    t[116] = 1;
    put32(t + 120, 0xcf9);
    t[128] = 0x0f;
    t[172] = 1;
    put32(t + 176, 0xb004);
    fix_checksum(t, 244, 9);
    KEXPECT_EQ(acpi_parse_fadt(t, 244, &f), 0);
    KEXPECT(f.has_reset && f.reset.space == ACPI_IO && f.reset.address == 0xcf9 && f.reset_value == 15);
    KEXPECT_EQ(f.pm1a_control.address, 0xb004); /* the extended field wins */
    KEXPECT_EQ(acpi_parse_fadt(t, 200, &f), -EINVAL);
    t[60] ^= 1;
    KEXPECT_EQ(acpi_parse_fadt(t, 244, &f), -EINVAL);
}
KTEST(acpi_madt_entries)
{
    static u8 t[44 + 8 * 2 + 12 + 10];
    struct acpi_madt_info m;
    make_header(t, "APIC", sizeof(t));
    put32(t + 36, 0xfee00000);
    u8 *p = t + 44;
    p[0] = 0, p[1] = 8, p[4] = 1;               /* enabled CPU */
    p += 8;
    p[0] = 0, p[1] = 8, p[4] = 0;               /* disabled CPU */
    p += 8;
    p[0] = 1, p[1] = 12;
    put32(p + 4, 0xfec00000);
    p += 12;
    p[0] = 2, p[1] = 10;
    fix_checksum(t, sizeof(t), 9);
    KEXPECT_EQ(acpi_parse_madt(t, sizeof(t), &m), 0);
    KEXPECT(m.cpus == 1 && m.ioapics == 1 && m.first_ioapic == 0xfec00000);
    p[1] = 0;                                   /* would loop forever */
    fix_checksum(t, sizeof(t), 9);
    KEXPECT_EQ(acpi_parse_madt(t, sizeof(t), &m), -EINVAL);
    p[1] = 200;
    fix_checksum(t, sizeof(t), 9);
    KEXPECT_EQ(acpi_parse_madt(t, sizeof(t), &m), -EINVAL);
}
KTEST(acpi_s5_package)
{
    u8 a = 9, b = 9;
    static const u8 qemu[] = {0x10, 0x08, '_', 'S', '5', '_', 0x12, 0x06, 0x04, 0x00, 0x00, 0x00, 0x00};
    KEXPECT(acpi_find_s5(qemu, sizeof(qemu), &a, &b) && a == 0 && b == 0);
    static const u8 bytes[] = {0x08, '\\', '_', 'S', '5', '_', 0x12, 0x40, 0x0a, 0x04, 0x0a, 0x05, 0x01, 0, 0};
    KEXPECT(acpi_find_s5(bytes, sizeof(bytes), &a, &b) && a == 5 && b == 1);
    static const u8 reference[] = {'_', 'S', '5', '_', 0x08, '_', 'S', '5', '_', 0x14, 0x06, 0x04, 0, 0};
    KEXPECT(!acpi_find_s5(reference, sizeof(reference), &a, &b));
    for (size_t n = 0; n < sizeof(bytes); n++) acpi_find_s5(bytes, n, &a, &b);  /* ASan */
    KEXPECT(!acpi_find_s5(bytes, 11, &a, &b));
    static const u8 large[] = {0x08, '_', 'S', '5', '_', 0x12, 0x06, 0x04, 0x0a, 0x50, 0x00, 0};
    KEXPECT(!acpi_find_s5(large, sizeof(large), &a, &b));
}
