// The mixing thread: keeps the output just filled enough while there is sound,
// and switches it off afterwards.
#pragma once

#include <pthread.h>

#include <functional>
#include <memory>
#include <string>

#include "mixer.h"
#include "output.h"

namespace audiod {

struct EngineOptions {
    std::string device = "/dev/audio0";
    std::string wavFile;        // instead of the device
    int wavRate = 48000;
    int targetMs = 40;          // sound queued in the device
    int idleMs = 5000;          // silence before the device is closed
};

struct EngineStatus {
    luma_audio_device device = LUMA_AUDIO_NO_DEVICE;
    std::string name;
    bool open = false;
    int rate = 48000, channels = 2;
    uint32_t delayUs = 0;
};

class Engine {
public:
    explicit Engine(EngineOptions options);
    ~Engine();
    // `notify` is called (with the lock held) when streams ended or something
    // changed that control panels show.
    bool begin(std::function<void()> notify);

    // Everything in the mixer and its streams belongs to this lock.
    class Lock {
    public:
        explicit Lock(Engine& e) : e_(e) { pthread_mutex_lock(&e_.mutex_); }
        ~Lock() { pthread_mutex_unlock(&e_.mutex_); }
        Lock(const Lock&) = delete;
        Mixer* operator->() { return &e_.mixer_; }
        Mixer& operator*() { return e_.mixer_; }
    private:
        Engine& e_;
    };
    void wake();                // with the lock held: there is something to play
    EngineStatus status();      // takes the lock
    void probe();               // looks for the device when it is closed

private:
    static void* entry(void* self);
    void run();
    bool openOutput();
    void setStatus(luma_audio_device device, const std::string& name);
    void waitLocked(uint64_t ns);

    EngineOptions options_;
    std::function<void()> notify_;
    pthread_mutex_t mutex_;
    pthread_mutex_t deviceMutex_;       // only one of us may open the device
    pthread_cond_t cond_;
    pthread_t thread_ = {};
    bool running_ = false, quit_ = false;
    Mixer mixer_;
    std::unique_ptr<Output> output_;    // used only by the thread
    EngineStatus status_;
    uint64_t retryAt_ = 0, probedAt_ = 0;
};

}  // namespace audiod
