/* PCI IDE controllers (PIIX and everything compatible): ATA disks and ATAPI
 * CD-ROM drives as hda ... hdd.
 *
 * Data moves by bus-master DMA with completion interrupts.  Whatever goes
 * wrong - a lost interrupt, a timeout, a CRC error - leads to a reset and
 * another attempt; after repeated DMA failures a drive continues with
 * programmed I/O.  One mutex per channel: its two drives share all registers. */
#define LOG_CHANNEL "ata"

#include <arch/io.h>
#include <kernel/blk.h>
#include <kernel/init.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/mm.h>
#include <kernel/pci.h>
#include <kernel/sched.h>
#include <kernel/string.h>
#include <kernel/time.h>

/* Registers, relative to the command block */
enum { REG_DATA, REG_ERROR, REG_COUNT, REG_LBA0, REG_LBA1, REG_LBA2, REG_DEVICE, REG_STATUS };
#define ST_ERR 0x01
#define ST_DRQ 0x08
#define ST_DF 0x20
#define ST_BSY 0x80
#define ERR_IDNF 0x10
#define ERR_UNC 0x40
#define CTL_RESET 0x04

/* Bus master registers */
enum { BM_COMMAND = 0, BM_STATUS = 2, BM_TABLE = 4 };
#define BM_START 1
#define BM_TO_MEMORY 8
#define BMS_ERROR 2
#define BMS_IRQ 4
#define BMS_CAPABLE 0x60                /* set by the firmware, keep */

#define CMD_READ 0x20
#define CMD_READ_EXT 0x24
#define CMD_READ_DMA 0xc8
#define CMD_READ_DMA_EXT 0x25
#define CMD_WRITE 0x30
#define CMD_WRITE_EXT 0x34
#define CMD_WRITE_DMA 0xca
#define CMD_WRITE_DMA_EXT 0x35
#define CMD_FLUSH 0xe7
#define CMD_FLUSH_EXT 0xea
#define CMD_IDENTIFY 0xec
#define CMD_IDENTIFY_PACKET 0xa1
#define CMD_PACKET 0xa0

#define LBA28_LIMIT 0x0fffffffull
#define MAX_SECTORS 256u                /* 128 KiB per command */
#define BOUNCE_SIZE 65536u
#define CD_SECTOR 2048u
#define TIMEOUT (10 * NSEC_PER_SEC)
#define FLUSH_TIMEOUT (30 * NSEC_PER_SEC)

struct prd { u32 address; u16 bytes, flags; };  /* bytes 0 = 64 KiB */
#define PRD_END 0x8000
#define PRDS (PAGE_SIZE / sizeof(struct prd))

struct ata_channel;
struct ata_drive {
    struct block_device bd;
    struct ata_channel *ch;
    u8 slave;
    bool present, atapi, lba48, dma;
    u32 dma_failures;
    u8 *sector;                         /* ATAPI: for parts of a CD sector */
};
struct ata_channel {
    u16 io, ctl, bm;                    /* bm 0 = no bus master */
    int irq;
    bool irq_shared, has_irq;
    volatile bool fired;
    bool polling;                       /* interrupts do not arrive */
    u32 lost;
    struct mutex lock;
    struct waitq wait;
    struct prd *prds;
    paddr_t prds_pa;
    u8 *bounce;                         /* for memory above 4 GiB */
    paddr_t bounce_pa;
    struct ata_drive drives[2];
};

