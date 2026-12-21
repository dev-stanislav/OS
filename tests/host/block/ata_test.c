/* The IDE driver against a simulated controller that can misbehave. */
#include "../kshim.h"

#include <kernel/blk.h>
#include <kernel/irq.h>
#include <kernel/ktest.h>
#include <kernel/list.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/pci.h>
#include <kernel/string.h>
#include <kernel/sysinfo.h>
#include <kernel/time.h>
#include <kernel/vfs.h>

/* --- The simulation ------------------------------------------------------------------- */
#define SIM_BM 0xc000
struct sim_drive {
    bool present, atapi, no_dma, lba48;
    u8 *data;
    u64 sectors;                        /* 512 bytes; 0 = no disc */
    u64 bad;                            /* unreadable sector, UINT64_MAX = none */
    int hang, crc_errors, lose_irqs;    /* how many more times */
    bool attention;                     /* disc changed */
    u8 key, asc;
    u32 commands[256];
};
static struct sim_channel {
    struct sim_drive drives[2];
    int selected, irq;
    irq_handler_t handler;
    void *handler_ctx;
    u8 regs[8], previous[8], status, error, bm_command, bm_status;
    u32 bm_table;
    bool level;                         /* INTRQ */
    enum { IDLE, PIO_IN, PIO_OUT, CDB, DMA_WAIT } phase;
    bool dma_write, wide;
    u64 lba;
    u32 left;                           /* sectors (ATA) or bytes (ATAPI) */
    u8 buffer[65536];
    u32 at, filled;
    struct ktimer timer;
    void (*finish)(struct sim_channel *);
} sim[2];
static u32 sim_flushes;

/* Fake physical addresses: 1 MiB windows; "high" memory is out of reach. */
static struct { u8 *base; } windows[64];
static bool high_memory;
static paddr_t sim_phys(const void *va)
{
    const u8 *base = (const u8 *)((uintptr_t)va & ~0xfffffull);
    unsigned i = 0;
    while (i < 64 && windows[i].base && windows[i].base != base) i++;
    ASSERT(i < 64);
    windows[i].base = (u8 *)base;
    return 0x1000000ull + i * 0x100000ull + ((uintptr_t)va & 0xfffff);
}
static u8 *sim_memory(u32 pa)
{
    u32 i = (pa - 0x1000000) >> 20;
    ASSERT(pa >= 0x1000000 && i < 64 && windows[i].base);
    return windows[i].base + (pa & 0xfffff);
}
static paddr_t mock_virt_to_phys(const void *va)
{
    return sim_phys(va) + (high_memory ? 1ull << 32 : 0);
}
static void *mock_dma_alloc(size_t size, paddr_t *pa)
{
    u8 *p = host_malloc(size, 65536);   /* contiguous within a window */
    memset(p, 0, size);
    *pa = sim_phys(p);
    return p;
}
static void mock_dma_free(void *va, size_t size) { (void)size; host_free(va); }

