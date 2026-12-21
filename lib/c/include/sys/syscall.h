#ifndef _SYS_SYSCALL_H
#define _SYS_SYSCALL_H

#include <minios/syscall.h>
#include <sys/cdefs.h>

__BEGIN_DECLS
/* Raw system call; sets errno and returns -1 on error.  Remember that 64-bit
 * arguments are (low, high) pairs on both architectures. */
long syscall(long number, ...);
__END_DECLS

#endif
