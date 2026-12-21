#ifndef _SYS_RESOURCE_H
#define _SYS_RESOURCE_H

#include <minios/process.h>
#include <minios/time.h>
#include <sys/types.h>

#define PRIO_PGRP 1
#define PRIO_USER 2

typedef uint64_t rlim_t;
struct rlimit {
    rlim_t rlim_cur, rlim_max;
};
#define RLIM_INFINITY (~(rlim_t)0)
#define RLIMIT_STACK 3
#define RLIMIT_CORE 4
#define RLIMIT_NOFILE 7

__BEGIN_DECLS
int getrusage(int who, struct rusage *usage);
int getpriority(int which, id_t who);
int setpriority(int which, id_t who, int nice);
/* Reports the fixed limits of the system; there is no setrlimit(). */
int getrlimit(int resource, struct rlimit *limit);
__END_DECLS

#endif
