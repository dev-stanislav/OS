#ifndef _ERRNO_H
#define _ERRNO_H

#include <minios/errno.h>
#include <sys/cdefs.h>

__BEGIN_DECLS
int *__errno_location(void) __pure2;    /* one per thread */
extern char *program_invocation_name, *program_invocation_short_name;
__END_DECLS
#define errno (*__errno_location())

#endif
