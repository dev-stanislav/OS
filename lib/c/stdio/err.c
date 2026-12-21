#include <err.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void report(const char *fmt, va_list ap, int code)
{
    flockfile(stderr);
    fprintf(stderr, "%s: ", program_invocation_short_name);
    if (fmt) vfprintf(stderr, fmt, ap);
    if (code >= 0) fprintf(stderr, "%s%s", fmt ? ": " : "", strerror(code));
    putc('\n', stderr);
    funlockfile(stderr);
}
void vwarn(const char *fmt, va_list ap) { report(fmt, ap, errno); }
void vwarnx(const char *fmt, va_list ap) { report(fmt, ap, -1); }
void verr(int status, const char *fmt, va_list ap)
{
    report(fmt, ap, errno);
    exit(status);
}
void verrx(int status, const char *fmt, va_list ap)
{
    report(fmt, ap, -1);
    exit(status);
}
#define WITH_ARGS(call)                                                        \
    {                                                                          \
        va_list ap;                                                            \
        va_start(ap, fmt);                                                     \
        call;                                                                  \
        va_end(ap);                                                            \
    }
void warn(const char *fmt, ...) WITH_ARGS(vwarn(fmt, ap))
void warnx(const char *fmt, ...) WITH_ARGS(vwarnx(fmt, ap))
void err(int status, const char *fmt, ...) { va_list ap; va_start(ap, fmt); verr(status, fmt, ap); }
void errx(int status, const char *fmt, ...) { va_list ap; va_start(ap, fmt); verrx(status, fmt, ap); }
