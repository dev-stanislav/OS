#include "engine.h"

#include <base/system.h>
#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace audiod {

Engine::Engine(EngineOptions options) : options_(std::move(options))
{
    pthread_mutex_init(&mutex_, nullptr);
    pthread_mutex_init(&deviceMutex_, nullptr);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&cond_, &attr);
    pthread_condattr_destroy(&attr);
}

Engine::~Engine()
{
    if (running_) {
        pthread_mutex_lock(&mutex_);
        quit_ = true;
        pthread_cond_signal(&cond_);
        pthread_mutex_unlock(&mutex_);
        pthread_join(thread_, nullptr);
    }
    output_.reset();
    pthread_cond_destroy(&cond_);
    pthread_mutex_destroy(&mutex_);
    pthread_mutex_destroy(&deviceMutex_);
}

bool Engine::begin(std::function<void()> notify)
{
    notify_ = std::move(notify);
    running_ = pthread_create(&thread_, nullptr, entry, this) == 0;
    return running_;
}

void* Engine::entry(void* self)
{
    static_cast<Engine*>(self)->run();
    return nullptr;
}

void Engine::wake() { pthread_cond_signal(&cond_); }

EngineStatus Engine::status()
{
    Lock lock(*this);
    return status_;
}

void Engine::setStatus(luma_audio_device device, const std::string& name)
{
    if (device == status_.device && name == status_.name) return;
    status_.device = device, status_.name = name;
    mixer_.changes++;
}

// Without opening it for long: the name is only known by the driver.
void Engine::probe()
{
    {
        Lock lock(*this);
        if (status_.open && status_.device == LUMA_AUDIO_READY) return;
        if (!options_.wavFile.empty()) return setStatus(LUMA_AUDIO_READY, "file");
        struct stat st;
        bool there = !stat(options_.device.c_str(), &st);
        if (!there) return setStatus(LUMA_AUDIO_NO_DEVICE, "");
        if (status_.device == LUMA_AUDIO_READY || status_.open) return;
        uint64_t now = nowNs();
        if (probedAt_ && now - probedAt_ < 1000000000u) return;
        probedAt_ = now;
    }
    int error = 0;
    pthread_mutex_lock(&deviceMutex_);
    auto device = openDevice(options_.device, &error);
    std::string name = device ? device->name : "";
    device.reset();
    pthread_mutex_unlock(&deviceMutex_);
    Lock lock(*this);
    if (!name.empty()) setStatus(LUMA_AUDIO_READY, name);
    else setStatus(error == EBUSY ? LUMA_AUDIO_BUSY : LUMA_AUDIO_NO_DEVICE, "");
}

// Called without the lock: opening may take time.
bool Engine::openOutput()
{
    int error = 0;
    pthread_mutex_lock(&deviceMutex_);
    std::unique_ptr<Output> next = options_.wavFile.empty()
        ? openDevice(options_.device, &error)
        : openWavFile(options_.wavFile, options_.wavRate, &error);
    pthread_mutex_unlock(&deviceMutex_);
    if (next) base::logInfo("output %s, %d Hz, %d channels, period %d, buffer %d frames",
                            next->name.c_str(), next->rate, next->channels, next->period, next->buffer);
    else if (error != ENOENT && error != EBUSY)
        base::logError("cannot open the output: %s", strerror(error));
    bool found = next != nullptr;
    Lock lock(*this);
    setStatus(found ? LUMA_AUDIO_READY : error == EBUSY ? LUMA_AUDIO_BUSY : LUMA_AUDIO_NO_DEVICE,
              found ? next->name : "");
    retryAt_ = found ? 0 : nowNs() + 2000000000u;
    if (!found) {
        if (output_) return false;          // go on with the silent one
        next = openNothing();
    }
    output_ = std::move(next);
    mixer_.setRate(output_->rate);
    status_.open = true;
    status_.rate = output_->rate, status_.channels = output_->channels;
    return found;
}

void Engine::waitLocked(uint64_t ns)
{
    uint64_t until = nowNs() + ns;
    struct timespec t;
    t.tv_sec = time_t(until / 1000000000u);
    t.tv_nsec = long(until % 1000000000u);
    pthread_cond_timedwait(&cond_, &mutex_, &t);
}

