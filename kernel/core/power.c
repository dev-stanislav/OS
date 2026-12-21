/* Stopping and restarting the machine. */
#define LOG_CHANNEL "power"
#include <arch/cpu.h>
#include <arch/io.h>
#include <kernel/log.h>
#include <kernel/power.h>
#include <kernel/time.h>

static void (*off_handler)(void);
static void (*restart_handler)(void);

void power_set_off_handler(void (*fn)(void)) { off_handler = fn; }
void power_set_restart_handler(void (*fn)(void)) { restart_handler = fn; }

void qemu_exit(u8 code) { outb(0xF4, code); }

void machine_halt(void)
{
    irq_disable();
    kinfo("system halted");
    for (;;) __asm__ volatile("cli; hlt");
}

void machine_poweroff(void)
{
    kinfo("power off");
    if (off_handler) off_handler();
    /* Without working ACPI: the shutdown ports of common virtual machines. */
    outw(0x604, 0x2000);                /* QEMU */
    outw(0xB004, 0x2000);               /* Bochs, old QEMU */
    outw(0x4004, 0x3400);               /* VirtualBox */
    kwarn("could not switch the machine off");
    machine_halt();
}

void machine_restart(void)
{
    kinfo("restart");
    if (restart_handler) restart_handler();
    irq_disable();
    /* Pulse the reset line through the keyboard controller. */
    for (unsigned spin = 0; spin < 100000 && (inb(0x64) & 2); spin++) cpu_relax();
    outb(0x64, 0xFE);
    udelay(50000);
    outb(0xCF9, 0x06);                  /* PCI reset control register */
    udelay(50000);
    /* Last resort: an exception without an IDT is a triple fault. */
    struct {
        u16 limit;
        uintptr_t base;
    } __packed no_idt = {0, 0};
    __asm__ volatile("lidt %0; int3" : : "m"(no_idt));
    machine_halt();
}
