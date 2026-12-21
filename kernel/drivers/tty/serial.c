/* /dev/ttyS0: terminal on COM1.  The kernel log owns the port first and set
 * it to 115200 8N1; it keeps printing there. */
#define LOG_CHANNEL "serial"
#include <arch/io.h>
#include <kernel/dev.h>
#include <kernel/init.h>
#include <kernel/irq.h>
#include <kernel/log.h>
#include <kernel/sync.h>

#include "tty_devices.h"

#define COM1 0x3f8
#define COM1_IRQ 4
#define REG_DATA 0
#define REG_IER 1
#define REG_IIR 2
#define REG_MCR 4
#define REG_LSR 5
#define REG_MSR 6
#define REG_SCRATCH 7
#define IER_RECEIVE 0x01
#define IER_LINE_STATUS 0x04
#define LSR_DATA 0x01
#define LSR_ERRORS 0x1e                 /* overrun, parity, framing, break */
#define LSR_THR_EMPTY 0x20

static struct tty *serial_tty;
struct tty *serial_console_tty(void) { return serial_tty; }
static char ring[1024];
static volatile u32 head, tail;
static u32 dropped;

static void deliver(struct work *work)
{
    char chunk[128];
    for (;;) {
        size_t n = 0;
        irqflags_t flags = irq_save();
        while (n < sizeof(chunk) && tail != head) chunk[n++] = ring[tail++ % sizeof(ring)];
        irq_restore(flags);
        if (!n) return;
        tty_input(serial_tty, chunk, n);
    }
}
static struct work receive_work = {LIST_INIT(receive_work.node), deliver};

static bool serial_irq(int irq, void *ctx)
{
    bool any = false;
    for (int i = 0; i < 256; i++) {
        u8 status = inb(COM1 + REG_LSR);
        if (status == 0xff || !(status & (LSR_DATA | LSR_ERRORS))) break;
        any = true;
        if (!(status & LSR_DATA)) continue;
        u8 c = inb(COM1 + REG_DATA);
        if (status & 0x10) continue;            /* line break */
        if (head - tail < sizeof(ring)) ring[head++ % sizeof(ring)] = (char)c;
        else dropped++;
    }
    inb(COM1 + REG_IIR);
    if (any) work_queue(&receive_work);
    return any;
}

/* Output is polled, one line at a time with interrupts off, so that a log
 * line from an interrupt handler never lands inside a line. */
static void serial_tty_write(struct tty *tty, const char *buf, size_t n)
{
    size_t i = 0;
    while (i < n) {
        irqflags_t flags = irq_save();
        for (unsigned count = 0; i < n && count < 160; count++) {
            for (unsigned spin = 0; spin < 100000 && !(inb(COM1 + REG_LSR) & LSR_THR_EMPTY); spin++)
                cpu_relax();
            outb(COM1 + REG_DATA, (u8)buf[i]);
            if (buf[i++] == '\n') break;
        }
        irq_restore(flags);
    }
}
static const struct tty_ops serial_ops = {.write = serial_tty_write};

static int serial_init_tty(void)
{
    outb(COM1 + REG_SCRATCH, 0xa5);
    if (inb(COM1 + REG_SCRATCH) != 0xa5 || inb(COM1 + REG_LSR) == 0xff) return -ENODEV;
    struct tty *tty = tty_create("ttyS0", &serial_ops, NULL);
    if (!tty || IS_ERR(tty)) return tty ? (int)PTR_ERR(tty) : -ENOMEM;
    tty_set_winsize(tty, 24, 80);
    serial_tty = tty;
    int error = irq_request(COM1_IRQ, serial_irq, &serial_tty, "serial");
    if (error) return error;            /* still usable for output */
    outb(COM1 + REG_MCR, 0x0b);         /* DTR, RTS; OUT2 connects the IRQ */
    outb(COM1 + REG_IER, IER_RECEIVE | IER_LINE_STATUS);
    kinfo("ttyS0 at port 0x%x, irq %d", COM1, COM1_IRQ);
    return 0;
}
INITCALL_DRIVER(serial_init_tty);
