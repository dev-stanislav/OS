/* COM1 at 115200 8N1: the kernel log's first and most reliable output. */
#include <arch/io.h>
#include <arch/x86.h>

#define COM1 0x3F8
static bool present;

void serial_init(void)
{
    outb(COM1 + 1, 0x00);       /* no interrupts: output is polled */
    outb(COM1 + 3, 0x80);       /* divisor latch */
    outb(COM1 + 0, 0x01);       /* 115200 baud */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);       /* 8 data bits, no parity, 1 stop bit */
    outb(COM1 + 2, 0xC7);       /* FIFO on and cleared */
    outb(COM1 + 4, 0x0B);       /* DTR, RTS, OUT2 */
    /* A missing UART reads as 0xFF everywhere. */
    outb(COM1 + 7, 0x5A);
    present = inb(COM1 + 7) == 0x5A && inb(COM1 + 5) != 0xFF;
}

void serial_write(const char *text, size_t n)
{
    if (!present) return;
    for (size_t i = 0; i < n; i++) {
        /* Bounded wait: a stuck line must not hang the kernel. */
        for (unsigned spin = 0; spin < 100000 && !(inb(COM1 + 5) & 0x20); spin++)
            cpu_relax();
        if (text[i] == '\n') outb(COM1, '\r');
        outb(COM1, (u8)text[i]);
    }
}
