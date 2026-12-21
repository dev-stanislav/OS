/* Stopping and restarting the machine. */
#include <kernel/power.h>

#include <arch/cpu.h>
#include <arch/io.h>
#include <kernel/time.h>

static void (*off_handler)(void);
static void (*restart_handler)(void);
void power_set_off_handler(void (*fn)(void)) { off_handler = fn; }
void power_set_restart_handler(void (*fn)(void)) { restart_handler = fn; }

void machine_halt(void)
{
    for (;;) {
        irq_disable();
        __asm__ volatile("hlt");
    }
}
void machine_poweroff(void)
{
    if (off_handler) off_handler();
    irq_disable();
    /* Virtual machines without usable ACPI tables: sleep type 0 of QEMU's
     * PIIX4/ICH9, old Bochs and QEMU, VirtualBox. */
    outw(0x604, 0x2000);
    outw(0xb004, 0x2000);
    outw(0x4004, 0x3400);
    machine_halt();
}
void machine_restart(void)
{
    if (restart_handler) restart_handler();
    irq_disable();
    /* Pulse the CPU reset line through the keyboard controller. */
    for (int i = 0; i < 10000 && (inb(0x64) & 2); i++) udelay(10);
    outb(0x64, 0xfe);
    udelay(50000);
    /* Triple fault: an exception without a usable descriptor table. */
    static const struct { u16 limit; uintptr_t base; } __packed empty = {0, 0};
    __asm__ volatile("lidt %0; int3" : : "m"(empty));
    machine_halt();
}
void qemu_exit(u8 code)
{
    outb(0xf4, code);
}