/* --- Waiting ---------------------------------------------------------------------------- */
static bool ata_irq(int irq, void *ctx)
{
    struct ata_channel *ch = ctx;
    (void)irq;
    if (ch->bm) {
        u8 status = inb(ch->bm + BM_STATUS);
        if (!(status & BMS_IRQ)) return false;
        outb(ch->bm + BM_STATUS, (status & BMS_CAPABLE) | BMS_IRQ);
    } else if (ch->irq_shared && (inb(ch->ctl) & ST_BSY)) {
        return false;
    }
    inb(ch->io + REG_STATUS);           /* the drive takes the interrupt back */
    ch->fired = true;
    waitq_wake_all(&ch->wait);
    return true;
}
static void settle(struct ata_channel *ch)      /* 400 ns */
{
    for (int i = 0; i < 4; i++) inb(ch->ctl);
}
/* Until all bits of `mask` are clear; returns the status or -ETIMEDOUT. */
static int wait_clear(struct ata_channel *ch, u8 mask, u64 timeout)
{
    u64 deadline = wait_deadline(timeout);
    settle(ch);
    for (u32 i = 0;; i++) {
        u8 status = inb(ch->ctl);
        if (!(status & mask)) return status;
        if (wait_expired(deadline)) return -ETIMEDOUT;
        if (i < 50) udelay(2);
        else if (ch->polling) msleep(1);
        else wait_event_timeout_nointr(&ch->wait, !(inb(ch->ctl) & mask), 4 * NSEC_PER_MSEC);
    }
}
static int wait_idle(struct ata_channel *ch, u64 timeout) { return wait_clear(ch, ST_BSY, timeout); }
#define ST_ACTIVE (ST_BSY | ST_DRQ)
/* Until the command that was just started has ended and raised its interrupt. */
static int wait_irq(struct ata_channel *ch, u64 timeout)
{
    if (ch->polling) {
        int status = wait_clear(ch, ST_ACTIVE, timeout);
        inb(ch->io + REG_STATUS);
        return status;
    }
    int error = wait_event_timeout_nointr(
        &ch->wait, ch->fired && !(inb(ch->ctl) & ST_ACTIVE), timeout);
    u8 status = inb(ch->io + REG_STATUS);
    if (error) {
        if (status & ST_ACTIVE) return error;
        kwarn("%s: lost interrupt %d", ch->drives[0].present ? ch->drives[0].bd.name
                                                            : ch->drives[1].bd.name, ch->irq);
        if (++ch->lost == 3) {
            kwarn("interrupt %d does not work, polling instead", ch->irq);
            ch->polling = true;
        }
    }
    return status;
}
static void stop_dma(struct ata_channel *ch)
{
    if (ch->bm) outb(ch->bm + BM_COMMAND, 0);
}
static int reset_channel(struct ata_channel *ch)
{
    stop_dma(ch);
    outb(ch->ctl, CTL_RESET);
    udelay(10);
    outb(ch->ctl, 0);
    msleep(3);
    int status = wait_idle(ch, TIMEOUT);
    if (ch->bm)
        outb(ch->bm + BM_STATUS, (inb(ch->bm + BM_STATUS) & BMS_CAPABLE) | BMS_IRQ | BMS_ERROR);
    return status < 0 ? status : 0;
}

/* --- Commands --------------------------------------------------------------------------------- */
static int select_drive(struct ata_drive *d, u8 device)
{
    struct ata_channel *ch = d->ch;
    int status = wait_idle(ch, TIMEOUT);
    if (status < 0) return status;
    outb(ch->io + REG_DEVICE, (u8)(device | d->slave << 4));
    status = wait_idle(ch, TIMEOUT);
    if (status < 0) return status;
    return status & ST_DRQ ? -EIO : 0;  /* in the middle of something: reset */
}
static int issue(struct ata_drive *d, u8 command, u64 lba, u32 count, bool wide)
{
    u16 io = d->ch->io;
    int error = select_drive(d, (u8)(0xe0 | (wide ? 0 : lba >> 24 & 15)));
    if (error) return error;
    if (wide) {
        outb(io + REG_COUNT, (u8)(count >> 8));
        outb(io + REG_LBA0, (u8)(lba >> 24));
        outb(io + REG_LBA1, (u8)(lba >> 32));
        outb(io + REG_LBA2, (u8)(lba >> 40));
    }
    outb(io + REG_COUNT, (u8)count);
    outb(io + REG_LBA0, (u8)lba);
    outb(io + REG_LBA1, (u8)(lba >> 8));
    outb(io + REG_LBA2, (u8)(lba >> 16));
    d->ch->fired = false;
    outb(io + REG_STATUS, command);
    return 0;
}
/* 0, -EIO for a bad sector, -EAGAIN or -ETIMEDOUT for anything that a retry may cure. */
static int judge(struct ata_drive *d, int status)
{
    if (status < 0) return status;
    if (!(status & (ST_ERR | ST_DF))) return 0;
    u8 error = inb(d->ch->io + REG_ERROR);
    return !(status & ST_DF) && (error & (ERR_UNC | ERR_IDNF)) ? -EIO : -EAGAIN;
}

