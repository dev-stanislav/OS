/* Between the terminal drivers and the line discipline (tty.c). */
#pragma once

#include <kernel/dev.h>

/* The operations of every terminal file; ->priv is the struct tty. */
extern const struct file_ops tty_file_ops;
/* /dev/ttyS0, or NULL without a serial port. */
struct tty *serial_console_tty(void);
