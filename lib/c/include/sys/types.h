#ifndef _SYS_TYPES_H
#define _SYS_TYPES_H

#include <stddef.h>
#include <stdint.h>
#include <sys/cdefs.h>

#ifdef __LP64__
typedef long ssize_t;
#else
typedef int ssize_t;
#endif
typedef int64_t off_t;
typedef int64_t time_t;
typedef int64_t suseconds_t;
typedef uint32_t useconds_t;
typedef int64_t clock_t;                /* CLOCKS_PER_SEC = 1000000 */
typedef int clockid_t;
typedef int pid_t;
typedef uint32_t uid_t;
typedef uint32_t gid_t;
typedef uint32_t id_t;
typedef uint32_t mode_t;
typedef uint32_t nlink_t;
typedef uint64_t dev_t;
typedef uint64_t ino_t;
typedef int64_t blkcnt_t;
typedef uint32_t blksize_t;
typedef uint64_t fsblkcnt_t;
typedef uint64_t fsfilcnt_t;

typedef unsigned char u_char;
typedef unsigned short u_short;
typedef unsigned int u_int;
typedef unsigned long u_long;
typedef uint8_t u_int8_t;
typedef uint16_t u_int16_t;
typedef uint32_t u_int32_t;
typedef uint64_t u_int64_t;
typedef char *caddr_t;
typedef uint32_t in_addr_t;
typedef uint16_t in_port_t;

/* Threads.  Every object may be initialised statically with zeros. */
typedef struct __pthread *pthread_t;
typedef unsigned pthread_key_t;
typedef struct { int __state; } pthread_once_t;
typedef struct { unsigned __lock, __owner, __count, __type; } pthread_mutex_t;
typedef struct { unsigned __type; } pthread_mutexattr_t;
typedef struct { unsigned __seq, __waiters, __clock; } pthread_cond_t;
typedef struct { unsigned __clock; } pthread_condattr_t;
typedef struct { unsigned __state, __reserved; } pthread_rwlock_t;
typedef struct { unsigned __unused; } pthread_rwlockattr_t;
typedef struct { unsigned __lock, __limit, __in, __gen, __inside; } pthread_barrier_t;
typedef struct { unsigned __unused; } pthread_barrierattr_t;
typedef struct { unsigned __lock; } pthread_spinlock_t;
typedef struct {
    size_t __stacksize, __guardsize;
    void *__stackaddr;
    int __detached;
} pthread_attr_t;

#endif
