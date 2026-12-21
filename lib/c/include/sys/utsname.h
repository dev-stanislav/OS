#ifndef _SYS_UTSNAME_H
#define _SYS_UTSNAME_H

#include <minios/utsname.h>
#include <sys/cdefs.h>

__BEGIN_DECLS
int uname(struct utsname *buf);
__END_DECLS

#endif
