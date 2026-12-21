/* Defining system calls.
 *
 *   SYSCALL3(read, int, fd, void __user *, buf, size_t, n) { ... return n; }
 *
 * defines sys_read() with the uniform register signature the dispatcher
 * expects and a typed body.  Any number listed in <minios/syscall.h> without
 * a definition is a weak stub returning -ENOSYS.  The user register frame is
 * available as current->tf. */
#pragma once

#include <kernel/types.h>
#include <minios/syscall.h>

typedef long (*syscall_fn_t)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

#define X(number, name)                                                        \
    long sys_##name(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
MINIOS_SYSCALL_LIST(X)
#undef X

#define __SC_ARGS                                                              \
    uintptr_t __a1, uintptr_t __a2, uintptr_t __a3, uintptr_t __a4,            \
        uintptr_t __a5, uintptr_t __a6
#define __SC_UNUSED (void)__a1, (void)__a2, (void)__a3, (void)__a4, (void)__a5, (void)__a6

#define SYSCALL0(name)                                                         \
    static long __do_##name(void);                                             \
    long sys_##name(__SC_ARGS) { __SC_UNUSED; return __do_##name(); }          \
    static long __do_##name(void)
#define SYSCALL1(name, t1, a1)                                                 \
    static long __do_##name(t1 a1);                                            \
    long sys_##name(__SC_ARGS) { __SC_UNUSED; return __do_##name((t1)__a1); }  \
    static long __do_##name(t1 a1)
#define SYSCALL2(name, t1, a1, t2, a2)                                         \
    static long __do_##name(t1 a1, t2 a2);                                     \
    long sys_##name(__SC_ARGS) { __SC_UNUSED; return __do_##name((t1)__a1, (t2)__a2); } \
    static long __do_##name(t1 a1, t2 a2)
#define SYSCALL3(name, t1, a1, t2, a2, t3, a3)                                 \
    static long __do_##name(t1 a1, t2 a2, t3 a3);                              \
    long sys_##name(__SC_ARGS)                                                 \
    { __SC_UNUSED; return __do_##name((t1)__a1, (t2)__a2, (t3)__a3); }         \
    static long __do_##name(t1 a1, t2 a2, t3 a3)
#define SYSCALL4(name, t1, a1, t2, a2, t3, a3, t4, a4)                         \
    static long __do_##name(t1 a1, t2 a2, t3 a3, t4 a4);                       \
    long sys_##name(__SC_ARGS)                                                 \
    { __SC_UNUSED; return __do_##name((t1)__a1, (t2)__a2, (t3)__a3, (t4)__a4); } \
    static long __do_##name(t1 a1, t2 a2, t3 a3, t4 a4)
#define SYSCALL5(name, t1, a1, t2, a2, t3, a3, t4, a4, t5, a5)                 \
    static long __do_##name(t1 a1, t2 a2, t3 a3, t4 a4, t5 a5);                \
    long sys_##name(__SC_ARGS)                                                 \
    { __SC_UNUSED; return __do_##name((t1)__a1, (t2)__a2, (t3)__a3, (t4)__a4, (t5)__a5); } \
    static long __do_##name(t1 a1, t2 a2, t3 a3, t4 a4, t5 a5)
#define SYSCALL6(name, t1, a1, t2, a2, t3, a3, t4, a4, t5, a5, t6, a6)         \
    static long __do_##name(t1 a1, t2 a2, t3 a3, t4 a4, t5 a5, t6 a6);         \
    long sys_##name(__SC_ARGS)                                                 \
    { return __do_##name((t1)__a1, (t2)__a2, (t3)__a3, (t4)__a4, (t5)__a5, (t6)__a6); } \
    static long __do_##name(t1 a1, t2 a2, t3 a3, t4 a4, t5 a5, t6 a6)

/* 64-bit values arrive as two registers on every architecture. */
static inline u64 make_u64(u32 lo, u32 hi) { return ((u64)hi << 32) | lo; }
