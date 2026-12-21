#include "acpi_tables.h"

#include <kernel/string.h>

static u8 sum(const void *data, size_t n)
{
    const u8 *p = data;
    u8 total = 0;
    while (n--) total += *p++;
    return total;
}
static u16 get16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
static u32 get32(const u8 *p) { return get16(p) | (u32)get16(p + 2) << 16; }
static u64 get64(const u8 *p) { return get32(p) | (u64)get32(p + 4) << 32; }

const void *acpi_find_rsdp(const void *area, size_t size)
{
    const u8 *p = area;
    for (size_t off = 0; off + 20 <= size; off += 16) {
        if (memcmp(p + off, "RSD PTR ", 8) || sum(p + off, 20)) continue;
        if (p[off + 15] >= 2) {                 /* ACPI 2.0 extension */
            u32 length = off + 36 <= size ? get32(p + off + 20) : 0;
            if (length < 36 || length > size - off || sum(p + off, length)) continue;
        }
        return p + off;
    }
    return NULL;
}
paddr_t acpi_root_table(const void *rsdp, u32 *entry_size)
{
    const u8 *p = rsdp;
    if (p[15] >= 2 && get64(p + 24)) {
        *entry_size = 8;
        return get64(p + 24);
    }
    *entry_size = 4;
    return get32(p + 16);
}
bool acpi_table_valid(const struct acpi_header *h, size_t available)
{
    return available >= sizeof(*h) && h->length >= sizeof(*h) && h->length <= available &&
           sum(h, h->length) == 0;
}

/* --- FADT ------------------------------------------------------------------------ */
struct fadt_reader {
    const u8 *p;
    size_t size;
};
static u32 field(const struct fadt_reader *r, size_t offset, size_t width)
{
    if (offset + width > r->size) return 0;     /* older, shorter revision */
    return width == 1 ? r->p[offset] : width == 2 ? get16(r->p + offset) : get32(r->p + offset);
}
/* Prefer the 64-bit generic address; fall back to the 32-bit port number. */
static struct acpi_address address(const struct fadt_reader *r, size_t extended, size_t legacy)
{
    struct acpi_address a = {ACPI_NONE, 0};
    if (extended + 12 <= r->size && get64(r->p + extended + 4)) {
        u8 space = r->p[extended];
        a.address = get64(r->p + extended + 4);
        if (space == 0) a.space = ACPI_MEMORY;
        else if (space == 1 && a.address <= 0xffff) a.space = ACPI_IO;
        else if (space == 2) a.space = ACPI_PCI_CONFIG;
    }
    if (a.space == ACPI_NONE && legacy) {
        u32 port = field(r, legacy, 4);
        if (port && port <= 0xffff) a = (struct acpi_address){ACPI_IO, port};
    }
    return a;
}
int acpi_parse_fadt(const void *table, size_t size, struct acpi_fadt_info *out)
{
    const struct acpi_header *h = table;
    if (!acpi_table_valid(h, size) || memcmp(h->signature, "FACP", 4) || h->length < 116)
        return -EINVAL;
    struct fadt_reader r = {table, h->length};
    u32 flags = field(&r, 112, 4);
    memset(out, 0, sizeof(*out));
    out->dsdt = r.size >= 148 && get64(r.p + 140) ? get64(r.p + 140) : field(&r, 40, 4);
    out->sci_irq = (u16)field(&r, 46, 2);
    out->smi_command = field(&r, 48, 4);
    out->acpi_enable = (u8)field(&r, 52, 1);
    out->pm1a_event = address(&r, 148, 56);
    out->pm1b_event = address(&r, 160, 60);
    out->pm1a_control = address(&r, 172, 64);
    out->pm1b_control = address(&r, 184, 68);
    out->pm1_event_length = (u8)field(&r, 88, 1);
    out->power_button = !(flags & BIT(4));
    out->hardware_reduced = flags & BIT(20);
    out->reset = address(&r, 116, 0);
    out->reset_value = (u8)field(&r, 128, 1);
    out->has_reset = (flags & BIT(10)) && out->reset.space != ACPI_NONE;
    return 0;
}

/* --- MADT ------------------------------------------------------------------------- */
int acpi_parse_madt(const void *table, size_t size, struct acpi_madt_info *out)
{
    const struct acpi_header *h = table;
    const u8 *p = table;
    if (!acpi_table_valid(h, size) || memcmp(h->signature, "APIC", 4) || h->length < 44)
        return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->local_apic = get32(p + 36);
    for (u32 off = 44; off + 2 <= h->length;) {
        u8 type = p[off], length = p[off + 1];
        if (length < 2 || length > h->length - off) return -EINVAL;
        if (type == 0 && length >= 8 && (p[off + 4] & 3)) out->cpus++;
        else if (type == 9 && length >= 16 && (p[off + 8] & 3)) out->cpus++;    /* x2APIC */
        else if (type == 1 && length >= 12 && out->ioapics++ == 0) out->first_ioapic = get32(p + off + 4);
        else if (type == 5 && length >= 12) out->local_apic = get64(p + off + 4);
        off += length;
    }
    return 0;
}

/* --- _S5_ --------------------------------------------------------------------------- */
#define AML_ZERO 0x00
#define AML_ONE 0x01
#define AML_BYTE 0x0a
#define AML_WORD 0x0b
#define AML_DWORD 0x0c
#define AML_NAME 0x08
#define AML_PACKAGE 0x12

/* One integer constant; advances *off. */
static bool aml_integer(const u8 *p, size_t size, size_t *off, u32 *value)
{
    if (*off >= size) return false;
    u8 op = p[(*off)++];
    size_t width = op == AML_BYTE ? 1 : op == AML_WORD ? 2 : op == AML_DWORD ? 4 : 0;
    if (op == AML_ZERO || op == AML_ONE) return *value = op, true;
    if (!width || size - *off < width) return false;
    *value = 0;
    for (size_t i = 0; i < width; i++) *value |= (u32)p[(*off)++] << (8 * i);
    return true;
}
bool acpi_find_s5(const void *aml, size_t size, u8 *type_a, u8 *type_b)
{
    const u8 *p = aml;
    for (size_t at = 1; at + 7 <= size; at++) {
        if (memcmp(p + at, "_S5_", 4)) continue;
        /* NameOp [\] _S5_ PackageOp PkgLength NumElements elements... */
        if (p[at - 1] != AML_NAME && !(at >= 2 && p[at - 1] == '\\' && p[at - 2] == AML_NAME)) continue;
        size_t off = at + 4;
        if (p[off++] != AML_PACKAGE) continue;
        off += 1 + (p[off] >> 6);               /* the top bits count more bytes */
        if (off >= size || p[off++] < 2) continue;
        u32 a, b;
        if (!aml_integer(p, size, &off, &a) || !aml_integer(p, size, &off, &b)) continue;
        if (a > 7 || b > 7) continue;           /* SLP_TYP has three bits */
        *type_a = (u8)a, *type_b = (u8)b;
        return true;
    }
    return false;
}
