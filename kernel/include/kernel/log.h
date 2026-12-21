/* Kernel log: ring buffer + serial + (depending on level) the console.
 *
 * Every source file selects its channel before including this header:
 *     #define LOG_CHANNEL "mm"
 * Lines look like: [    1.234567] mm: 127 MiB usable
 * klog() may be called from any context, including interrupts. */
#pragma once

#include <kernel/types.h>

enum log_level {
    LOG_PANIC = 0,
    LOG_ERR = 1,
    LOG_WARN = 2,
    LOG_INFO = 3,
    LOG_DEBUG = 4
};

#ifndef LOG_CHANNEL
#define LOG_CHANNEL "kernel"
#endif

void klog(enum log_level level, const char *channel, const char *fmt, ...) __printf(3, 4);
void kvlog(enum log_level level, const char *channel, const char *fmt, va_list ap);

#define kerr(...) klog(LOG_ERR, LOG_CHANNEL, __VA_ARGS__)
#define kwarn(...) klog(LOG_WARN, LOG_CHANNEL, __VA_ARGS__)
#define kinfo(...) klog(LOG_INFO, LOG_CHANNEL, __VA_ARGS__)
#define kdebug(...) klog(LOG_DEBUG, LOG_CHANNEL, __VA_ARGS__)

void log_init_early(void);              /* serial only */
void log_set_console_level(enum log_level max);         /* `loglevel=` */
size_t log_read(char *buf, size_t size);                /* oldest first */
size_t log_size(void);
/* Sinks receive finished lines; used by the framebuffer console. */
void log_register_sink(void (*sink)(enum log_level level, const char *line, size_t n));
/* Once more the newest lines, for a sink that starts late or was cleared. */
void log_replay(void (*sink)(enum log_level level, const char *line, size_t n), unsigned lines);

/* panic(): stop the machine with a full diagnostic report (serial and
 * screen).  With `panic=exit` on the command line (tests) it leaves QEMU. */
void panic(const char *fmt, ...) __printf(1, 2) __noreturn;
struct trapframe;
void panic_with_frame(struct trapframe *tf, const char *fmt, ...) __printf(2, 3) __noreturn;
void backtrace(uintptr_t frame_pointer);
/* Address -> "symbol+0x12" using the embedded symbol table. */
const char *ksym_lookup(uintptr_t address, uintptr_t *offset);

#define ASSERT(cond)                                                           \
    do {                                                                       \
        if (unlikely(!(cond)))                                                 \
            panic("assertion failed: %s (%s:%d)", #cond, __FILE__, __LINE__);  \
    } while (0)
#define BUG() panic("BUG at %s:%d", __FILE__, __LINE__)
#define WARN_ON(cond)                                                          \
    ({                                                                         \
        bool __c = !!(cond);                                                   \
        if (unlikely(__c)) klog(LOG_WARN, LOG_CHANNEL, "WARN_ON(%s) at %s:%d", \
                                #cond, __FILE__, __LINE__);                    \
        __c;                                                                   \
    })
