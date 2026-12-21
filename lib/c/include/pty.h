#ifndef _PTY_H
#define _PTY_H

#include <sys/ioctl.h>
#include <sys/types.h>
#include <termios.h>

__BEGIN_DECLS
int openpty(int *master, int *slave, char *name, const struct termios *tio,
            const struct winsize *ws);
pid_t forkpty(int *master, char *name, const struct termios *tio,
              const struct winsize *ws);
int login_tty(int fd);
__END_DECLS

#endif