/* Describe the memory to the controller; false = it cannot reach it. */
static bool map_dma(struct ata_channel *ch, paddr_t pa, u32 bytes)
{
    u32 n = 0;
    if (!ch->prds || pa + bytes > 1ull << 32 || (pa & 1)) return false;
    while (bytes) {
        /* An entry must not cross a 64 KiB boundary. */
        u32 part = MIN(bytes, 65536 - ((u32)pa & 65535));
        if (n == PRDS) return false;
        ch->prds[n++] = (struct prd){(u32)pa, (u16)part, 0};
        pa += part;
        bytes -= part;
    }
    ch->prds[n - 1].flags = PRD_END;
    wmb();
    return true;
}
static void arm_dma(struct ata_channel *ch, bool to_memory)
{
    outb(ch->bm + BM_COMMAND, to_memory ? BM_TO_MEMORY : 0);
    outb(ch->bm + BM_STATUS, (inb(ch->bm + BM_STATUS) & BMS_CAPABLE) | BMS_IRQ | BMS_ERROR);
    outl(ch->bm + BM_TABLE, (u32)ch->prds_pa);
}
static int run_dma(struct ata_drive *d, bool to_memory)
{
    struct ata_channel *ch = d->ch;
    outb(ch->bm + BM_COMMAND, (to_memory ? BM_TO_MEMORY : 0) | BM_START);
    int status = wait_irq(ch, TIMEOUT);
    u8 bm = inb(ch->bm + BM_STATUS);
    stop_dma(ch);
    rmb();
    int error = judge(d, status);
    return !error && (bm & BMS_ERROR) ? -EAGAIN : error;
}
/* Memory for one DMA command: the caller's or the bounce buffer. */
static u32 prepare(struct ata_drive *d, void *buf, u32 bytes, bool *bounced)
{
    struct ata_channel *ch = d->ch;
    *bounced = false;
    if (map_dma(ch, virt_to_phys(buf), bytes)) return bytes;
    if (!ch->bounce) ch->bounce = dma_alloc(BOUNCE_SIZE, &ch->bounce_pa);
    if (!ch->bounce) return 0;
    *bounced = true;
    bytes = MIN(bytes, BOUNCE_SIZE);
    return map_dma(ch, ch->bounce_pa, bytes) ? bytes : 0;
}

static int pio_data(struct ata_drive *d, bool write, void *buf, u32 sectors)
{
    struct ata_channel *ch = d->ch;
    for (u32 i = 0; i < sectors; i++) {
        int status = wait_idle(ch, TIMEOUT), error = judge(d, status);
        inb(ch->io + REG_STATUS);
        if (error) return error;
        if (!(status & ST_DRQ)) return -EAGAIN;
        if (write) outsw(ch->io, (u8 *)buf + i * 512, 256);
        else insw(ch->io, (u8 *)buf + i * 512, 256);
    }
    int status = wait_idle(ch, TIMEOUT);
    inb(ch->io + REG_STATUS);
    return judge(d, status);
}

