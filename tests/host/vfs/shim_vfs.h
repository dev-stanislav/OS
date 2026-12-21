#pragma once
#include "../kshim.h"

#include <kernel/ktest.h>
#include <kernel/syscall.h>

ssize_t host_sysinfo(int what, void *buf, size_t size);
/* A process with its own descriptors; host_thread() runs fn in it. */
void host_process(struct process *p, int pid, int pgid, int sid, struct process *parent);
void host_process_end(struct process *p);
struct thread *host_thread(struct process *p, void (*fn)(void *), void *arg);
extern struct vm_object *host_mapped;   /* by the last vm_map_object() */

/* SYS(read, fd, buf, n): calls the handler the way the dispatcher does. */
#define SYS(name, ...) __SYS(name, ##__VA_ARGS__, 0, 0, 0, 0, 0, 0)
#define __SYS(name, a, b, c, d, e, f, ...)                                     \
    sys_##name((uintptr_t)(a), (uintptr_t)(b), (uintptr_t)(c), (uintptr_t)(d), \
               (uintptr_t)(e), (uintptr_t)(f))
