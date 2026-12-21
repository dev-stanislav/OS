#ifndef _ERR_H
#define _ERR_H

#include <stdarg.h>
#include <sys/cdefs.h>

__BEGIN_DECLS
__dead void err(int status, const char *fmt, ...) __printflike(2, 3);
__dead void errx(int status, const char *fmt, ...) __printflike(2, 3);
void warn(const char *fmt, ...) __printflike(1, 2);
void warnx(const char *fmt, ...) __printflike(1, 2);
__dead void verr(int status, const char *fmt, va_list ap) __printflike(2, 0);
__dead void verrx(int status, const char *fmt, va_list ap) __printflike(2, 0);
void vwarn(const char *fmt, va_list ap) __printflike(1, 0);
void vwarnx(const char *fmt, va_list ap) __printflike(1, 0);
__END_DECLS

#endif