/* One attempt at up to *count sectors; tells how many it did. */
static int attempt(struct ata_drive *d, bool write, u64 lba, u32 *count, void *buf)
{
    struct ata_channel *ch = d->ch;
    bool wide = lba + *count > LBA28_LIMIT, bounced = false, dma = d->dma;
    if (dma) {
        u32 bytes = prepare(d, buf, *count * 512, &bounced);
        if (bytes) *count = bytes / 512;
        else dma = false;
    }
    if (!dma) {
        u8 command = write ? wide ? CMD_WRITE_EXT : CMD_WRITE : wide ? CMD_READ_EXT : CMD_READ;
        int error = issue(d, command, lba, *count, wide);
        return error ? error : pio_data(d, write, buf, *count);
    }
    if (write && bounced) memcpy(ch->bounce, buf, *count * 512ul);
    arm_dma(ch, !write);
    int error = issue(d, write ? wide ? CMD_WRITE_DMA_EXT : CMD_WRITE_DMA
                               : wide ? CMD_READ_DMA_EXT : CMD_READ_DMA, lba, *count, wide);
    if (!error) error = run_dma(d, !write);
    if (!error && !write && bounced) memcpy(buf, ch->bounce, *count * 512ul);
    return error;
}
static void dma_failed(struct ata_drive *d)
{
    if (!d->dma || ++d->dma_failures < 3) return;
    kwarn("%s: DMA does not work reliably, using programmed I/O", d->bd.name);
    d->dma = false;
}
static int transfer(struct ata_drive *d, bool write, u64 lba, u32 count, void *buf)
{
    int error = 0;
    mutex_lock(&d->ch->lock);
    while (count && !error) {
        u32 part = MIN(count, MAX_SECTORS);
        for (int tries = 0;; tries++) {
            error = attempt(d, write, lba, &part, buf);
            if (!error) break;
            kwarn("%s: %s of sector %llu failed (%s)", d->bd.name, write ? "write" : "read",
                  (unsigned long long)lba, error == -EIO ? "bad sector" :
                  error == -ETIMEDOUT ? "timeout" : "error");
            if (error != -EIO) dma_failed(d);
            if (reset_channel(d->ch) || tries == (error == -EIO ? 1 : 4)) break;
        }
        lba += part;
        count -= part;
        buf = (u8 *)buf + part * 512;
    }
    mutex_unlock(&d->ch->lock);
    return error ? -EIO : 0;
}
static int ata_read(struct block_device *bd, u64 lba, u32 count, void *buf)
{
    return transfer(bd->priv, false, lba, count, buf);
}
static int ata_write(struct block_device *bd, u64 lba, u32 count, const void *buf)
{
    return transfer(bd->priv, true, lba, count, (void *)buf);
}
static int ata_flush(struct block_device *bd)
{
    struct ata_drive *d = bd->priv;
    mutex_lock(&d->ch->lock);
    int error = issue(d, d->lba48 ? CMD_FLUSH_EXT : CMD_FLUSH, 0, 0, false);
    if (!error) error = judge(d, wait_irq(d->ch, FLUSH_TIMEOUT));
    if (error) {
        kwarn("%s: flush failed", bd->name);
        reset_channel(d->ch);
    }
    mutex_unlock(&d->ch->lock);
    return error ? -EIO : 0;
}
static const struct block_ops ata_ops = {ata_read, ata_write, ata_flush};

