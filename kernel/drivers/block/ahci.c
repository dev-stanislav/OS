/* SATA disks behind an AHCI controller: one command at a time per port,
 * interrupt driven, 28 and 48-bit addressing. */
#define LOG_CHANNEL "ahci"
#include <arch/io.h>
#include <kernel/blk.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/pci.h>
#include <kernel/string.h>
#include <kernel/time.h>

/* Controller registers */
#define HBA_CAP 0x00
#define HBA_GHC 0x04
#define HBA_IS 0x08
#define HBA_PI 0x0c
#define HBA_CAP2 0x24
#define HBA_BOHC 0x28
#define CAP_64BIT BIT(31)
#define GHC_RESET BIT(0)
#define GHC_INTERRUPTS BIT(1)
#define GHC_AHCI BIT(31)
#define CAP2_HANDOFF BIT(0)

/* Port registers, at 0x100 + 0x80 * port */
#define PORT_CLB 0x00
#define PORT_FB 0x08
#define PORT_IS 0x10
#define PORT_IE 0x14
#define PORT_CMD 0x18
#define PORT_TFD 0x20
#define PORT_SIG 0x24
#define PORT_SSTS 0x28
#define PORT_SCTL 0x2c
#define PORT_SERR 0x30
#define PORT_CI 0x38
#define CMD_START BIT(0)
#define CMD_SPIN_UP BIT(1)
#define CMD_POWER_ON BIT(2)
#define CMD_FIS_ENABLE BIT(4)
#define CMD_FIS_RUNNING BIT(14)
#define CMD_LIST_RUNNING BIT(15)
#define TFD_ERROR 0x01
#define TFD_DRQ 0x08
#define TFD_BUSY 0x80
#define IS_ERRORS 0x7d000000u           /* task file, host bus, interface errors */
#define SIGNATURE_ATA 0x00000101u

#define ATA_READ_DMA 0xc8
#define ATA_READ_DMA_EXT 0x25
#define ATA_WRITE_DMA 0xca
#define ATA_WRITE_DMA_EXT 0x35
#define ATA_FLUSH 0xe7
#define ATA_FLUSH_EXT 0xea
#define ATA_IDENTIFY 0xec

#define MAX_SECTORS 2048u               /* 1 MiB: one PRD entry covers 4 MiB */
#define BOUNCE_SECTORS 128u
#define COMMAND_TIMEOUT (15 * NSEC_PER_SEC)

struct command_header {
    u16 flags;                          /* FIS length in dwords | write */
    u16 prd_count;
    volatile u32 transferred;
    u32 table_lo, table_hi;
    u32 reserved[4];
};
struct prd {
    u32 lo, hi, reserved;
    u32 bytes;                          /* minus one */
};
/* One page per port shared with the controller. */
struct port_memory {
    struct command_header headers[32];  /* 1 KiB aligned */
    u8 received[256];                   /* 256 bytes aligned */
    u8 fis[64], atapi[16], reserved[48];        /* command table, 128 aligned */
    struct prd prd[1];
};

struct ahci_port {
    struct block_device bd;
    struct ahci *hba;
    u8 *regs;
    unsigned index;
    struct port_memory *mem;
    paddr_t mem_pa;
    u8 *bounce;                         /* for buffers the DMA cannot reach */
    paddr_t bounce_pa;
    struct waitq wait;
    volatile bool done;
    volatile u32 error;
    bool lba48, dead;
};
struct ahci {
    u8 *regs;
    bool dma64;
    struct ahci_port *ports[32];
};

static u32 rd(const u8 *regs, u32 off) { return mmio_read32(regs + off); }
static void wr(u8 *regs, u32 off, u32 v) { mmio_write32(regs + off, v); }
static bool wait_clear(const u8 *regs, u32 off, u32 bits, u32 timeout_ms)
{
    for (u32 i = 0; rd(regs, off) & bits; i++) {
        if (i >= timeout_ms) return false;
        msleep(1);
    }
    return true;
}

