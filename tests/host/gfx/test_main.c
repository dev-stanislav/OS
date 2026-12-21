/* Test runner: `test [-v] [name prefix]`. */
#include "test.h"
#include <stdarg.h>
#include <time.h>

struct test { const char *name; void (*fn)(void); };
static struct test tests[512];
static int ntests, failures;
static const char *current;
bool test_verbose;
static uint32_t rng = 0x12345678;

void test_register(const char *name, void (*fn)(void))
{
    if (ntests < GFX_COUNT(tests)) tests[ntests].name = name, tests[ntests++].fn = fn;
}

void test_fail(const char *file, int line, const char *fmt, ...)
{
    va_list ap;
    if (++failures > 60) return;                /* one broken loop is enough */
    fprintf(stderr, "FAIL %s (%s:%d): ", current, file, line);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

uint32_t test_random(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
void test_seed(uint32_t seed) { rng = seed ? seed : 1; }

uint64_t test_time_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

double test_alpha_area(const gfx_surface *s)
{
    double sum = 0;
    for (int y = 0; y < s->height; y++)
        for (int x = 0; x < s->width; x++) sum += px_at(s, x, y) >> 24;
    return sum / 255.0;
}

static int by_name(const void *a, const void *b)
{
    return strcmp(((const struct test *)a)->name, ((const struct test *)b)->name);
}

int main(int argc, char **argv)
{
    const char *prefix = "";
    int run = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) test_verbose = true;
        else prefix = argv[i];
    }
    qsort(tests, (size_t)ntests, sizeof(tests[0]), by_name);
    for (int i = 0; i < ntests; i++) {
        if (strncmp(tests[i].name, prefix, strlen(prefix))) continue;
        int before = failures;
        uint64_t start = test_time_ms();
        current = tests[i].name;
        test_seed(0x12345678u + (uint32_t)i);
        tests[i].fn();
        run++;
        if (test_verbose || failures != before)
            printf("%-4s %s (%llu ms)\n", failures == before ? "ok" : "FAIL", tests[i].name,
                   (unsigned long long)(test_time_ms() - start));
    }
    printf("%d tests, %d failures\n", run, failures);
    return failures ? 1 : 0;
}
