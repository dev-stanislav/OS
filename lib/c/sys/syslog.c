/* syslog(): one line "ident[pid]: text" per message in the kernel log. */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>
#include "libc.h"

static char ident[32];
static int options, mask = 0xff;
static lock_t log_lock;

void openlog(const char *name, int opt, int facility)
{
    (void)facility;
    lock(&log_lock);
    strlcpy(ident, name ? name : "", sizeof(ident));
    options = opt;
    unlock(&log_lock);
}
void closelog(void) { openlog(0, 0, 0); }
int setlogmask(int new)
{
    int old = mask;
    if (new) mask = new;
    return old;
}
void vsyslog(int priority, const char *fmt, va_list ap)
{
    static const char *const levels[] = { "emerg: ", "alert: ", "critical: ", "error: ",
                                          "warning: ", "", "", "debug: " };
    char line[512], pid[16] = "";
    int saved = errno;
    if (!(mask & LOG_MASK(LOG_PRI(priority)))) return;
    lock(&log_lock);
    if (options & LOG_PID) snprintf(pid, sizeof(pid), "[%d]", getpid());
    int n = snprintf(line, sizeof(line), "%s%s: %s", ident[0] ? ident : program_invocation_short_name,
                     pid, levels[LOG_PRI(priority)]);
    int opt = options;
    unlock(&log_lock);
    errno = saved;                      /* for %m */
    n += vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
    if (n > (int)sizeof(line) - 1) n = sizeof(line) - 1;
    while (n > 0 && line[n - 1] == '\n') n--;
    line[n] = 0;
    /* One message, one line: nobody may forge entries of other programs. */
    for (char *p = line; *p; p++)
        if ((unsigned char)*p < 32) *p = ' ';
    long r = SC(SYS_klog, 2, line, n);
    if ((opt & LOG_PERROR) || (is_error(r) && (opt & LOG_CONS))) dprintf(2, "%s\n", line);
    errno = saved;
}
void syslog(int priority, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsyslog(priority, fmt, ap);
    va_end(ap);
}
