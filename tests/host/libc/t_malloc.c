#include "test.h"
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

void *ml_malloc(size_t), *ml_calloc(size_t, size_t), *ml_realloc(void *, size_t);
void *ml_memalign(size_t, size_t);
void ml_free(void *);
size_t ml_malloc_usable_size(void *);

#define SLOTS 2000
static struct { unsigned char *p; size_t n; unsigned char tag; } slot[SLOTS];

static size_t random_size(void)
{
    switch (below(20)) {
    case 0: return below(300000);
    case 1: return below(20000);
    case 2: return 0;
    case 3: return below(3000000) * !below(8);
    default: return below(600);
    }
}
static int intact(int i)
{
    size_t n = slot[i].n;
    for (size_t k = 0; k < n; k += n > 5000 ? 997 : 1)
        if (slot[i].p[k] != slot[i].tag) return 0;
    return !n || slot[i].p[n - 1] == slot[i].tag;
}
static void fill(int i, unsigned char *p, size_t n)
{
    slot[i].p = p, slot[i].n = n, slot[i].tag = (unsigned char)rnd();
    if (n) memset(p, slot[i].tag, n);
}
TEST(malloc_stress)
{
    for (int step = 0; step < 1000000 * scale; step++) {
        int i = (int)below(SLOTS);
        size_t n = random_size();
        if (!slot[i].p) {
            unsigned char *p;
            size_t align = 16;
            unsigned how = below(10);
            if (how == 0) {
                p = ml_calloc(n / 8 + 1, 8);
                n = (n / 8 + 1) * 8;
                for (size_t k = 0; k < n; k += n > 5000 ? 997 : 1) CHECK(!p[k], "calloc");
            } else if (how == 1) {
                align = (size_t)16 << below(9);
                p = ml_memalign(align, n);
            } else {
                p = ml_malloc(n);
            }
            CHECK(p && !((uintptr_t)p & (align - 1)), "%p %zu", (void *)p, align);
            CHECK(ml_malloc_usable_size(p) >= n);
            fill(i, p, n);
        } else if (below(4) == 0) {
            CHECK(intact(i));
            size_t old = slot[i].n, min = old < n ? old : n;
            unsigned char *p = ml_realloc(slot[i].p, n ? n : 1), tag = slot[i].tag;
            CHECK(p && !((uintptr_t)p & 15));
            for (size_t k = 0; k < min; k += min > 5000 ? 997 : 1)
                if (p[k] != tag) {
                    CHECK(0, "realloc %zu -> %zu lost byte %zu", old, n, k);
                    break;
                }
            fill(i, p, n);
        } else {
            CHECK(intact(i), "slot %d size %zu", i, slot[i].n);
            ml_free(slot[i].p);
            slot[i].p = NULL;
        }
    }
    for (int i = 0; i < SLOTS; i++) ml_free(slot[i].p), slot[i].p = NULL;
    errno = 0;
    CHECK(!ml_malloc(SIZE_MAX) && !ml_malloc(SIZE_MAX / 2) && !ml_malloc(SIZE_MAX - 4096)
          && !ml_calloc(SIZE_MAX / 4, 8));
}

/* Misuse must end the program with a message. */
static int aborts(void (*misuse)(void), char *message, size_t size)
{
    int fd[2], status;
    if (pipe(fd)) return 0;
    pid_t pid = fork();
    if (!pid) {
        signal(SIGABRT, SIG_DFL);
        dup2(fd[1], 2);
        misuse();
        _exit(0);
    }
    close(fd[1]);
    ssize_t n = read(fd[0], message, size - 1);
    message[n > 0 ? n : 0] = 0;
    close(fd[0]);
    waitpid(pid, &status, 0);
    return status && n > 0;
}
static void double_free(void)
{
    void *p = ml_malloc(100);
    ml_free(p);
    ml_free(p);
}
static void double_free_later(void)
{
    void *p = ml_malloc(100), *q[100];
    ml_free(p);
    for (int i = 0; i < 100; i++) q[i] = ml_malloc(200);
    for (int i = 0; i < 100; i++) ml_free(q[i]);
    ml_free(p);
}
static void double_free_large(void)
{
    void *p = ml_malloc(5000), *q = ml_malloc(5000);
    ml_free(p);
    ml_free(p);
    ml_free(q);
}
static void bad_pointer(void)
{
    char *p = ml_malloc(100);
    ml_free(p + 16);
}
static void overflow(void)
{
    char *p = ml_malloc(40), *q = ml_malloc(40);
    size_t n = ml_malloc_usable_size(p);
    for (size_t i = 0; i < n + 8; i++) p[i] = 'x';
    ml_free(q);
    ml_free(p);
}
TEST(malloc_misuse)
{
    char msg[300];
#define ABORTS(f) CHECK(aborts(f, msg, sizeof(msg)), #f ": %s", msg)
    ABORTS(double_free);
    ABORTS(double_free_later);
    ABORTS(double_free_large);
    ABORTS(bad_pointer);
    ABORTS(overflow);
}