/* --- ATAPI ---------------------------------------------------------------------------------------- */
/* Send a packet and receive `bytes` bytes, or less if `partial`. */
static int packet(struct ata_drive *d, const u8 *cdb, void *buf, u32 bytes, bool dma, bool partial)
{
    struct ata_channel *ch = d->ch;
    u32 done = 0;
    int error = select_drive(d, 0xa0);
    if (error) return error;
    if (dma) arm_dma(ch, true);
    u32 limit = MIN(bytes, 0xf800u);
    outb(ch->io + REG_ERROR, dma ? 1 : 0);      /* features */
    outb(ch->io + REG_LBA1, (u8)limit);
    outb(ch->io + REG_LBA2, (u8)(limit >> 8));
    outb(ch->io + REG_STATUS, CMD_PACKET);
    int status = wait_idle(ch, TIMEOUT);
    if ((error = judge(d, status))) return error;
    if (!(status & ST_DRQ)) return -EAGAIN;
    inb(ch->io + REG_STATUS);
    ch->fired = false;
    outsw(ch->io, cdb, 6);
    if (dma) return run_dma(d, true);
    for (;;) {
        status = wait_idle(ch, TIMEOUT);
        inb(ch->io + REG_STATUS);
        if ((error = judge(d, status))) return error;
        if (!(status & ST_DRQ)) return done == bytes || partial ? 0 : -EAGAIN;
        u32 offered = inb(ch->io + REG_LBA1) | (u32)inb(ch->io + REG_LBA2) << 8;
        u32 part = MIN(offered & ~1u, bytes - done);
        insw(ch->io, (u8 *)buf + done, part / 2);
        done += part;
        for (u32 i = part; i < offered; i += 2) inw(ch->io);
        if (!offered) return -EAGAIN;
    }
}
/* Why did the last packet fail?  key << 16 | additional code, or -errno. */
static int sense(struct ata_drive *d)
{
    static const u8 request[12] = {0x03, 0, 0, 0, 18};
    u8 data[18] = {0};
    int error = packet(d, request, data, sizeof(data), false, true);
    return error ? error : (data[2] & 15) << 16 | data[12] << 8 | data[13];
}
/* Sectors of the medium (512 bytes), 0 without one. */
static u64 medium_size(struct ata_drive *d)
{
    static const u8 test[12] = {0x00}, capacity[12] = {0x25};
    u8 data[8];
    for (int tries = 0; tries < 6; tries++) {
        int error = packet(d, test, NULL, 0, false, false);
        if (!error) {
            if (packet(d, capacity, data, sizeof(data), false, false)) return 0;
            u32 last = (u32)data[0] << 24 | data[1] << 16 | data[2] << 8 | data[3];
            u32 size = (u32)data[4] << 24 | data[5] << 16 | data[6] << 8 | data[7];
            return size == CD_SECTOR && last != UINT32_MAX ? (last + 1ull) * 4 : 0;
        }
        if (error == -ETIMEDOUT && reset_channel(d->ch)) return 0;
        int reason = sense(d);
        if (reason >> 8 == 0x23a) return 0;             /* no medium */
        if (reason >> 8 == 0x204) msleep(200);          /* it is getting ready */
    }
    return 0;
}
static int read_cd(struct ata_drive *d, u32 sector, u32 count, void *buf)
{
    const u8 cdb[12] = {0xa8, 0, (u8)(sector >> 24), (u8)(sector >> 16), (u8)(sector >> 8),
                        (u8)sector, 0, 0, (u8)(count >> 8), (u8)count};
    u32 bytes = count * CD_SECTOR;
    for (int tries = 0;; tries++) {
        bool bounced = false, dma = d->dma && prepare(d, buf, bytes, &bounced) == bytes;
        int error = packet(d, cdb, buf, bytes, dma, false);
        if (!error) {
            if (bounced && dma) memcpy(buf, d->ch->bounce, bytes);
            return 0;
        }
        int reason = -1;
        if (error == -ETIMEDOUT) reset_channel(d->ch);
        else reason = sense(d);
        if (reason >> 8 == 0x23a) return -EIO;          /* the medium is gone */
        if (dma && (reason <= 0 || reason >> 16 == 0xb)) dma_failed(d);
        if (tries < 4) continue;
        kwarn("%s: read of sector %u failed (sense %06x)", d->bd.name, sector, (unsigned)reason);
        return -EIO;
    }
}
static int cd_read(struct block_device *bd, u64 lba, u32 count, void *buf)
{
    struct ata_drive *d = bd->priv;
    u8 *out = buf;
    int error = 0;
    mutex_lock(&d->ch->lock);
    while (count && !error) {
        u32 offset = (u32)(lba % 4), sector = (u32)(lba / 4), part;
        if (!offset && count >= 4) {
            part = MIN(count & ~3u, BOUNCE_SIZE / 512);
            error = read_cd(d, sector, part / 4, out);
        } else {
            part = MIN(count, 4 - offset);
            error = read_cd(d, sector, 1, d->sector);
            if (!error) memcpy(out, d->sector + offset * 512, part * 512ul);
        }
        lba += part;
        count -= part;
        out += part * 512;
    }
    mutex_unlock(&d->ch->lock);
    return error;
}
static int cd_write(struct block_device *bd, u64 lba, u32 count, const void *buf)
{
    (void)bd, (void)lba, (void)count, (void)buf;
    return -EROFS;
}
static const struct block_ops cd_ops = {cd_read, cd_write, NULL};

