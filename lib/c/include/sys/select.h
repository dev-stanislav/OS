#ifndef _SYS_SELECT_H
#define _SYS_SELECT_H

#include <minios/process.h>
#include <minios/time.h>
#include <sys/types.h>

#define FD_SETSIZE 1024
typedef struct {
    unsigned long fds_bits[FD_SETSIZE / (8 * sizeof(long))];
} fd_set;

#define __FD_WORD(fd) ((unsigned)(fd) / (8 * sizeof(long)))
#define __FD_BIT(fd) (1UL << ((unsigned)(fd) % (8 * sizeof(long))))
#define FD_SET(fd, set) ((void)((set)->fds_bits[__FD_WORD(fd)] |= __FD_BIT(fd)))
#define FD_CLR(fd, set) ((void)((set)->fds_bits[__FD_WORD(fd)] &= ~__FD_BIT(fd)))
#define FD_ISSET(fd, set) (((set)->fds_bits[__FD_WORD(fd)] & __FD_BIT(fd)) != 0)
#define FD_ZERO(set)                                                           \
    do {                                                                       \
        fd_set *__s = (set);                                                   \
        for (unsigned __i = 0; __i < sizeof(fd_set) / sizeof(long); __i++)     \
            __s->fds_bits[__i] = 0;                                            \
    } while (0)

__BEGIN_DECLS
int select(int n, fd_set *__restrict r, fd_set *__restrict w, fd_set *__restrict e,
           struct timeval *__restrict timeout);
int pselect(int n, fd_set *__restrict r, fd_set *__restrict w, fd_set *__restrict e,
            const struct timespec *__restrict timeout, const sigset_t *__restrict mask);
__END_DECLS

#endif
