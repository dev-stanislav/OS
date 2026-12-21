#ifndef _LIBGEN_H
#define _LIBGEN_H

#include <sys/cdefs.h>

__BEGIN_DECLS
char *basename(char *path);             /* both may modify `path` */
char *dirname(char *path);
__END_DECLS

#endif
