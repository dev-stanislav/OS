/* Kernel log: a 256 KiB ring of finished lines, mirrored to the serial port
 * and, up to the console level, to the registered sinks (screen). */
#include <arch/x86.h>
#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/time.h>

#define LOG_RING_SIZE (256 * 1024)
#define LOG_LINE_MAX 512
#define LOG_SINKS 4

static char ring[LOG_RING_SIZE];
static u64 ring_written;                /* total bytes ever stored */
static enum log_level console_level = LOG_INFO;
static void (*sinks[LOG_SINKS])(enum log_level, const char *, size_t);
static u8 line_levels[512];             /* of the newest lines, for log_replay() */
static u32 lines_written;

void log_init_early(void) { serial_init(); }
void log_set_console_level(enum log_level max) { console_level = max; }

void log_register_sink(void (*sink)(enum log_level level, const char *line, size_t n))
{
    irqflags_t flags = irq_save();
    for (unsigned i = 0; i < LOG_SINKS; i++) {
        if (sinks[i] == sink) break;
        if (!sinks[i]) {
            sinks[i] = sink;
            break;
        }
    }
    irq_restore(flags);
}

/* One finished line (with its newline) to every output.  Interrupts are off. */
void log_emit(enum log_level level, const char *line, size_t n)
{
    for (size_t i = 0; i < n; i++) ring[(ring_written + i) % LOG_RING_SIZE] = line[i];
    ring_written += n;
    line_levels[lines_written++ % ARRAY_SIZE(line_levels)] = (u8)level;
    serial_write(line, n);
    if (level > console_level) return;
    for (unsigned i = 0; i < LOG_SINKS && sinks[i]; i++) sinks[i](level, line, n);
}

void kvlog(enum log_level level, const char *channel, const char *fmt, va_list ap)
{
    char line[LOG_LINE_MAX];
    u64 us = ktime_ns() / 1000;
    int n = scnprintf(line, sizeof(line), "[%5u.%06u] %s: ", (unsigned)(us / 1000000),
                      (unsigned)(us % 1000000), channel);
    n += vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
    if (n > LOG_LINE_MAX - 2) n = LOG_LINE_MAX - 2;
    if (n == 0 || line[n - 1] != '\n') line[n++] = '\n';
    irqflags_t flags = irq_save();
    log_emit(level, line, (size_t)n);
    irq_restore(flags);
}

void klog(enum log_level level, const char *channel, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    kvlog(level, channel, fmt, ap);
    va_end(ap);
}

/* First stored byte: after a wrap the oldest line is cut, so skip to the
 * start of the next one. */
static u64 ring_start(void)
{
    if (ring_written <= LOG_RING_SIZE) return 0;
    u64 start = ring_written - LOG_RING_SIZE;
    while (start < ring_written && ring[(start++) % LOG_RING_SIZE] != '\n') {}
    return start;
}

size_t log_size(void)
{
    irqflags_t flags = irq_save();
    size_t n = (size_t)(ring_written - ring_start());
    irq_restore(flags);
    return n;
}

size_t log_read(char *buf, size_t size)
{
    irqflags_t flags = irq_save();
    u64 start = ring_start();
    size_t n = MIN((u64)size, ring_written - start);
    for (size_t i = 0; i < n; i++) buf[i] = ring[(start + i) % LOG_RING_SIZE];
    irq_restore(flags);
    return n;
}

/* The last `lines` lines stored before position `end`, for the panic report. */
size_t log_tail(char *buf, size_t size, unsigned lines, u64 end)
{
    u64 start = ring_start(), pos = end;
    if (end > ring_written || end < start) return 0;
    while (pos > start && lines) {
        pos--;
        if (pos > start && ring[(pos - 1) % LOG_RING_SIZE] == '\n') lines--;
    }
    size_t n = MIN((u64)size, end - pos);
    for (size_t i = 0; i < n; i++) buf[i] = ring[(pos + i) % LOG_RING_SIZE];
    return n;
}
u64 log_position(void) { return ring_written; }

void log_replay(void (*sink)(enum log_level level, const char *line, size_t n), unsigned lines)
{
    static char text[LOG_LINE_MAX];
    irqflags_t flags = irq_save();
    u64 end = ring_written, pos = end, start = ring_start();
    u32 number = lines_written;
    for (lines = MIN(lines, (unsigned)ARRAY_SIZE(line_levels)); pos > start && lines; number--) {
        do pos--; while (pos > start && ring[(pos - 1) % LOG_RING_SIZE] != '\n');
        lines--;
    }
    while (pos < end) {
        size_t n = 0;
        enum log_level level = (enum log_level)line_levels[number++ % ARRAY_SIZE(line_levels)];
        do {
            char c = ring[pos++ % LOG_RING_SIZE];
            if (n < sizeof(text)) text[n++] = c;
            if (c == '\n') break;
        } while (pos < end);
        if (level <= console_level) sink(level, text, n);
    }
    irq_restore(flags);
}
