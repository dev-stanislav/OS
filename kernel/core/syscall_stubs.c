/* Every system call number has a handler: until a subsystem defines the real
 * one, the weak definition here answers -ENOSYS. */
#include <kernel/syscall.h>

#define X(number, name)                                                        \
    __weak long sys_##name(__SC_ARGS)                                          \
    {                                                                          \
        __SC_UNUSED;                                                           \
        return -ENOSYS;                                                        \
    }
MINIOS_SYSCALL_LIST(X)
#undef X