static void raise(struct sim_channel *c)
{
    struct sim_drive *d = &c->drives[c->selected];
    if (d->lose_irqs) {
        d->lose_irqs--;
        return;
    }
    c->level = true;
    c->bm_status |= 4;
    if (c->handler) c->handler(c->irq, c->handler_ctx);
}
static void fail(struct sim_channel *c, u8 error)
{
    c->status = 0x51;
    c->error = error;
    c->phase = IDLE;
    raise(c);
}
static void timer_fired(struct ktimer *t)
{
    struct sim_channel *c = container_of(t, struct sim_channel, timer);
    c->finish(c);
}
static void later(struct sim_channel *c, void (*finish)(struct sim_channel *))
{
    c->status = 0xd0;
    c->finish = finish;
    ktimer_start(&c->timer, ktime_ns() + 150 * NSEC_PER_USEC);
}
/* Copy between the PRD list and the disk (or buffer). */
static void dma_copy(struct sim_channel *c, u8 *device, u32 bytes)
{
    const struct { u32 pa; u16 bytes, flags; } *prd = (void *)sim_memory(c->bm_table);
    while (bytes) {
        u32 part = prd->bytes ? prd->bytes : 65536;
        ASSERT((prd->pa & 65535) + part <= 65536 && part <= bytes);
        if (c->dma_write) memcpy(device, sim_memory(prd->pa), part);
        else memcpy(sim_memory(prd->pa), device, part);
        device += part;
        bytes -= part;
        ASSERT(!bytes == !!(prd->flags & 0x8000));
        prd++;
    }
}
static void done_quietly(struct sim_channel *c)
{
    c->status = 0x50;
    c->phase = IDLE;
    raise(c);
}
static void next_sector(struct sim_channel *c)
{
    struct sim_drive *d = &c->drives[c->selected];
    if (c->phase == PIO_IN) {
        if (c->lba == d->bad) return fail(c, 0x40);
        memcpy(c->buffer, d->data + c->lba * 512, 512);
    }
    c->at = 0;
    c->filled = 512;
    c->status = 0x58;
    raise(c);
}
static void dma_done(struct sim_channel *c)
{
    struct sim_drive *d = &c->drives[c->selected];
    c->bm_status &= ~1;
    if (d->crc_errors) {
        d->crc_errors--;
        return fail(c, 0x84);
    }
    if (d->atapi) {
        dma_copy(c, c->buffer, c->left);
    } else {
        if (d->bad >= c->lba && d->bad < c->lba + c->left) return fail(c, 0x40);
        dma_copy(c, d->data + c->lba * 512, c->left * 512);
    }
    done_quietly(c);
}
static void identify_data(struct sim_channel *c)
{
    struct sim_drive *d = &c->drives[c->selected];
    u16 *id = (u16 *)c->buffer;
    memset(id, 0, 512);
    id[0] = d->atapi ? 0x8580 : 0x40;
    const char *model = d->atapi ? "Simulated CD-ROM" : "Simulated Disk 2";
    for (u32 i = 0; i < 40; i++) ((u8 *)&id[27])[i ^ 1] = i < strlen(model) ? (u8)model[i] : ' ';
    id[49] = 0x200 | (d->no_dma ? 0 : 0x100);
    id[53] = 6;
    id[63] = 7;
    id[88] = d->no_dma ? 0x3f : 0x203f;
    u32 small = (u32)MIN(d->sectors, 0x0fffffffull);
    id[60] = (u16)small;
    id[61] = (u16)(small >> 16);
    id[83] = d->lba48 ? 0x7400 : 0x5000;
    memcpy(&id[100], &d->sectors, 8);
    c->left = 1;
    c->at = 0;
    c->filled = 512;
    c->phase = PIO_IN;
    c->status = 0x58;
    raise(c);
}
static void sim_reset(struct sim_channel *c)
{
    ktimer_cancel(&c->timer);
    c->phase = IDLE;
    c->status = 0x50;
    c->regs[2] = c->regs[3] = 1;
    c->regs[4] = c->drives[0].atapi ? 0x14 : 0;         /* only drives of one kind */
    c->regs[5] = c->drives[0].atapi ? 0xeb : 0;
    c->regs[6] = 0;
    c->selected = 0;
}
static void sim_command(struct sim_channel *c, u8 command)
{
    struct sim_drive *d = &c->drives[c->selected];
    if (!d->present) return;
    d->commands[command]++;
    ASSERT(c->phase == IDLE && !(c->status & 0x88));
    if (d->hang) {
        d->hang--;
        c->status = 0xd0;
        return;
    }
    bool wide = command == 0x24 || command == 0x25 || command == 0x34 || command == 0x35;
    u32 count = c->regs[2] | (wide ? c->previous[2] << 8 : 0);
    c->left = count ? count : wide ? 65536 : 256;
    c->lba = c->regs[3] | c->regs[4] << 8 | (u32)c->regs[5] << 16;
    if (wide) c->lba |= (u64)c->previous[3] << 24 | (u64)c->previous[4] << 32;
    else c->lba |= (u64)(c->regs[6] & 15) << 24;
    if (d->atapi) {
        if (command == 0xa1) return later(c, identify_data);
        if (command != 0xa0) return fail(c, 0x04);
        c->phase = CDB;
        c->at = 0;
        c->filled = 12;
        c->status = 0x58;
        return;
    }
    switch (command) {
    case 0xec: return later(c, identify_data);
    case 0xe7: case 0xea:
        sim_flushes++;
        return later(c, done_quietly);
    case 0x20: case 0x24: case 0x30: case 0x34: case 0xc8: case 0xca: case 0x25: case 0x35:
        ASSERT(!wide || d->lba48);
        if (c->lba + c->left > d->sectors) return fail(c, 0x10);
        if (command == 0x20 || command == 0x24) {
            c->phase = PIO_IN;
            return later(c, next_sector);
        }
        if (command == 0x30 || command == 0x34) {
            c->phase = PIO_OUT;
            c->at = 0;
            c->filled = 512;
            c->status = 0x58;           /* no interrupt before the first sector */
            return;
        }
        c->phase = DMA_WAIT;
        c->dma_write = command == 0xca || command == 0x35;
        c->status = 0x58;
        return;
    default: return fail(c, 0x04);
    }
}
static void check_condition(struct sim_channel *c, u8 key, u8 asc)
{
    struct sim_drive *d = &c->drives[c->selected];
    d->key = key;
    d->asc = asc;
    fail(c, (u8)(key << 4));
}
static void packet_data(struct sim_channel *c)  /* the next piece of PIO data */
{
    if (!c->left) return done_quietly(c);
    u32 limit = c->regs[4] | (u32)c->regs[5] << 8, part = MIN(c->left, limit);
    c->filled = c->at + part;
    c->regs[4] = (u8)part;
    c->regs[5] = (u8)(part >> 8);
    c->status = 0x58;
    raise(c);
}
static void run_packet(struct sim_channel *c)
{
    struct sim_drive *d = &c->drives[c->selected];
    u8 cdb[12];
    memcpy(cdb, c->buffer, 12);
    c->left = c->at = 0;
    c->phase = PIO_IN;
    memset(c->buffer, 0, sizeof(c->buffer));
    if (cdb[0] == 0x03) {
        c->buffer[0] = 0x70;
        c->buffer[2] = d->key;
        c->buffer[12] = d->asc;
        c->left = 18;
        d->key = d->asc = 0;
        return later(c, packet_data);
    }
    if (d->attention) {
        d->attention = false;
        return check_condition(c, 6, 0x28);
    }
    if (!d->sectors) return check_condition(c, 2, 0x3a);
    if (cdb[0] == 0x00) return later(c, packet_data);
    if (cdb[0] == 0x25) {
        u32 last = (u32)(d->sectors / 4 - 1);
        c->buffer[0] = (u8)(last >> 24), c->buffer[1] = (u8)(last >> 16);
        c->buffer[2] = (u8)(last >> 8), c->buffer[3] = (u8)last, c->buffer[6] = 8;
        c->left = 8;
        return later(c, packet_data);
    }
    ASSERT(cdb[0] == 0xa8);
    u32 lba = (u32)cdb[2] << 24 | cdb[3] << 16 | cdb[4] << 8 | cdb[5], count = cdb[8] << 8 | cdb[9];
    if (d->bad / 4 >= lba && d->bad / 4 < lba + count) return check_condition(c, 3, 0x11);
    ASSERT((lba + count) * 4ull <= d->sectors);
    memcpy(c->buffer, d->data + lba * 2048ul, count * 2048ul);
    c->left = count * 2048;
    if (c->regs[1] & 1) {
        c->phase = DMA_WAIT;
        c->dma_write = false;
        c->status = 0x58;
    } else {
        later(c, packet_data);
    }
}
static u16 sim_data_in(struct sim_channel *c)
{
    struct sim_drive *d = &c->drives[c->selected];
    ASSERT(c->phase == PIO_IN && (c->status & 8) && c->at + 2 <= c->filled);
    u16 v;
    memcpy(&v, c->buffer + c->at, 2);
    c->at += 2;
    if (c->at < c->filled) return v;
    if (d->atapi && c->regs[7] != 0xa1) {
        c->left -= c->filled - (c->at - (c->regs[4] | (u32)c->regs[5] << 8));
        c->regs[4] = 0x00;
        c->regs[5] = 0xf8;
        later(c, packet_data);
    } else if (--c->left) {
        c->lba++;
        later(c, next_sector);
    } else {
        c->status = 0x50;
        c->phase = IDLE;
    }
    return v;
}
static void sim_data_out(struct sim_channel *c, u16 v)
{
    struct sim_drive *d = &c->drives[c->selected];
    ASSERT((c->status & 8) && c->at + 2 <= c->filled);
    memcpy(c->buffer + c->at, &v, 2);
    c->at += 2;
    if (c->at < c->filled) return;
    if (c->phase == CDB) return run_packet(c);
    ASSERT(c->phase == PIO_OUT);
    memcpy(d->data + c->lba++ * 512, c->buffer, 512);
    later(c, --c->left ? next_sector : done_quietly);
}

