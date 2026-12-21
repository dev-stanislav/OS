/* A very small test framework for the libgfx host suite. */
#ifndef GFX_TEST_H
#define GFX_TEST_H

#include "internal.h"
#include <stdio.h>

void test_register(const char *name, void (*fn)(void));
void test_fail(const char *file, int line, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
extern bool test_verbose;

#define TEST(name) \
    static void name(void); \
    __attribute__((constructor)) static void register_##name(void) { test_register(#name, name); } \
    static void name(void)

#define CHECK(cond) \
    do { if (!(cond)) test_fail(__FILE__, __LINE__, "%s", #cond); } while (0)
#define CHECK_EQ(a, b) \
    do { \
        long long a_ = (long long)(a), b_ = (long long)(b); \
        if (a_ != b_) test_fail(__FILE__, __LINE__, "%s = %lld (0x%llx), expected %s = %lld (0x%llx)", \
                                #a, a_, (unsigned long long)a_, #b, b_, (unsigned long long)b_); \
    } while (0)
#define CHECK_NEAR(a, b, eps) \
    do { \
        double a_ = (a), b_ = (b); \
        if (!(a_ - b_ <= (eps) && b_ - a_ <= (eps))) \
            test_fail(__FILE__, __LINE__, "%s = %g, expected %s = %g +- %g", #a, a_, #b, b_, (double)(eps)); \
    } while (0)

/* Deterministic random numbers (xorshift), so failures repeat. */
uint32_t test_random(void);
void test_seed(uint32_t seed);
static inline int test_range(int lo, int hi) { return lo + (int)(test_random() % (uint32_t)(hi - lo + 1)); }

/* Helpers shared by the test files. */
static inline uint32_t px_at(const gfx_surface *s, int x, int y)
{
    return s->pixels[(size_t)y * (size_t)s->stride + x];
}
/* Sum of the alpha channel over the surface divided by 255: the painted area. */
double test_alpha_area(const gfx_surface *s);
/* Fonts: a synthetic one built in memory, and real ones when installed. */
const uint8_t *test_font_data(size_t *size, bool gpos);
gfx_font *test_real_font(int which);        /* 0 UI font, 1 monospace; NULL: not found */
uint64_t test_time_ms(void);

#endif
