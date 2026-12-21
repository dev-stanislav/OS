/* What start.c provides in a real program. */
#include "libc.h"

__thread struct __pthread __host_self;
struct __libc __libc = { .nthreads = 1 };
static char *no_environment[1];
char **environ = no_environment;
struct __pthread *__tls_setup(void *block, size_t size) { (void)block, (void)size; return 0; }
size_t __tls_block_size(void) { return 0; }
int *__errno_location(void) { return &__host_self.err; }