static struct sim_channel *decode(u16 port, int *reg)
{
    if (port >= SIM_BM && port < SIM_BM + 16) return *reg = 16 + port % 8, &sim[port % 16 / 8];
    if (port == 0x3f6 || port == 0x376) return *reg = 8, &sim[port == 0x376];
    if ((port & ~7) == 0x1f0 || (port & ~7) == 0x170) return *reg = port & 7, &sim[(port & ~7) == 0x170];
    panic("access to port %x", port);
}
static u8 inb(u16 port)
{
    int reg;
    struct sim_channel *c = decode(port, &reg);
    if (reg == 16) return c->bm_command;
    if (reg == 18) return c->bm_status;
    if (!c->drives[0].present && !c->drives[1].present) return 0xff;
    if (!c->drives[c->selected].present) return 0;
    if (reg == 7) c->level = false;
    if (reg == 7 || reg == 8) return c->status;
    return reg == 1 ? c->error : c->regs[reg];
}
static void outb(u16 port, u8 v)
{
    int reg;
    struct sim_channel *c = decode(port, &reg);
    if (reg == 18) {
        c->bm_status = (u8)((c->bm_status & ~(v & 6) & ~0x60) | (v & 0x60));
    } else if (reg == 16) {
        bool start = (v & 1) && !(c->bm_command & 1);
        c->bm_command = v;
        if (!start) return;
        c->bm_status |= 1;
        if (c->phase != DMA_WAIT) return;
        ASSERT(c->dma_write == !(v & 8));
        later(c, dma_done);
        c->status = 0x58;               /* like QEMU: not busy, still active */
    } else if (reg == 8) {
        if (v & 4) sim_reset(c);
    } else if (reg == 6) {
        c->regs[6] = v;
        c->selected = v >> 4 & 1;
    } else if (reg == 7) {
        c->regs[7] = v;
        /* The registers of both drives receive every value. */
        sim_command(c, v);
    } else {
        c->previous[reg] = c->regs[reg];
        c->regs[reg] = v;
    }
}
static void outl(u16 port, u32 v)
{
    int reg;
    struct sim_channel *c = decode(port, &reg);
    ASSERT(reg == 20);
    c->bm_table = v;
}
static u16 inw(u16 port) { int reg; return sim_data_in(decode(port, &reg)); }
static void insw(u16 port, void *buf, size_t n)
{
    int reg;
    struct sim_channel *c = decode(port, &reg);
    for (size_t i = 0; i < n; i++) ((u16 *)buf)[i] = sim_data_in(c);
}
static void outsw(u16 port, const void *buf, size_t n)
{
    int reg;
    struct sim_channel *c = decode(port, &reg);
    for (size_t i = 0; i < n; i++) sim_data_out(c, ((const u16 *)buf)[i]);
}

