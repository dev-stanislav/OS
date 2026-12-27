/* The system log.  Lines look like "2026-01-31 12:00:00 networkd: text". */
#include "init.h"

#include <errno.h>
#include <fcntl.h>
#include <minios.h>
#include <string.h>
#include <unistd.h>

#define LOG_LIMIT (256 << 10)
#define LOG_KEEP 3              /* system.1.log ... system.3.log */

static int fd = -1;
static off_t size;

static const char *log_name(int number)
{
    char name[64];
    if (!number) return sys_path("/Library/Logs/system.log");
    snprintf(name, sizeof(name), "/Library/Logs/system.%d.log", number);
    return sys_path(name);
}

void log_open(void)
{
    struct stat st;
    if (fd >= 0) close(fd);
    fd = open(log_name(0), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0640);
    size = fd >= 0 && !fstat(fd, &st) ? st.st_size : 0;
}

static void rotate(void)
{
    for (int i = LOG_KEEP; i > 0; i--) rename(log_name(i - 1), log_name(i));
    log_open();
}

void log_line(const char *source, const char *text, size_t n)
{
    char when[32] = "";
    struct cbuf b = {0};
    time_t now = time(NULL);
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", localtime(&now));
    cbuf_printf(&b, "%s %s: ", when, source);
    size_t start = b.n;
    cbuf_add(&b, text, n);
    /* Programs must not be able to forge lines or terminal commands. */
    for (size_t i = start; i < b.n; i++)
        if (((unsigned char)b.s[i] < 32 && b.s[i] != '\t') || b.s[i] == 127) b.s[i] = '?';
    cbuf_putc(&b, '\n');
    if (size + (off_t)b.n > LOG_LIMIT && size > 0) rotate();
    if (fd >= 0 && cmd_write_all(fd, b.s, b.n)) size += b.n;
    cbuf_free(&b);
}

static void write_message(bool alert, const char *fmt, va_list ap)
{
    char text[400];
    int n = snprintf(text, sizeof(text), "init: ");
    vsnprintf(text + n, sizeof(text) - n, fmt, ap);
    log_line("init", text + n, strlen(text + n));
    if (alert || fd < 0) minios_klog_write(text);
}

void log_init(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    write_message(false, fmt, ap);
    va_end(ap);
}

void log_alert(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    write_message(true, fmt, ap);
    va_end(ap);
}

void log_close(void)
{
    /* Leave no writer open when init remounts the root read-only. */
    if (fd < 0) return;
    fsync(fd);
    close(fd);
    fd = -1;
}
