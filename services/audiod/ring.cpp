#include "ring.h"

#include <minios.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cmath>
#include <cstring>

namespace audiod {

namespace {

constexpr size_t kHeader = 4096;

// The program shares the memory object and could shrink it while the service
// reads: that access raises SIGBUS (or SIGSEGV).  The handler puts private
// zero pages in place of the ring and marks it, so only that stream ends.
struct Guard {
    std::atomic<uintptr_t> base{0};
    size_t size = 0;
    std::atomic<bool>* broken = nullptr;
};
Guard guards[256];

void onFault(int sig, siginfo_t* info, void*)
{
    uintptr_t at = (uintptr_t)info->si_addr;
    for (auto& g : guards) {
        uintptr_t base = g.base.load(std::memory_order_acquire);
        if (!base || at < base || at - base >= g.size) continue;
        if (g.broken->exchange(true)) break;
        if (mmap(reinterpret_cast<void*>(base), g.size, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED)
            break;
        return;
    }
    signal(sig, SIG_DFL);       // a real fault: happens again, now fatal
}

int guard(void* base, size_t size, std::atomic<bool>* broken)
{
    static bool installed = false;
    if (!installed) {
        struct sigaction action = {};
        action.sa_sigaction = onFault;
        action.sa_flags = int(SA_SIGINFO);
        sigemptyset(&action.sa_mask);
        sigaction(SIGBUS, &action, nullptr);
        sigaction(SIGSEGV, &action, nullptr);
        installed = true;
    }
    for (int i = 0; i < int(sizeof(guards) / sizeof(guards[0])); i++) {
        if (guards[i].base.load()) continue;
        guards[i].size = size;
        guards[i].broken = broken;
        guards[i].base.store(uintptr_t(base), std::memory_order_release);
        return i;
    }
    return -1;
}

inline uint32_t load(const uint32_t& field) { return __atomic_load_n(&field, __ATOMIC_ACQUIRE); }
inline void store(uint32_t& field, uint32_t v) { __atomic_store_n(&field, v, __ATOMIC_RELEASE); }

inline float sane(float v) { return v > -64.0f && v < 64.0f ? v : 0.0f; }     // NaN, too

}  // namespace

std::unique_ptr<SharedRing> SharedRing::create(uint32_t rate, uint32_t channels, uint32_t format,
                                               uint32_t frames)
{
    static_assert(sizeof(luma_audio_ring) == 192 && sizeof(luma_audio_request) == 160);
    uint32_t capacity = 256;
    while (capacity < frames && capacity < LUMA_AUDIO_MAX_RING) capacity *= 2;
    std::unique_ptr<SharedRing> r(new SharedRing);
    r->capacity_ = capacity;
    r->channels_ = channels;
    r->format_ = format;
    r->frameBytes_ = channels * (format == LUMA_AUDIO_F32 ? 4 : 2);
    r->bytes_ = (kHeader + size_t(capacity) * r->frameBytes_ + 4095) & ~size_t(4095);
    r->fd_ = minios_shm_create("audio stream", r->bytes_);
    if (r->fd_ < 0) return nullptr;
    void* p = mmap(nullptr, r->bytes_, PROT_READ | PROT_WRITE, MAP_SHARED, r->fd_, 0);
    if (p == MAP_FAILED) return nullptr;
    r->shared_ = static_cast<luma_audio_ring*>(p);
    r->data_ = static_cast<char*>(p) + kHeader;
    r->slot_ = guard(p, r->bytes_, &r->broken_);
    if (r->slot_ < 0) return nullptr;
    luma_audio_ring& s = *r->shared_;
    s.version = LUMA_AUDIO_VERSION;
    s.rate = rate, s.channels = channels, s.format = format;
    s.capacity = capacity, s.frame_bytes = r->frameBytes_, s.data_offset = kHeader;
    return r;
}

SharedRing::~SharedRing()
{
    if (slot_ >= 0) guards[slot_].base.store(0, std::memory_order_release);
    if (shared_) munmap(shared_, bytes_);
    if (fd_ >= 0) close(fd_);
}

int SharedRing::releaseFd()
{
    int fd = fd_;
    fd_ = -1;
    return fd;
}

uint32_t SharedRing::available()
{
    uint32_t filled = load(shared_->write) - readIndex();
    if (filled > capacity_) broken_ = true;
    return broken() ? 0 : filled;
}

void SharedRing::take(float* out, uint32_t frames)
{
    uint32_t at = readIndex() & (capacity_ - 1);
    for (uint32_t left = frames; left;) {
        uint32_t n = left < capacity_ - at ? left : capacity_ - at;
        const char* from = data_ + size_t(at) * frameBytes_;
        size_t samples = size_t(n) * channels_;
        if (format_ == LUMA_AUDIO_F32) {
            memcpy(out, from, samples * 4);
            for (size_t i = 0; i < samples; i++) out[i] = sane(out[i]);
        } else {
            auto in = reinterpret_cast<const int16_t*>(from);
            for (size_t i = 0; i < samples; i++) out[i] = float(in[i]) * (1.0f / 32768.0f);
        }
        out += samples;
        left -= n;
        at = 0;
    }
    consumed_ += frames;
    store(shared_->read, readIndex());
}

bool SharedRing::skipTo(uint32_t index)
{
    uint32_t step = index - readIndex();
    if (step > available()) return false;
    consumed_ += step;
    store(shared_->read, readIndex());
    return true;
}

bool SharedRing::takeWaiter()
{
    if (!load(shared_->armed)) return false;
    uint32_t want = load(shared_->want), room = capacity_ - available();
    if (room < (want < capacity_ ? want : capacity_)) return false;
    return __atomic_exchange_n(&shared_->armed, 0, __ATOMIC_ACQ_REL) != 0;
}

void SharedRing::setState(luma_audio_state state)
{
    __atomic_store_n(&shared_->state, uint32_t(state), __ATOMIC_SEQ_CST);
}

void SharedRing::countUnderrun() { store(shared_->underruns, ++underruns_); }

void SharedRing::publish(uint64_t timeNs, uint32_t delay)
{
    luma_audio_ring& s = *shared_;
    uint32_t sequence = s.sequence | 1;
    __atomic_store_n(&s.sequence, sequence, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_store_n(&s.consumed_lo, uint32_t(consumed_), __ATOMIC_RELAXED);
    __atomic_store_n(&s.consumed_hi, uint32_t(consumed_ >> 32), __ATOMIC_RELAXED);
    __atomic_store_n(&s.time_lo, uint32_t(timeNs), __ATOMIC_RELAXED);
    __atomic_store_n(&s.time_hi, uint32_t(timeNs >> 32), __ATOMIC_RELAXED);
    __atomic_store_n(&s.delay, delay, __ATOMIC_RELAXED);
    __atomic_store_n(&s.sequence, sequence + 1, __ATOMIC_RELEASE);
}

}  // namespace audiod
