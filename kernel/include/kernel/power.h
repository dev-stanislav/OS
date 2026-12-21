/* Stopping and restarting the machine. */
#pragma once

#include <kernel/types.h>

/* Installed by the ACPI driver; returns only if it failed. */
void power_set_off_handler(void (*fn)(void));
void power_set_restart_handler(void (*fn)(void));
/* Do not sync or stop processes: sys_reboot() did that already. */
void machine_poweroff(void) __noreturn; /* ACPI, known VM ports, then halt */
void machine_restart(void) __noreturn;  /* ACPI, 8042, triple fault */
void machine_halt(void) __noreturn;
/* isa-debug-exit (port 0xf4): leaves QEMU with (code << 1) | 1; a no-op on
 * machines without the port. */
void qemu_exit(u8 code);
