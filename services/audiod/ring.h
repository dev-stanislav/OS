// The service's end of the shared ring of one stream.
#pragma once

#include <luma/audio.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace audiod {

class SharedRing {
public:
    // nullptr when there is no memory.
    static std::unique_ptr<SharedRing> create(uint32_t rate, uint32_t channels, uint32_t format,
                                              uint32_t frames);
    ~SharedRing();
    SharedRing(const SharedRing&) = delete;

    int releaseFd();            // to be sent to the program, then closed
    uint32_t capacity() const { return capacity_; }
    // Set when the program wrote impossible counters or shrank the memory.
    bool broken() const { return broken_.load(std::memory_order_relaxed); }

    uint32_t available();       // frames, checked
    uint32_t readIndex() const { return uint32_t(consumed_); }
    uint64_t consumed() const { return consumed_; }
    // At most available() frames, as float, without NaN and absurd values.
    void take(float* out, uint32_t frames);
    // Moves on to `index` if it lies between read and write.
    bool skipTo(uint32_t index);

    // True once when the program waits for room and there is enough.
    bool takeWaiter();
    void setState(luma_audio_state state);
    void countUnderrun();
    void publish(uint64_t timeNs, uint32_t delayFrames);

private:
    SharedRing() = default;
    luma_audio_ring* shared_ = nullptr;
    char* data_ = nullptr;
    size_t bytes_ = 0;
    uint32_t capacity_ = 0, channels_ = 0, format_ = 0, frameBytes_ = 0, underruns_ = 0;
    uint64_t consumed_ = 0;
    int fd_ = -1, slot_ = -1;
    std::atomic<bool> broken_{false};
};

}  // namespace audiod