/* The rest of the kernel. */
int irq_request(int irq, irq_handler_t handler, void *ctx, const char *name)
{
    struct sim_channel *c = &sim[irq == 15];
    ASSERT((irq == 14 || irq == 15) && !c->handler);
    c->irq = irq;
    c->handler = handler;
    c->handler_ctx = ctx;
    return 0;
}
void irq_free(int irq, void *ctx) { sim[irq == 15].handler = NULL; }
void pci_enable(struct pci_device *d, u16 bits) {}
static struct pci_driver *registered;
int pci_register_driver(struct pci_driver *driver) { registered = driver; return 0; }
bool cmdline_value(const char *key, char *buf, size_t size) { return false; }
int devfs_register(const char *name, u32 mode, const struct file_ops *fops, void *priv) { return 0; }
void devfs_unregister(const char *name) {}
int sysinfo_register(int what, sysinfo_fn fn) { return 0; }

#undef LOG_CHANNEL
#define virt_to_phys mock_virt_to_phys
#define dma_alloc mock_dma_alloc
#define dma_free mock_dma_free
#include "../../../kernel/drivers/block/ata.c"

/* --- Tests --------------------------------------------------------------------------------- */
#define DISK_SECTORS 8192u
static u8 *buf_a, *buf_b;
static struct block_device *hda, *hdb, *hdc;