void Engine::run()
{
    pthread_setname_np(pthread_self(), "mixer");
    std::vector<float> mix;
    std::vector<int16_t> samples;
    uint32_t reported = 0;
    uint64_t lastActive = 0, movedAt = 0;
    int lastDelay = -1, extra = 0, steady = 0;
    pthread_mutex_lock(&mutex_);
    while (!quit_) {
        uint64_t now = nowNs();
        bool active = mixer_.active();
        if (active) lastActive = now;
        if (mixer_.changes != reported) reported = mixer_.changes, notify_();
        if (!output_) {
            if (!active) {
                pthread_cond_wait(&cond_, &mutex_);
                continue;
            }
            pthread_mutex_unlock(&mutex_);
            openOutput();
            lastDelay = -1, extra = steady = 0;
            pthread_mutex_lock(&mutex_);
            continue;
        }
        if (!active && now - lastActive > uint64_t(options_.idleMs) * 1000000u) {
            auto old = std::move(output_);
            status_.open = false, status_.delayUs = 0;
            mixer_.silence();
            pthread_mutex_unlock(&mutex_);
            old.reset();
            pthread_mutex_lock(&mutex_);
            continue;
        }
        if (retryAt_ && now > retryAt_) {               // plugged in, or free again?
            pthread_mutex_unlock(&mutex_);
            openOutput();
            pthread_mutex_lock(&mutex_);
            continue;
        }

        // Whole hardware periods: a driver may play nothing of an unfinished one.
        Output& out = *output_;
        int quantum = out.rate / 100;
        quantum = std::min((quantum + out.period - 1) / out.period * out.period, out.buffer);
        int target = std::max(out.rate * options_.targetMs / 1000, out.lead + 2 * quantum + extra);
        target = std::max(std::min(target, out.buffer), quantum);
        pthread_mutex_unlock(&mutex_);
        int delay = out.delay();
        bool good = delay >= 0;
        // Hardware that hangs keeps saying the same.
        if (delay != lastDelay || delay + quantum <= target) lastDelay = delay, movedAt = now;
        else if (delay > 0 && now - movedAt > 1500000000u) good = false, errno = ETIMEDOUT;
        if (good && delay + quantum > target) {
            // Room for the next block opens after `excess` frames.
            uint64_t excess = uint64_t(delay + quantum - target);
            uint64_t ns = std::clamp<uint64_t>(excess * 1000000000u / uint64_t(out.rate), 500000u, 100000000u);
            // Drivers count whole periods, so the right moment must be watched for.
            if (out.lead) ns = std::min<uint64_t>(ns, 3000000u);
            pthread_mutex_lock(&mutex_);
            if (!quit_) waitLocked(ns);
            continue;
        }
        if (good && out.lead && delay > 0 && delay <= out.lead && steady > 20 && extra < 4 * quantum) {
            // The machine was busy for too long: be more careful from now on.
            extra += quantum;
            base::logInfo("late, now %d ms ahead", (target + quantum) * 1000 / out.rate);
            steady = 0;
        }
        steady++;
        pthread_mutex_lock(&mutex_);
        if (good) {
            mix.resize(size_t(quantum) * 2);
            mixer_.mix(mix.data(), size_t(quantum), nowNs(), uint32_t(delay));
            status_.delayUs = uint32_t(uint64_t(delay + quantum) * 1000000u / uint64_t(out.rate));
        }
        pthread_mutex_unlock(&mutex_);
        if (good) {
            if (out.channels == 1)
                for (int i = 0; i < quantum; i++)
                    mix[size_t(i)] = (mix[size_t(2 * i)] + mix[size_t(2 * i + 1)]) / 2;
            samples.resize(size_t(quantum * out.channels));
            audio::toInt16(mix.data(), samples.data(), samples.size());
            good = out.write(samples.data(), quantum);
        }
        pthread_mutex_lock(&mutex_);
        if (!good) {
            base::logError("the output %s failed: %s", out.name.c_str(), strerror(errno));
            output_ = openNothing();
            mixer_.setRate(output_->rate);
            setStatus(LUMA_AUDIO_NO_DEVICE, "");
            retryAt_ = now + 2000000000u;
        }
    }
    pthread_mutex_unlock(&mutex_);
}

}  // namespace audiod
