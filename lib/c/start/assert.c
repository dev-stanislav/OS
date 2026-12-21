#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

void __assert_fail(const char *expr, const char *file, int line, const char *func)
{
    char msg[512];
    int n = snprintf(msg, sizeof(msg), "%s: %s:%d: %s: assertion failed: %s\n",
                     program_invocation_short_name, file, line, func, expr);
    fflush(stdout);
    fwrite(msg, 1, n < (int)sizeof(msg) ? (size_t)n : sizeof(msg) - 1, stderr);
    abort();
}
