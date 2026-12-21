/* No include guard: assert() follows NDEBUG at every inclusion. */
#include <sys/cdefs.h>

#undef assert
#ifdef NDEBUG
#define assert(expr) ((void)0)
#else
#define assert(expr)                                                           \
    ((expr) ? (void)0 : __assert_fail(#expr, __FILE__, __LINE__, __func__))
#endif

#if !defined(__cplusplus) && !defined(static_assert) && __STDC_VERSION__ < 202311L
#define static_assert _Static_assert
#endif

#ifndef _ASSERT_H
#define _ASSERT_H
__BEGIN_DECLS
__dead void __assert_fail(const char *expr, const char *file, int line,
                          const char *func);
__END_DECLS
#endif
