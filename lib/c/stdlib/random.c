/* Pseudo-random sequences (reproducible) and real randomness. */
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include "libc.h"

/* splitmix64: every seed gives a good sequence. */
static uint64_t next(uint64_t *state)
{
    uint64_t z = (*state += 0x9e3779b97f4a7c15u);
    z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9u;
    z = (z ^ z >> 27) * 0x94d049bb133111ebu;
    return z ^ z >> 31;
}
static uint64_t rand_state = 1, random_state = 1;
int rand(void) { return (int)(next(&rand_state) >> 33); }
void srand(unsigned seed) { rand_state = seed; }
int rand_r(unsigned *seed)
{
    uint64_t s = *seed;
    int r = (int)(next(&s) >> 33);
    *seed = *seed * 1103515245u + 12345u;
    return r;
}
long random(void) { return (long)(next(&random_state) >> 33); }
void srandom(unsigned seed) { random_state = seed; }

/* The 48-bit generator POSIX specifies exactly. */
static uint64_t x48 = 0x1234abcd330eu;
static uint64_t step48(void) { return x48 = (x48 * 0x5deece66du + 11) & 0xffffffffffffu; }
void srand48(long seed) { x48 = (uint64_t)(uint32_t)seed << 16 | 0x330e; }
double drand48(void) { return (double)step48() / 281474976710656.0; }
long lrand48(void) { return (long)(step48() >> 17); }
long mrand48(void) { return (long)(int32_t)(step48() >> 16); }

/* --- Kernel randomness, buffered ----------------------------------------- */
ssize_t getrandom(void *buf, size_t len, unsigned flags) { return SCE(SYS_getrandom, buf, len, flags); }
int getentropy(void *buf, size_t len)
{
    if (len > 256) {
        errno = EIO;
        return -1;
    }
    for (size_t done = 0; done < len;) {
        long n = SC(SYS_getrandom, (char *)buf + done, len - done, 0);
        if (n == -EINTR) continue;
        if (n <= 0) {
            errno = n ? (int)-n : EIO;
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

static unsigned char pool[256];
static size_t pool_left;
static unsigned pool_generation;
static lock_t pool_lock;

void arc4random_buf(void *buf, size_t len)
{
    unsigned char *p = buf;
    lock(&pool_lock);
    /* A forked child must not repeat the parent's numbers. */
    if (pool_generation != __libc.generation) pool_left = 0, pool_generation = __libc.generation;
    while (len) {
        if (!pool_left) {
            if (getentropy(pool, sizeof(pool)) < 0) __fatal("no source of randomness");
            pool_left = sizeof(pool);
        }
        size_t n = len < pool_left ? len : pool_left;
        unsigned char *from = pool + sizeof(pool) - pool_left;
        memcpy(p, from, n);
        memset(from, 0, n);
        pool_left -= n;
        p += n;
        len -= n;
    }
    unlock(&pool_lock);
}
uint32_t arc4random(void)
{
    uint32_t v;
    arc4random_buf(&v, sizeof(v));
    return v;
}
uint32_t arc4random_uniform(uint32_t bound)
{
    if (bound < 2) return 0;
    uint32_t reject = -bound % bound, v;        /* 2^32 mod bound */
    do v = arc4random();
    while (v < reject);
    return v % bound;
}
