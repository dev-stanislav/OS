/* Floating-point environment: the x87 unit (long double) and SSE (the rest)
 * have separate controls, which are kept equal. */
#include <fenv.h>

static unsigned short status(void)
{
    unsigned short s;
    __asm__ volatile("fnstsw %0" : "=am"(s));
    return s;
}
static unsigned get_mxcsr(void)
{
    unsigned v;
    __asm__ volatile("stmxcsr %0" : "=m"(v));
    return v;
}
static void set_mxcsr(unsigned v) { __asm__ volatile("ldmxcsr %0" : : "m"(v)); }

int feclearexcept(int mask)
{
    mask &= FE_ALL_EXCEPT;
    unsigned x87 = status() & FE_ALL_EXCEPT;
    /* fnclex clears everything: move the flags to keep over to SSE. */
    if (x87 & (unsigned)mask) __asm__ volatile("fnclex");
    else x87 = 0;
    set_mxcsr((get_mxcsr() | x87) & ~(unsigned)mask);
    return 0;
}
int feraiseexcept(int mask)
{
    set_mxcsr(get_mxcsr() | (unsigned)(mask & FE_ALL_EXCEPT));
    return 0;
}
int fetestexcept(int mask) { return (int)(status() | get_mxcsr()) & mask & FE_ALL_EXCEPT; }
int fegetexceptflag(fexcept_t *flags, int mask) { return *flags = (fexcept_t)fetestexcept(mask), 0; }
int fesetexceptflag(const fexcept_t *flags, int mask)
{
    feclearexcept(~*flags & mask);
    return feraiseexcept(*flags & mask);
}

int fegetround(void) { return (int)(get_mxcsr() >> 3) & FE_TOWARDZERO; }
int fesetround(int mode)
{
    unsigned short control;
    if (mode & ~FE_TOWARDZERO) return -1;
    __asm__ volatile("fnstcw %0" : "=m"(control));
    control = (unsigned short)((control & ~FE_TOWARDZERO) | mode);
    __asm__ volatile("fldcw %0" : : "m"(control));
    set_mxcsr((get_mxcsr() & ~((unsigned)FE_TOWARDZERO << 3)) | (unsigned)mode << 3);
    return 0;
}

int fegetenv(fenv_t *env)
{
    /* fnstenv masks all exceptions; loading it back undoes that. */
    __asm__ volatile("fnstenv %0; fldenv %0" : "+m"(env->__x87));
    env->__mxcsr = get_mxcsr();
    return 0;
}
int feholdexcept(fenv_t *env)
{
    fegetenv(env);
    return feclearexcept(FE_ALL_EXCEPT);
}
int fesetenv(const fenv_t *env)
{
    if (env == FE_DFL_ENV) {
        __asm__ volatile("fninit");
        set_mxcsr(0x1f80);
        return 0;
    }
    __asm__ volatile("fldenv %0" : : "m"(env->__x87));
    set_mxcsr(env->__mxcsr);
    return 0;
}
int feupdateenv(const fenv_t *env)
{
    int raised = fetestexcept(FE_ALL_EXCEPT);
    fesetenv(env);
    return feraiseexcept(raised);
}
