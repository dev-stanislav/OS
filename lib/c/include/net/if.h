#ifndef _NET_IF_H
#define _NET_IF_H

#include <sys/socket.h>

#define IFNAMSIZ 16
#define IF_NAMESIZE 16

__BEGIN_DECLS
/* Indices count from 1 in the order of sysinfo(SYSINFO_NETIFS). */
unsigned if_nametoindex(const char *name);
char *if_indextoname(unsigned index, char *name);
__END_DECLS

#endif
