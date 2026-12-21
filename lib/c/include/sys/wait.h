#ifndef _SYS_WAIT_H
#define _SYS_WAIT_H

#include <minios/process.h>
#include <minios/time.h>
#include <sys/types.h>

#define WCOREDUMP(s) 0
#define WAIT_ANY (-1)

__BEGIN_DECLS
pid_t wait(int *status);
pid_t waitpid(pid_t pid, int *status, int options);
pid_t wait3(int *status, int options, struct rusage *usage);
pid_t wait4(pid_t pid, int *status, int options, struct rusage *usage);
__END_DECLS

#endif
