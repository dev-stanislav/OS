#ifndef _SYS_TIMES_H
#define _SYS_TIMES_H

#include <sys/types.h>

/* In units of 1/sysconf(_SC_CLK_TCK) seconds. */
struct tms {
    clock_t tms_utime, tms_stime, tms_cutime, tms_cstime;
};

__BEGIN_DECLS
clock_t times(struct tms *buf);
__END_DECLS

#endif
