// Memory, errors and hashes of the C++ library.  __cxa_atexit and __dso_handle
// are in the C part, which also runs the destructors.
#include <functional>
#include <new>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace std {

const nothrow_t nothrow{};
static new_handler handler;
new_handler set_new_handler(new_handler h) noexcept { return __atomic_exchange_n(&handler, h, __ATOMIC_ACQ_REL); }
new_handler get_new_handler() noexcept { return __atomic_load_n(&handler, __ATOMIC_ACQUIRE); }

void __cxx_fatal(const char *message) noexcept
{
    fprintf(stderr, "%s\n", message);
    abort();
}

// Wyhash-like: multiplies 32x32 -> 64 bits, which is cheap on i686 as well.
size_t __cxx::hash_bytes(const void *data, size_t n) noexcept
{
    const unsigned char *p = static_cast<const unsigned char *>(data);
    uint64_t h = 0x9e3779b97f4a7c15u ^ n;
    auto step = [&](uint32_t a, uint32_t b) {
        h ^= (uint64_t)b << 32 | a;
        h = (uint64_t)(uint32_t)(h ^ 0x85ebca6bu) * ((uint32_t)(h >> 32) | 1) + (h >> 29 | h << 35) * 5;
    };
    for (; n >= 8; p += 8, n -= 8) {
        uint32_t w[2];
        memcpy(w, p, 8);
        step(w[0], w[1]);
    }
    if (n) {
        uint32_t w[2] = { 0, 0 };
        memcpy(w, p, n);
        step(w[0], w[1]);
    }
    step(0xc2b2ae35u, 0x27d4eb2fu);
    return size_t(h ^ h >> 32);
}

} // namespace std

static void *allocate(size_t n, size_t align, bool may_fail) noexcept
{
    if (!n) n = 1;
    for (;;) {
        void *p = align <= 2 * sizeof(void *) ? malloc(n) : aligned_alloc(align, (n + align - 1) & ~(align - 1));
        if (p || may_fail) return p;
        std::new_handler h = std::get_new_handler();
        if (!h) std::__cxx_fatal("out of memory");
        h();
    }
}
#define ALIGN(a) static_cast<size_t>(a)
void *operator new(size_t n) { return allocate(n, 0, false); }
void *operator new[](size_t n) { return allocate(n, 0, false); }
void *operator new(size_t n, const std::nothrow_t &) noexcept { return allocate(n, 0, true); }
void *operator new[](size_t n, const std::nothrow_t &) noexcept { return allocate(n, 0, true); }
void *operator new(size_t n, std::align_val_t a) { return allocate(n, ALIGN(a), false); }
void *operator new[](size_t n, std::align_val_t a) { return allocate(n, ALIGN(a), false); }
void *operator new(size_t n, std::align_val_t a, const std::nothrow_t &) noexcept { return allocate(n, ALIGN(a), true); }
void *operator new[](size_t n, std::align_val_t a, const std::nothrow_t &) noexcept { return allocate(n, ALIGN(a), true); }
void operator delete(void *p) noexcept { free(p); }
void operator delete[](void *p) noexcept { free(p); }
void operator delete(void *p, size_t) noexcept { free(p); }
void operator delete[](void *p, size_t) noexcept { free(p); }
void operator delete(void *p, const std::nothrow_t &) noexcept { free(p); }
void operator delete[](void *p, const std::nothrow_t &) noexcept { free(p); }
void operator delete(void *p, std::align_val_t) noexcept { free(p); }
void operator delete[](void *p, std::align_val_t) noexcept { free(p); }
void operator delete(void *p, size_t, std::align_val_t) noexcept { free(p); }
void operator delete[](void *p, size_t, std::align_val_t) noexcept { free(p); }
void operator delete(void *p, std::align_val_t, const std::nothrow_t &) noexcept { free(p); }
void operator delete[](void *p, std::align_val_t, const std::nothrow_t &) noexcept { free(p); }

extern "C" {
[[noreturn]] void __cxa_pure_virtual() { std::__cxx_fatal("pure virtual function called"); }
[[noreturn]] void __cxa_deleted_virtual() { std::__cxx_fatal("deleted virtual function called"); }

// Local statics, for code built without -fno-threadsafe-statics.  The compiler
// only looks at the first byte: 1 = constructed.  The second one is ours.
struct guard { uint8_t done, busy, unused[6]; };
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
int __cxa_guard_acquire(guard *g)
{
    if (__atomic_load_n(&g->done, __ATOMIC_ACQUIRE)) return 0;
    pthread_mutex_lock(&lock);
    while (g->busy) pthread_cond_wait(&changed, &lock);
    int mine = !g->done;
    g->busy = uint8_t(mine);
    pthread_mutex_unlock(&lock);
    return mine;
}
static void finish(guard *g, uint8_t done)
{
    pthread_mutex_lock(&lock);
    __atomic_store_n(&g->done, done, __ATOMIC_RELEASE);
    g->busy = 0;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}
void __cxa_guard_release(guard *g) { finish(g, 1); }
void __cxa_guard_abort(guard *g) { finish(g, 0); }
}
