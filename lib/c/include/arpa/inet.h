#ifndef _ARPA_INET_H
#define _ARPA_INET_H

#include <netinet/in.h>

__BEGIN_DECLS
int inet_aton(const char *s, struct in_addr *addr);
in_addr_t inet_addr(const char *s);
char *inet_ntoa(struct in_addr addr);
/* AF_INET only; other families fail with EAFNOSUPPORT. */
int inet_pton(int family, const char *__restrict s, void *__restrict addr);
const char *inet_ntop(int family, const void *__restrict addr, char *__restrict buf,
                      socklen_t size);
__END_DECLS

#endif