static u8 pattern(u64 sector, u32 i, u32 salt) { return (u8)(sector * 7 + i * 3 + (i >> 8) + salt); }
static void fill(u8 *buf, u64 lba, u32 count, u32 salt)
{
    for (u32 s = 0; s < count; s++)
        for (u32 i = 0; i < 512; i++) buf[s * 512 + i] = pattern(lba + s, i, salt);
}
static bool same(const u8 *buf, u64 lba, u32 count, u32 salt)
{
    for (u32 s = 0; s < count; s++)
        for (u32 i = 0; i < 512; i++)
            if (buf[s * 512 + i] != pattern(lba + s, i, salt)) return false;
    return true;
}
/* hda: a normal disk; hdb: large, no DMA; hdc: CD-ROM */
static void start(void)
{
    if (hda) return;
    for (int i = 0; i < 2; i++) {
        ktimer_init(&sim[i].timer, timer_fired);
        for (int k = 0; k < 2; k++) sim[i].drives[k].bad = UINT64_MAX;
    }
    sim[0].drives[0] = (struct sim_drive){.present = true, .lba48 = true, .sectors = DISK_SECTORS,
                                          .bad = UINT64_MAX};
    sim[0].drives[1] = (struct sim_drive){.present = true, .no_dma = true, .sectors = DISK_SECTORS,
                                          .bad = UINT64_MAX};
    sim[1].drives[0] = (struct sim_drive){.present = true, .atapi = true, .sectors = DISK_SECTORS,
                                          .bad = UINT64_MAX, .attention = true};
    for (int i = 0; i < 3; i++) {
        struct sim_drive *d = &sim[i / 2].drives[i % 2];
        d->data = host_malloc(DISK_SECTORS * 512ul, 4096);
        fill(d->data, 0, DISK_SECTORS, (u32)i);
        d->data[510] = 0;               /* no partition table */
    }
    buf_a = host_malloc(1 << 20, 1 << 20);
    buf_b = host_malloc(1 << 20, 1 << 20);
    static struct pci_device pdev = {.class_code = 1, .subclass = 1, .prog_if = 0x80,
                                     .bar[4] = {.base = SIM_BM, .size = 16, .io = true}};
    __pci_init_ata_driver();
    ASSERT(registered && registered->probe(&pdev, registered->ids) == 0);
    hda = blk_find("hda");
    hdb = blk_find("hdb");
    hdc = blk_find("hdc");
}

