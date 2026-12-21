/* pthread_atfork() */
#include <pthread.h>
#include "libc.h"

static struct { void (*fn[3])(void); } hooks[16];
static int nhooks;
static lock_t hooks_lock;
int pthread_atfork(void (*prepare)(void), void (*parent)(void), void (*child)(void))
{
    int r = ENOMEM;
    lock(&hooks_lock);
    if (nhooks < (int)countof(hooks)) {
        hooks[nhooks].fn[0] = prepare, hooks[nhooks].fn[1] = parent, hooks[nhooks].fn[2] = child;
        nhooks++;
        r = 0;
    }
    unlock(&hooks_lock);
    return r;
}

/* Before the fork the newest handler runs first, afterwards the oldest. */
void __atfork_run(int stage)
{
    for (int i = 0; i < nhooks; i++) {
        void (*fn)(void) = hooks[stage ? i : nhooks - 1 - i].fn[stage];
        if (fn) fn();
    }
}