/* --- Port engine ----------------------------------------------------------------- */
static bool port_stop(struct ahci_port *p)
{
    wr(p->regs, PORT_CMD, rd(p->regs, PORT_CMD) & ~CMD_START);
    if (!wait_clear(p->regs, PORT_CMD, CMD_LIST_RUNNING, 500)) return false;
    wr(p->regs, PORT_CMD, rd(p->regs, PORT_CMD) & ~CMD_FIS_ENABLE);
    return wait_clear(p->regs, PORT_CMD, CMD_FIS_RUNNING, 500);
}
static bool port_start(struct ahci_port *p)
{
    wr(p->regs, PORT_SERR, 0xffffffffu);
    wr(p->regs, PORT_IS, 0xffffffffu);
    wr(p->regs, PORT_CMD, rd(p->regs, PORT_CMD) | CMD_FIS_ENABLE);
    if (!wait_clear(p->regs, PORT_TFD, TFD_BUSY | TFD_DRQ, 10000)) return false;
    wr(p->regs, PORT_CMD, rd(p->regs, PORT_CMD) | CMD_START);
    return true;
}
static bool link_up(const struct ahci_port *p) { return (rd(p->regs, PORT_SSTS) & 0xf) == 3; }

/* After an error the command list must be stopped; a device that stays busy
 * also needs a reset of the link. */
static void port_recover(struct ahci_port *p)
{
    bool stopped = port_stop(p);
    if (!stopped || (rd(p->regs, PORT_TFD) & (TFD_BUSY | TFD_DRQ))) {
        u32 control = rd(p->regs, PORT_SCTL) & ~0xfu;
        wr(p->regs, PORT_SCTL, control | 1);
        msleep(2);
        wr(p->regs, PORT_SCTL, control);
        for (int i = 0; i < 1000 && !link_up(p); i++) msleep(1);
    }
    if (!link_up(p) || !port_start(p)) {
        p->dead = true;
        kerr("%s: device lost", p->bd.name);
    }
}

static bool ahci_irq(int irq, void *ctx)
{
    struct ahci *hba = ctx;
    u32 pending = rd(hba->regs, HBA_IS);
    if (!pending || pending == 0xffffffffu) return false;
    for (u32 left = pending; left; left &= left - 1) {
        unsigned i = (unsigned)__builtin_ctz(left);
        struct ahci_port *p = hba->ports[i];
        u8 *regs = hba->regs + 0x100 + 0x80 * i;
        u32 status = rd(regs, PORT_IS);
        wr(regs, PORT_IS, status);
        if (!p) continue;
        if (status & IS_ERRORS) p->error = status;
        if ((status & IS_ERRORS) || !(rd(regs, PORT_CI) & 1)) {
            p->done = true;
            waitq_wake_all(&p->wait);
        }
    }
    wr(hba->regs, HBA_IS, pending);
    return true;
}

/* Runs one ATA command.  `pa` must be reachable by the controller. */
static int execute(struct ahci_port *p, u8 command, u64 lba, u32 count, paddr_t pa, u32 bytes,
                   bool write)
{
    if (p->dead) return -EIO;
    struct port_memory *mem = p->mem;
    memset(mem->fis, 0, sizeof(mem->fis));
    u8 *fis = mem->fis;
    fis[0] = 0x27;                      /* host to device */
    fis[1] = 0x80;                      /* a command, not device control */
    fis[2] = command;
    fis[4] = (u8)lba, fis[5] = (u8)(lba >> 8), fis[6] = (u8)(lba >> 16);
    fis[7] = 0x40;                      /* LBA mode */
    if (p->lba48) fis[8] = (u8)(lba >> 24), fis[9] = (u8)(lba >> 32), fis[10] = (u8)(lba >> 40);
    else fis[7] |= lba >> 24 & 15;
    fis[12] = (u8)count, fis[13] = (u8)(count >> 8);
    mem->prd[0] = (struct prd){(u32)pa, (u32)(pa >> 32), 0, bytes - 1};
    struct command_header *h = &mem->headers[0];
    h->flags = 5 | (write ? BIT(6) : 0);
    h->prd_count = bytes ? 1 : 0;
    h->transferred = 0;
    p->done = false;
    p->error = 0;
    wmb();
    wr(p->regs, PORT_CI, 1);
    int error = wait_event_timeout_nointr(&p->wait, p->done, COMMAND_TIMEOUT);
    /* The interrupt may have been lost, but not the result. */
    if (error && !(rd(p->regs, PORT_CI) & 1)) error = 0;
    if (!error && (p->error || (rd(p->regs, PORT_TFD) & TFD_ERROR))) error = -EIO;
    if (!error && h->transferred != bytes) error = -EIO;
    if (error) {
        kwarn("%s: command %02x at %llu failed: status %08x, task file %02x", p->bd.name, command,
              (unsigned long long)lba, p->error, rd(p->regs, PORT_TFD));
        port_recover(p);
        error = -EIO;
    }
    return error;
}

