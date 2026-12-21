/* Tests of the C library against the one of the build machine. */
#ifndef LIBC_TEST_H
#define LIBC_TEST_H
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif
struct test {
    const char *name;
    void (*run)(void);
    struct test *next;
};
void add_test(struct test *t);
extern int checks, failures;
extern int scale;                       /* -x N: more random cases */
#ifdef __cplusplus
}
#endif
/* A test function that registers itself. */
#define TEST(name)                                                             \
    static void name(void);                                                    \
    __attribute__((constructor)) static void register_##name(void)             \
    {                                                                          \
        static struct test t = { #name, name, 0 };                             \
        add_test(&t);                                                          \
    }                                                                          \
    static void name(void)
#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        checks++;                                                              \
        if (!(cond) && failures++ < 100) {                                     \
            printf("%s:%d: %s: ", __FILE__, __LINE__, #cond);                  \
            printf("" __VA_ARGS__);                                            \
            printf("\n");                                                      \
        }                                                                      \
    } while (0)

static inline uint64_t rnd(void)        /* xorshift, the same numbers every time */
{
    static uint64_t s = 0x9e3779b97f4a7c15;
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return s * 0x2545f4914f6cdd1d;
}
static inline unsigned below(unsigned n) { return (unsigned)(rnd() >> 33) % n; }
#endif
