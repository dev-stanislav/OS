#ifndef _SEMAPHORE_H
#define _SEMAPHORE_H

#include <minios/time.h>
#include <sys/types.h>

typedef struct { unsigned __value, __waiters; } sem_t;

__BEGIN_DECLS
int sem_init(sem_t *sem, int shared, unsigned value);
int sem_destroy(sem_t *sem);
int sem_post(sem_t *sem);
int sem_wait(sem_t *sem);
int sem_trywait(sem_t *sem);
int sem_timedwait(sem_t *__restrict sem, const struct timespec *__restrict abstime);
int sem_getvalue(sem_t *__restrict sem, int *__restrict value);
__END_DECLS

#endif
