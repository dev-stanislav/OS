#ifndef _SETJMP_H
#define _SETJMP_H

#include <minios/process.h>
#include <sys/cdefs.h>

typedef struct {
    unsigned long __regs[8];
    unsigned long __savemask;
    sigset_t __mask;
} jmp_buf[1];
typedef jmp_buf sigjmp_buf;

__BEGIN_DECLS
int setjmp(jmp_buf env) __attribute__((__returns_twice__));
int _setjmp(jmp_buf env) __attribute__((__returns_twice__));
int sigsetjmp(sigjmp_buf env, int savemask) __attribute__((__returns_twice__));
__dead void longjmp(jmp_buf env, int value);
__dead void _longjmp(jmp_buf env, int value);
__dead void siglongjmp(sigjmp_buf env, int value);
__END_DECLS

#endif