KTEST(ata_detection)
{
    start();
    KEXPECT(hda && hdb && hdc && !blk_find("hdd"));
    KEXPECT(!strcmp(hda->model, "Simulated Disk 2"));
    KEXPECT(!strcmp(hdc->model, "Simulated CD-ROM"));
    KEXPECT(hda->sectors == DISK_SECTORS && hdc->sectors == DISK_SECTORS);
    KEXPECT(hdc->flags == (BLK_READONLY | BLK_REMOVABLE));
    KEXPECT(((struct ata_drive *)hda->priv)->dma && !((struct ata_drive *)hdb->priv)->dma);
}
static void read_and_write(struct block_device *bd, u32 salt)
{
    static const u32 sizes[] = {1, 7, 8, 128, 255, 256, 700};
    for (u32 i = 0; i < ARRAY_SIZE(sizes); i++) {
        u32 n = sizes[i], lba = 100 + i * 731;
        KEXPECT_EQ(blk_read(bd, lba, n, buf_a + 16 * i), 0);    /* crosses 64 KiB */
        KEXPECT(same(buf_a + 16 * i, lba, n, salt));
        fill(buf_a, lba, n, 99);
        KEXPECT_EQ(blk_write(bd, lba, n, buf_a), 0);
        KEXPECT_EQ(blk_read(bd, lba, n, buf_b), 0);
        KEXPECT(same(buf_b, lba, n, 99));
        fill(buf_a, lba, n, salt);
        KEXPECT_EQ(blk_write(bd, lba, n, buf_a), 0);
    }
}
KTEST(ata_transfers)
{
    start();
    u32 dma = sim[0].drives[0].commands[0xc8];
    read_and_write(hda, 0);
    KEXPECT(sim[0].drives[0].commands[0xc8] > dma && !sim[0].drives[0].commands[0x20]);
    read_and_write(hdb, 1);
    KEXPECT(sim[0].drives[1].commands[0x20] && !sim[0].drives[1].commands[0xc8]);
    high_memory = true;                 /* through the bounce buffer */
    read_and_write(hda, 0);
    high_memory = false;
    KEXPECT(!sim[0].drives[0].commands[0x20]);
    sim_flushes = 0;
    KEXPECT_EQ(blk_flush(hda), 0);
    KEXPECT_EQ(sim_flushes, 1);
}
KTEST(ata_large_disk)
{
    start();
    struct sim_drive *d = &sim[0].drives[0];
    u8 *data = d->data;
    u64 far = 0x123456789ull;
    d->sectors = hda->sectors = far + 64;
    d->data = data - far * 512;         /* only these sectors exist */
    u32 before = d->commands[0x25];
    KEXPECT_EQ(blk_read(hda, far, 64, buf_a), 0);
    KEXPECT(same(buf_a, 0, 64, 0) || buf_a[510] == 0);
    KEXPECT_EQ(d->commands[0x25], before + 1);
    d->data = data;
    d->sectors = hda->sectors = DISK_SECTORS;
}
KTEST(ata_errors)
{
    start();
    struct ata_drive *a = hda->priv;
    struct sim_drive *d = &sim[0].drives[0];
    /* A bad sector is reported and does not disturb its neighbours or DMA. */
    d->bad = 500;
    KEXPECT_EQ(blk_read(hda, 498, 4, buf_a), -EIO);
    KEXPECT_EQ(blk_read(hda, 496, 4, buf_a), 0);
    KEXPECT(same(buf_a, 496, 4, 0) && a->dma);
    d->bad = UINT64_MAX;
    /* The drive hangs once: reset and retry. */
    d->hang = 1;
    KEXPECT_EQ(blk_read(hda, 10, 8, buf_a), 0);
    KEXPECT(same(buf_a, 10, 8, 0) && a->dma);
    /* Lost interrupts: the transfer itself was fine. */
    d->lose_irqs = 1;
    KEXPECT_EQ(blk_read(hda, 20, 8, buf_a), 0);
    KEXPECT(same(buf_a, 20, 8, 0) && !a->ch->polling);
    d->lose_irqs = 1000000;
    for (int i = 0; i < 5; i++) {
        KEXPECT_EQ(blk_read(hda, 30, 8, buf_a), 0);
        KEXPECT(same(buf_a, 30, 8, 0));
    }
    KEXPECT(a->ch->polling && a->dma);
    d->lose_irqs = 0;
    /* Interface errors: DMA is given up, the data still arrives. */
    d->crc_errors = 1000;
    KEXPECT_EQ(blk_read(hda, 40, 8, buf_a), 0);
    KEXPECT(same(buf_a, 40, 8, 0) && !a->dma);
    read_and_write(hda, 0);
    /* Dead: an error, not an endless wait. */
    d->hang = 1000;
    KEXPECT_EQ(blk_write(hda, 50, 8, buf_a), -EIO);
    KEXPECT_EQ(blk_flush(hda), -EIO);
    d->hang = 0;
    KEXPECT_EQ(blk_read(hda, 60, 8, buf_a), 0);
}
KTEST(ata_cdrom)
{
    start();
    struct ata_drive *a = hdc->priv;
    struct sim_drive *d = &sim[1].drives[0];
    for (int mode = 0; mode < 2; mode++) {
        for (u32 lba = 90; lba < 95; lba++)
            for (u32 n = 1; n < 300; n += 37) {
                KEXPECT_EQ(blk_read(hdc, lba, n, buf_a), 0);
                KEXPECT(same(buf_a, lba, n, 2));
            }
        KEXPECT_EQ(blk_write(hdc, 0, 4, buf_a), -EROFS);
        d->bad = 1002;
        KEXPECT_EQ(blk_read(hdc, 1000, 4, buf_a), -EIO);
        KEXPECT_EQ(blk_read(hdc, 1004, 4, buf_a), 0);
        d->bad = UINT64_MAX;
        KEXPECT(a->dma == !mode);
        a->dma = false;                 /* once more with programmed I/O */
    }
    /* The disc is taken out and replaced by a shorter one. */
    d->sectors = 0;
    host_run_for(5 * NSEC_PER_SEC);
    KEXPECT_EQ(hdc->sectors, 0);
    KEXPECT(blk_read(hdc, 0, 4, buf_a) != 0);
    d->sectors = 4000;
    d->attention = true;
    host_run_for(5 * NSEC_PER_SEC);
    KEXPECT_EQ(hdc->sectors, 4000);
    KEXPECT_EQ(blk_read(hdc, 100, 8, buf_a), 0);
    KEXPECT(same(buf_a, 100, 8, 2));
}
