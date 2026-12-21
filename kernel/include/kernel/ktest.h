/* In-kernel tests.  KTEST(name) { KEXPECT(...); }
 *
 * Compiled into every kernel, executed only with `ktest` on the command line
 * (or `ktest=prefix`).  Serial protocol:
 *     [KTEST] RUN name / PASS name / FAIL name: file:line: message
 *     [KTEST] DONE passed=N failed=M
 * after which the machine exits through the QEMU debug-exit port. */
#pragma once

#include <kernel/types.h>

struct ktest {
    const char *name;
    void (*fn)(void);
};
void ktest_fail(const char *file, int line, const char *fmt, ...) __printf(3, 4);
int ktest_run_all(const char *prefix);          /* returns failures */

/* The host test harness (tests/host) overrides the section name. */
#ifndef KTEST_SECTION
#define KTEST_SECTION ".ktest"
#endif
#define KTEST(id)                                                              \
    static void ktest_##id(void);                                              \
    static const struct ktest __ktest_##id                                     \
        __used __section(KTEST_SECTION) __aligned(sizeof(void *)) = {#id, ktest_##id}; \
    static void ktest_##id(void)

/* Records a failure and returns from the test function. */
#define KEXPECT(cond)                                                          \
    do {                                                                       \
        if (!(cond)) {                                                         \
            ktest_fail(__FILE__, __LINE__, "%s", #cond);                       \
            return;                                                            \
        }                                                                      \
    } while (0)
#define KEXPECT_EQ(a, b)                                                       \
    do {                                                                       \
        s64 __a = (s64)(a), __b = (s64)(b);                                    \
        if (__a != __b) {                                                      \
            ktest_fail(__FILE__, __LINE__, "%s == %s (%lld vs %lld)", #a, #b,  \
                       (long long)__a, (long long)__b);                        \
            return;                                                            \
        }                                                                      \
    } while (0)
