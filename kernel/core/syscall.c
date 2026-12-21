/* The system call table, built from the one list in <minios/syscall.h>. */
#include <kernel/internal.h>
#include <kernel/syscall.h>

#define X(number, name) [number] = sys_##name,
const syscall_fn_t syscall_table[MINIOS_SYSCALL_MAX] = {MINIOS_SYSCALL_LIST(X)};
#undef X

SYSCALL0(ping) { return (long)SYS_PING_MAGIC; }
