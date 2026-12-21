#ifndef _SYS_UN_H
#define _SYS_UN_H

#include <minios/socket.h>
#include <sys/cdefs.h>

#define SUN_LEN(su) (offsetof(struct sockaddr_un, sun_path) + strlen((su)->sun_path))

#endif