/* Discs come and go without an interrupt. */
static void watch_medium(void *arg)
{
    struct ata_drive *d = arg;
    for (;;) {
        msleep(2000);
        if (d->bd.open_count) continue;
        mutex_lock(&d->ch->lock);
        u64 sectors = medium_size(d);
        mutex_unlock(&d->ch->lock);
        if (sectors == d->bd.sectors || d->bd.open_count) continue;
        binvalidate(&d->bd);
        d->bd.sectors = sectors;
        if (sectors) kinfo("%s: disc with %llu MiB", d->bd.name, (unsigned long long)sectors >> 11);
        else kinfo("%s: disc removed", d->bd.name);
        blk_rescan(&d->bd);
    }
}

/* --- Finding drives ---------------------------------------------------------------------------------- */
static void copy_model(char *out, size_t size, const u16 *words)
{
    size_t n = 0;
    for (u32 i = 0; i < 40 && n + 1 < size; i++) {
        char c = (char)(words[i / 2] >> (i % 2 ? 0 : 8));
        out[n++] = c >= 32 && c < 127 ? c : ' ';
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
}
static bool usable_dma(const struct ata_channel *ch, const u16 *id)
{
    /* The firmware has programmed a mode into drive and controller, or not. */
    bool multiword = (id[63] >> 8) & 7, ultra = (id[53] & 4) && (id[88] >> 8) & 0x7f;
    return ch->bm && ch->prds && (id[49] & 0x100) && (multiword || ultra);
}
static int identify(struct ata_drive *d, u16 *id)
{
    int error = issue(d, d->atapi ? CMD_IDENTIFY_PACKET : CMD_IDENTIFY, 0, 0, false);
    if (!error) error = pio_data(d, false, id, 1);
    return error;
}
/* Is there a drive?  A reset leaves a signature in the registers; the first
 * command to either drive destroys both. */
static bool find_signature(struct ata_drive *d)
{
    struct ata_channel *ch = d->ch;
    outb(ch->io + REG_DEVICE, (u8)(0xa0 | d->slave << 4));
    settle(ch);
    if (inb(ch->ctl) == 0xff || wait_idle(ch, TIMEOUT) < 0) return false;
    u8 count = inb(ch->io + REG_COUNT), low = inb(ch->io + REG_LBA0);
    u32 kind = inb(ch->io + REG_LBA1) | (u32)inb(ch->io + REG_LBA2) << 8;
    d->atapi = kind == 0xeb14 || kind == 0x9669;
    return count == 1 && low == 1;
}
static bool detect(struct ata_drive *d)
{
    struct ata_channel *ch = d->ch;
    u16 id[256];
    int error = identify(d, id);
    if (error) {
        if (error == -ETIMEDOUT) reset_channel(ch);
        return false;
    }
    copy_model(d->bd.model, sizeof(d->bd.model), &id[27]);
    d->dma = usable_dma(ch, id);
    d->bd.driver = "ata";
    d->bd.sector_size = 512;
    d->bd.max_sectors = MAX_SECTORS;
    d->bd.priv = d;
    if (d->atapi) {
        if ((id[0] >> 8 & 31) != 5) return false;       /* tapes, ZIP drives... */
        d->sector = kmalloc(CD_SECTOR);
        if (!d->sector) return false;
        d->bd.ops = &cd_ops;
        d->bd.flags = BLK_READONLY | BLK_REMOVABLE;
        d->bd.sectors = medium_size(d);
        return true;
    }
    if (!(id[49] & 0x200)) return false;                /* no LBA: from another age */
    if ((id[106] & 0xd000) == 0x5000 && (id[117] | (u32)id[118] << 16) != 256) {
        kwarn("\"%s\" has sectors of %u bytes: not supported", d->bd.model,
              (id[117] | (u32)id[118] << 16) * 2);
        return false;
    }
    d->lba48 = (id[83] & 0xc400) == 0x4400;
    d->bd.sectors = id[60] | (u32)id[61] << 16;
    if (d->lba48) d->bd.sectors = id[100] | (u64)id[101] << 16 | (u64)id[102] << 32 |
                                  (u64)id[103] << 48;
    d->bd.ops = &ata_ops;
    return d->bd.sectors != 0;
}

static void announce(struct ata_drive *d, const char *preferred)
{
    if (blk_find(preferred)) blk_alloc_name("hd", d->bd.name, sizeof(d->bd.name));
    else strlcpy(d->bd.name, preferred, sizeof(d->bd.name));
    kinfo("%s: \"%s\", %s%llu MiB, %s", d->bd.name, d->bd.model, d->atapi ? "CD-ROM, " : "",
          (unsigned long long)d->bd.sectors >> 11, d->dma ? "DMA" : "PIO");
    int error = blk_register(&d->bd);
    if (error) {
        kerr("%s: cannot register: %d", d->bd.name, error);
        d->present = false;             /* keeps its place, nobody uses it */
    } else if (d->atapi) {
        kthread_create("cdrom", watch_medium, d);
    }
}
static int start_channel(struct pci_device *pdev, u32 number)
{
    bool native = pdev->prog_if & (1 << number * 2);
    struct ata_channel *ch = kzalloc(sizeof(*ch));
    if (!ch) return -ENOMEM;
    ch->io = native ? (u16)pdev->bar[number * 2].base : number ? 0x170 : 0x1f0;
    ch->ctl = native ? (u16)(pdev->bar[number * 2 + 1].base + 2) : number ? 0x376 : 0x3f6;
    ch->irq = native ? pdev->irq : 14 + (int)number;
    ch->irq_shared = native;
    char option[8] = "";
    cmdline_value("ata", option, sizeof(option));
    if (pdev->bar[4].io && pdev->bar[4].size >= 16 && strcmp(option, "pio"))
        ch->bm = (u16)(pdev->bar[4].base + number * 8);
    mutex_init(&ch->lock);
    waitq_init(&ch->wait);
    if (ch->bm) ch->prds = dma_alloc(PAGE_SIZE, &ch->prds_pa);
    for (u8 i = 0; i < 2; i++) {
        ch->drives[i].ch = ch;
        ch->drives[i].slave = i;
    }

    bool any = false;
    if (ch->io && inb(ch->io + REG_STATUS) != 0xff && !reset_channel(ch)) {
        ch->has_irq = ch->irq != 0xff && !irq_request(ch->irq, ata_irq, ch, "ata");
        ch->polling = !ch->has_irq;
        for (u8 i = 0; i < 2; i++) ch->drives[i].present = find_signature(&ch->drives[i]);
        for (u8 i = 0; i < 2; i++) {
            struct ata_drive *d = &ch->drives[i];
            any |= d->present = d->present && detect(d);
        }
    }
    if (!any) {
        if (ch->has_irq) irq_free(ch->irq, ch);
        for (u8 i = 0; i < 2; i++) kfree(ch->drives[i].sector);
        if (ch->bounce) dma_free(ch->bounce, BOUNCE_SIZE);
        if (ch->prds) dma_free(ch->prds, PAGE_SIZE);
        kfree(ch);
        return -ENODEV;
    }
    for (u32 i = 0; i < 2; i++) {
        char name[4] = {'h', 'd', (char)('a' + number * 2 + i), 0};
        if (ch->drives[i].present) announce(&ch->drives[i], name);
    }
    return 0;
}
static int ata_probe(struct pci_device *pdev, const struct pci_id *id)
{
    (void)id;
    pci_enable(pdev, PCI_CMD_IO | PCI_CMD_MASTER);
    int first = start_channel(pdev, 0), second = start_channel(pdev, 1);
    return first && second ? first : 0;
}
static const struct pci_id ata_ids[] = {PCI_CLASS(1, 1, PCI_ANY_CLASS), PCI_ID_END};
static struct pci_driver ata_driver = {.name = "ata", .ids = ata_ids, .probe = ata_probe};
PCI_DRIVER(ata_driver);