/* --- Block interface ----------------------------------------------------------------- */
static int transfer(struct ahci_port *p, u64 lba, u32 count, u8 *buf, bool write)
{
    u8 command = p->lba48 ? (write ? ATA_WRITE_DMA_EXT : ATA_READ_DMA_EXT)
                          : (write ? ATA_WRITE_DMA : ATA_READ_DMA);
    if (lba >= p->bd.sectors || count > p->bd.sectors - lba) return -EINVAL;
    while (count) {
        paddr_t pa = virt_to_phys(buf);
        u32 part = MIN(count, p->bd.max_sectors);
        bool direct = p->hba->dma64 || pa + part * 512ull <= 1ull << 32;
        if (!direct) {
            part = MIN(part, BOUNCE_SECTORS);
            pa = p->bounce_pa;
            if (write) memcpy(p->bounce, buf, part * 512);
        }
        int error = execute(p, command, lba, part, pa, part * 512, write);
        if (error) error = execute(p, command, lba, part, pa, part * 512, write);       /* once more */
        if (error) return error;
        if (!direct && !write) memcpy(buf, p->bounce, part * 512);
        buf += part * 512, lba += part, count -= part;
    }
    return 0;
}
static int ahci_read(struct block_device *bd, u64 lba, u32 count, void *buf)
{
    return transfer(bd->priv, lba, count, buf, false);
}
static int ahci_write(struct block_device *bd, u64 lba, u32 count, const void *buf)
{
    return transfer(bd->priv, lba, count, (u8 *)buf, true);
}
static int ahci_flush(struct block_device *bd)
{
    struct ahci_port *p = bd->priv;
    return execute(p, p->lba48 ? ATA_FLUSH_EXT : ATA_FLUSH, 0, 0, 0, 0, false);
}
static const struct block_ops ahci_ops = {.read = ahci_read, .write = ahci_write, .flush = ahci_flush};

