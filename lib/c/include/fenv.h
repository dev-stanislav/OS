#ifndef _FENV_H
#define _FENV_H

#include <sys/cdefs.h>

#define FE_INVALID 1
#define FE_DIVBYZERO 4
#define FE_OVERFLOW 8
#define FE_UNDERFLOW 16
#define FE_INEXACT 32
#define FE_ALL_EXCEPT 63

#define FE_TONEAREST 0
#define FE_DOWNWARD 0x400
#define FE_UPWARD 0x800
#define FE_TOWARDZERO 0xc00

typedef unsigned short fexcept_t;
/* The x87 environment (fnstenv) followed by the SSE control register. */
typedef struct {
    unsigned __x87[7];
    unsigned __mxcsr;
} fenv_t;
#define FE_DFL_ENV ((const fenv_t *)-1)

__BEGIN_DECLS
int feclearexcept(int mask);
int fegetexceptflag(fexcept_t *flags, int mask);
int feraiseexcept(int mask);
int fesetexceptflag(const fexcept_t *flags, int mask);
int fetestexcept(int mask);
int fegetround(void);
int fesetround(int mode);
int fegetenv(fenv_t *env);
int feholdexcept(fenv_t *env);
int fesetenv(const fenv_t *env);
int feupdateenv(const fenv_t *env);
__END_DECLS

#endif
