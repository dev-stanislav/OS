/* Kernel random numbers: a ChaCha20 generator with fast key erasure.
 *
 * Entropy (RDRAND, clock jitter, interrupt timing, whatever drivers add) is
 * folded into the 256-bit key.  Every request first replaces the key with
 * fresh output, so earlier output cannot be recovered from a later state. */
#define LOG_CHANNEL "random"
#include "chacha.h"
#include <arch/io.h>
#include <arch/x86.h>
#include <kernel/dev.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/time.h>

static u32 key[8];
static u64 generation;
static struct spinlock lock = SPINLOCK_INIT;
static u32 fast_pool[4];
static unsigned fast_count;

/* key = F(key xor input): input can only add to what the key hides. */
static void mix_locked(const void *data, size_t n)
{
    static const u32 nonce[3] = {0x4d697820, 0x696e7075, 0x74202020};
    const u8 *p = data;
    u8 block[64];
    do {
        size_t take = MIN(n, sizeof(key));
        u32 chunk[8] = {0};
        memcpy(chunk, p, take);
        for (unsigned i = 0; i < 8; i++) key[i] ^= chunk[i];
        chacha20_block(key, (u32)generation++, nonce, block);
        memcpy(key, block, sizeof(key));
        p += take;
        n -= take;
    } while (n);
    memset(block, 0, sizeof(block));
}

void random_add_entropy(const void *data, size_t n, unsigned bits)
{
    (void)bits;                         /* the generator never blocks */
    if (!n) return;
    irqflags_t flags = spin_lock(&lock);
    mix_locked(data, n);
    spin_unlock(&lock, flags);
}

void random_bytes(void *buf, size_t n)
{
    u32 subkey[8], nonce[3];
    u8 block[64];
    /* One block under the lock: half becomes the next key, half the key of
     * this request, which then runs without holding up interrupts. */
    irqflags_t flags = spin_lock(&lock);
    nonce[0] = (u32)generation;
    nonce[1] = (u32)(generation >> 32);
    nonce[2] = 0x72616e64;
    generation++;
    chacha20_block(key, 0, nonce, block);
    memcpy(key, block, sizeof(key));
    memcpy(subkey, block + 32, sizeof(subkey));
    spin_unlock(&lock, flags);

    u8 *out = buf;
    for (u32 counter = 1; n; counter++) {
        size_t take = MIN(n, sizeof(block));
        chacha20_block(subkey, counter, nonce, block);
        memcpy(out, block, take);
        out += take;
        n -= take;
    }
    memset(block, 0, sizeof(block));
    memset(subkey, 0, sizeof(subkey));
}

u32 random_u32(void)
{
    u32 v;
    random_bytes(&v, sizeof(v));
    return v;
}

/* Interrupt arrival times are hard to predict from outside; collect their
 * low bits cheaply and stir them in every 64 interrupts. */
void random_irq_sample(unsigned irq)
{
    u32 sample = cpu_has(CPU_TSC) ? (u32)rdtsc() : (u32)ktime_ns();
    u32 *slot = &fast_pool[fast_count & 3];
    *slot = ((*slot << 7) | (*slot >> 25)) ^ sample ^ (irq * 0x9E3779B1u);
    if (++fast_count % 64 == 0) random_add_entropy(fast_pool, sizeof(fast_pool), 8);
}

static bool rdrand32(u32 *out)
{
    for (int tries = 0; tries < 10; tries++) {
        u8 ok;
        __asm__ volatile("rdrand %0; setc %1" : "=r"(*out), "=qm"(ok) : : "cc");
        if (ok) return true;
    }
    return false;
}

void random_init(void)
{
    u32 seed[16] = {0};
    unsigned hardware = 0;
    if (cpu_has(CPU_RDRAND))
        for (unsigned i = 0; i < 8; i++) hardware += rdrand32(&seed[i]);
    s64 wall = realtime_ns();
    memcpy(&seed[8], &wall, sizeof(wall));
    random_add_entropy(seed, sizeof(seed), hardware * 32);
    /* Timing of port accesses varies with caches, the bus and, in a virtual
     * machine, the host: 256 samples of the low TSC bits. */
    if (cpu_has(CPU_TSC)) {
        for (unsigned round = 0; round < 16; round++) {
            for (unsigned i = 0; i < 16; i++) {
                io_wait();
                seed[i] = (seed[i] << 5) ^ (u32)rdtsc();
            }
            random_add_entropy(seed, sizeof(seed), 16);
        }
    }
    memset(seed, 0, sizeof(seed));
    kinfo("ChaCha20 generator seeded (%s)",
          hardware ? "RDRAND, clock jitter" : cpu_has(CPU_TSC) ? "clock jitter" : "clock only");
}