/* --- Discovery ------------------------------------------------------------------------- */
static int identify(struct ahci_port *p)
{
    int error = execute(p, ATA_IDENTIFY, 0, 0, p->bounce_pa, 512, false);
    if (error) return error;
    const u16 *id = (const u16 *)p->bounce;
    p->lba48 = id[83] & BIT(10);
    p->bd.sectors = id[60] | (u32)id[61] << 16;
    if (p->lba48) p->bd.sectors = id[100] | (u64)id[101] << 16 | (u64)id[102] << 32 | (u64)id[103] << 48;
    if ((id[106] & 0xd000) == 0x5000) { /* long logical sectors */
        kwarn("port %u: unsupported sector size", p->index);
        return -EOPNOTSUPP;
    }
    if (!p->bd.sectors) return -EIO;
    size_t n = 0;
    for (int i = 27; i < 47; i++) {     /* two characters per word, swapped */
        p->bd.model[n++] = (char)(id[i] >> 8);
        p->bd.model[n++] = (char)id[i];
    }
    while (n && (p->bd.model[n - 1] == ' ' || !p->bd.model[n - 1])) n--;
    p->bd.model[n] = 0;
    p->bd.max_sectors = p->lba48 ? MAX_SECTORS : 256;
    return 0;
}
static void port_free(struct ahci_port *p)
{
    p->hba->ports[p->index] = NULL;
    wr(p->regs, PORT_IE, 0);
    /* Memory the controller might still write to is not reused. */
    if (port_stop(p)) {
        if (p->bounce) dma_free(p->bounce, BOUNCE_SECTORS * 512);
        if (p->mem) dma_free(p->mem, sizeof(*p->mem));
    }
    kfree(p);
}
static int port_probe(struct ahci *hba, unsigned index)
{
    struct ahci_port *p = kzalloc(sizeof(*p));
    if (!p) return -ENOMEM;
    p->hba = hba, p->index = index;
    p->regs = hba->regs + 0x100 + 0x80 * index;
    waitq_init(&p->wait);
    int error = -ENODEV;
    if (!link_up(p)) goto fail;
    error = -EIO;
    if (!port_stop(p)) goto fail;
    error = -ENOMEM;
    p->mem = dma_alloc(sizeof(*p->mem), &p->mem_pa);
    p->bounce = dma_alloc(BOUNCE_SECTORS * 512, &p->bounce_pa);
    if (!p->mem || !p->bounce) goto fail;
    paddr_t table = p->mem_pa + offsetof(struct port_memory, fis);
    p->mem->headers[0].table_lo = (u32)table;
    p->mem->headers[0].table_hi = (u32)(table >> 32);
    wr(p->regs, PORT_CLB, (u32)p->mem_pa);
    wr(p->regs, PORT_CLB + 4, (u32)(p->mem_pa >> 32));
    paddr_t received = p->mem_pa + offsetof(struct port_memory, received);
    wr(p->regs, PORT_FB, (u32)received);
    wr(p->regs, PORT_FB + 4, (u32)(received >> 32));
    error = -EIO;
    if (!port_start(p)) goto fail;
    error = -ENODEV;
    if (rd(p->regs, PORT_SIG) != SIGNATURE_ATA) goto fail;      /* optical drive, port multiplier */
    hba->ports[index] = p;
    wr(p->regs, PORT_IE, IS_ERRORS | 0x0f);
    if ((error = identify(p))) goto fail;

    p->bd.driver = "ahci";
    p->bd.sector_size = 512;
    p->bd.ops = &ahci_ops;
    p->bd.priv = p;
    blk_alloc_name("sd", p->bd.name, sizeof(p->bd.name));
    kinfo("%s: %s, %llu MiB", p->bd.name, p->bd.model, (unsigned long long)(p->bd.sectors >> 11));
    if ((error = blk_register(&p->bd))) goto fail;
    return 0;
fail:
    port_free(p);
    return error;
}
static void bios_handoff(struct ahci *hba)
{
    if (!(rd(hba->regs, HBA_CAP2) & CAP2_HANDOFF)) return;
    wr(hba->regs, HBA_BOHC, rd(hba->regs, HBA_BOHC) | BIT(1));  /* we want it */
    for (int i = 0; i < 2000 && (rd(hba->regs, HBA_BOHC) & BIT(0)); i++) msleep(1);
}
static int ahci_probe(struct pci_device *pdev, const struct pci_id *id)
{
    struct ahci *hba = kzalloc(sizeof(*hba));
    if (!hba) return -ENOMEM;
    int error = -ENODEV;
    bool irq = false;
    pci_enable(pdev, PCI_CMD_MEMORY | PCI_CMD_MASTER);
    hba->regs = pci_iomap(pdev, 5, IOMAP_UC);
    if (!hba->regs || pdev->bar[5].size < 0x180) goto fail;
    bios_handoff(hba);
    wr(hba->regs, HBA_GHC, GHC_AHCI);
    wr(hba->regs, HBA_GHC, GHC_AHCI | GHC_RESET);
    error = -EIO;
    if (!wait_clear(hba->regs, HBA_GHC, GHC_RESET, 1000)) goto fail;
    wr(hba->regs, HBA_GHC, GHC_AHCI);
    hba->dma64 = rd(hba->regs, HBA_CAP) & CAP_64BIT;
    error = irq_request(pdev->irq, ahci_irq, hba, "ahci");
    if (error) goto fail;
    irq = true;
    wr(hba->regs, HBA_IS, 0xffffffffu);
    wr(hba->regs, HBA_GHC, GHC_AHCI | GHC_INTERRUPTS);
    u32 implemented = rd(hba->regs, HBA_PI);
    for (unsigned i = 0; i < 32; i++)
        if (0x100 + 0x80 * (i + 1) > pdev->bar[5].size) implemented &= ~BIT(i);
    for (unsigned i = 0; i < 32; i++) {
        u8 *port = hba->regs + 0x100 + 0x80 * i;
        if (implemented & BIT(i))
            wr(port, PORT_CMD, rd(port, PORT_CMD) | CMD_SPIN_UP | CMD_POWER_ON);
    }
    msleep(50);                         /* all links are negotiated meanwhile */
    unsigned disks = 0;
    for (unsigned i = 0; i < 32; i++) {
        if (!(implemented & BIT(i))) continue;
        int result = port_probe(hba, i);
        if (!result) disks++;
        else if (result != -ENODEV) kwarn("port %u: error %d", i, -result);
    }
    if (!disks) kinfo("no disks");
    pdev->priv = hba;
    return 0;
fail:
    if (irq) irq_free(pdev->irq, hba);
    if (hba->regs) iounmap(hba->regs);
    kfree(hba);
    return error;
}
static const struct pci_id ahci_ids[] = {PCI_CLASS(0x01, 0x06, 0x01), PCI_ID_END};
static struct pci_driver ahci_driver = {.name = "ahci", .ids = ahci_ids, .probe = ahci_probe};
PCI_DRIVER(ahci_driver);
