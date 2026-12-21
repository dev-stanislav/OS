#include <audio/audio.h>
#include <audio/dsp.h>
#include <fcntl.h>
#include <minios.h>
#include <poll.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "client.h"

namespace audio {

namespace {
struct Locked {
    explicit Locked(pthread_mutex_t& m) : m_(m) { pthread_mutex_lock(&m_); }
    ~Locked() { pthread_mutex_unlock(&m_); }
    pthread_mutex_t& m_;
};
inline uint32_t load(const uint32_t& field) { return __atomic_load_n(&field, __ATOMIC_ACQUIRE); }
}  // namespace

// All fields belong to `mutex`, which is never held while waiting.  At most one
// thread, the writer, waits; it says so in `waiting`, and close() lets it leave
// before anything is taken down.
struct Output::Impl {
    pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t left = PTHREAD_COND_INITIALIZER;
    Options options;
    Connection connection;
    bool opened = false, closing = false, paused = false, started = false;
    bool draining = false, drained = false;
    int waiting = 0;
    unsigned epoch = 0;             // interrupt() and flush() advance it
    int wake[2] = {-1, -1};
    uint64_t retryAt = 0, startedAt = 0;

    luma_audio_ring* ring = nullptr;
    char* data = nullptr;
    size_t bytes = 0;
    uint32_t capacity = 0, limit = 0, frameBytes = 0;   // limit: what was asked for
    uint64_t written = 0, base = 0;                     // frames; base = at the last flush
    int64_t offset = 0;                                 // heard before a reconnection
    mutable int64_t reached = 0;

    pthread_t thread = {};
    bool threaded = false;

    ~Impl()
    {
        for (int fd : wake)
            if (fd >= 0) ::close(fd);
    }

    bool attach(std::string* error)
    {
        auto fail = [&](const std::string& reason) {
            if (error) *error = reason;
            detachRing();
            connection.close();
            return false;
        };
        if (!connection.open(error)) return false;
        luma_audio_request r = {};
        r.op = LUMA_AUDIO_OPEN;
        r.value[0] = uint32_t(options.rate), r.value[1] = uint32_t(options.channels);
        r.value[2] = options.int16 ? LUMA_AUDIO_S16 : LUMA_AUDIO_F32;
        r.value[3] = limit;
        r.value[4] = uint32_t(options.volume);
        setText(r.app, applicationName());
        setText(r.title, options.title);
        luma_audio_reply reply = {};
        int fd = -1;
        long n = connection.send(r) ? connection.answer(LUMA_AUDIO_OPEN, &reply, sizeof(reply), &fd) : -EPIPE;
        if (n < 0 || reply.status < 0 || fd < 0) {
            if (fd >= 0) ::close(fd);
            return fail(std::string("The sound service refused the stream: ") +
                        strerror(int(n < 0 ? -n : reply.status < 0 ? -reply.status : EPROTO)));
        }
        capacity = reply.value[0];
        frameBytes = uint32_t(options.channels) * (options.int16 ? 2 : 4);
        bytes = 4096 + size_t(capacity) * frameBytes;
        struct stat st;
        bool good = capacity && !(capacity & (capacity - 1)) && capacity <= LUMA_AUDIO_MAX_RING &&
                    capacity >= limit && !fstat(fd, &st) && uint64_t(st.st_size) >= bytes;
        void* p = good ? mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
        ::close(fd);
        if (p == MAP_FAILED) return fail("The sound buffer cannot be mapped");
        ring = static_cast<luma_audio_ring*>(p);
        data = static_cast<char*>(p) + 4096;
        written = base = 0;
        started = false;
        return true;
    }
    void detachRing()
    {
        if (ring) munmap(ring, bytes);
        ring = nullptr;
    }
    void lost()
    {
        offset = position();
        detachRing();
        connection.close();
        retryAt = monotonicNs() + 300000000u;
    }

    void send(uint32_t op, uint32_t value = 0)
    {
        if (ring && !connection.send(op, value)) lost();
    }
    void start(bool force)
    {
        // The service may have stopped a stream that was empty for long; it also
        // needs a moment before the state changes.
        uint64_t now = monotonicNs();
        if (!ring || paused) return;
        if (started && !force) {
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            if (load(ring->state) != LUMA_AUDIO_STOPPED || now - startedAt < 200000000u) return;
        }
        started = true;
        startedAt = now;
        send(LUMA_AUDIO_START);
    }
    uint32_t filled() const { return ring ? uint32_t(written) - load(ring->read) : 0; }
    size_t room() const
    {
        uint32_t f = filled();
        return ring && f < limit ? limit - f : 0;
    }

    uint64_t heard() const          // frames of this connection, including flushed ones
    {
        uint32_t before, after, delay;
        uint64_t consumed, time;
        int tries = 0;
        do {
            before = load(ring->sequence);
            consumed = uint64_t(__atomic_load_n(&ring->consumed_hi, __ATOMIC_RELAXED)) << 32 |
                       __atomic_load_n(&ring->consumed_lo, __ATOMIC_RELAXED);
            time = uint64_t(__atomic_load_n(&ring->time_hi, __ATOMIC_RELAXED)) << 32 |
                   __atomic_load_n(&ring->time_lo, __ATOMIC_RELAXED);
            delay = __atomic_load_n(&ring->delay, __ATOMIC_RELAXED);
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            after = __atomic_load_n(&ring->sequence, __ATOMIC_RELAXED);
        } while ((before != after || (before & 1)) && ++tries < 1000);
        uint64_t now = monotonicNs(), passed = 0;
        // Between two reports the sound goes on; it ends with what was consumed.
        if (time && now > time) passed = std::min<uint64_t>(now - time, 1000000000u) * uint64_t(options.rate) / 1000000000u;
        uint64_t ahead = delay > passed ? delay - passed : 0;
        return std::min(consumed > ahead ? consumed - ahead : 0, written);
    }
    int64_t position() const
    {
        if (ring) {
            uint64_t h = heard();
            int64_t p = offset + int64_t(h > base ? h - base : 0);
            reached = std::max(reached, p);         // the estimate never goes back
        }
        return reached;
    }

    // Leaves the lock until the service or another thread has news.
    void wait(int timeoutMs)
    {
        struct pollfd p[2] = {{connection.fd(), POLLIN, 0}, {wake[0], POLLIN, 0}};
        waiting++;
        pthread_mutex_unlock(&mutex);
        poll(p, 2, timeoutMs);
        pthread_mutex_lock(&mutex);
        waiting--;
        pthread_cond_broadcast(&left);
        char drop[32];
        if (p[1].revents && ::read(wake[0], drop, sizeof(drop)) < 0) {}
        while (connection.fd() >= 0) {
            int e = connection.event();
            if (e == LUMA_AUDIO_DRAINED && draining) drained = true;
            if (e < 0) lost();
            if (e <= 0) break;
        }
    }
    void wakeUp()
    {
        epoch++;
        char c = 0;
        if (wake[1] >= 0 && ::write(wake[1], &c, 1) < 0) {}
    }
    // Until `frames` fit.  False: time is over, interrupted, closed.
    bool waitRoom(size_t frames, uint64_t deadline, unsigned entered)
    {
        frames = std::min<size_t>(frames, limit);
        for (;;) {
            if (closing || !opened || epoch != entered) return false;
            uint64_t now = monotonicNs();
            if (!ring && now >= retryAt && !attach(nullptr)) retryAt = now + 500000000u;
            if (ring && room() >= frames) return true;
            if (now >= deadline) return false;
            uint64_t ms = deadline == UINT64_MAX ? 1000 : (deadline - now) / 1000000 + 1;
            if (!ring) ms = std::min<uint64_t>(ms, 500);
            if (ring) {
                start(false);               // full, so there is no reason to hold back
                if (!ring) continue;
                __atomic_store_n(&ring->want, uint32_t(capacity - limit + frames), __ATOMIC_RELAXED);
                __atomic_store_n(&ring->armed, 1, __ATOMIC_SEQ_CST);
                __atomic_thread_fence(__ATOMIC_SEQ_CST);
                if (room() >= frames) return true;
            }
            wait(int(std::min<uint64_t>(ms, 1000)));
        }
    }

    template <class T> size_t write(const T* frames, size_t count, int timeoutMs)
    {
        Locked lock(mutex);
        uint64_t deadline = timeoutMs < 0 ? UINT64_MAX : monotonicNs() + uint64_t(timeoutMs) * 1000000u;
        unsigned entered = epoch;
        size_t done = 0, channels = size_t(options.channels);
        while (done < count) {
            // Not in tiny pieces: every waiting costs a switch between programs.
            size_t want = std::min<size_t>(count - done, std::max<uint32_t>(limit / 8, 1));
            if (!waitRoom(want, deadline, entered)) {
                want = !closing && ring && epoch == entered ? std::min(room(), count - done) : 0;
                if (!want) break;
            }
            size_t n = std::min(room(), count - done);
            draining = drained = false;
            for (size_t left = n; left;) {
                uint32_t at = uint32_t(written) & (capacity - 1);
                size_t part = std::min<size_t>(left, capacity - at);
                char* to = data + size_t(at) * frameBytes;
                const T* from = frames + (done + (n - left)) * channels;
                copy(from, to, part * channels);
                written += part;
                left -= part;
            }
            __atomic_store_n(&ring->write, uint32_t(written), __ATOMIC_SEQ_CST);
            done += n;
            if (started || filled() >= limit / 2) start(false);
        }
        return done;
    }
    void copy(const float* from, char* to, size_t samples)
    {
        if (options.int16) toInt16(from, reinterpret_cast<int16_t*>(to), samples);
        else memcpy(to, from, samples * 4);
    }
    void copy(const int16_t* from, char* to, size_t samples)
    {
        if (options.int16) memcpy(to, from, samples * 2);
        else toFloat(from, reinterpret_cast<float*>(to), samples);
    }

    bool drain(int timeoutMs)
    {
        Locked lock(mutex);
        if (!opened || closing) return false;
        uint64_t deadline = timeoutMs < 0 ? UINT64_MAX : monotonicNs() + uint64_t(timeoutMs) * 1000000u;
        unsigned entered = epoch;
        if (!drained && !draining && ring) {
            draining = true;
            started = true;
            send(LUMA_AUDIO_DRAIN);
        }
        while (!drained) {
            uint64_t now = monotonicNs();
            if (!ring) break;               // lost with the service: nothing left to hear
            if (closing || epoch != entered || now >= deadline) return false;
            wait(deadline == UINT64_MAX ? 1000 : int(std::min<uint64_t>((deadline - now) / 1000000 + 1, 1000)));
        }
        drained = true;
        started = draining = false;         // more frames would begin anew
        return true;
    }

    static void* entry(void* self)
    {
        static_cast<Impl*>(self)->pull();
        return nullptr;
    }
    void pull()
    {
        pthread_setname_np(pthread_self(), "audio");
        size_t block = std::max<size_t>(limit / 4, 64), channels = size_t(options.channels);
        std::vector<float> buffer(block * channels);
        for (;;) {
            bool ready;
            {
                Locked lock(mutex);
                if (closing) return;
                ready = waitRoom(block, UINT64_MAX, epoch);
            }
            if (!ready) continue;
            size_t n = std::min(options.callback(buffer.data(), block), block);
            size_t done = 0;
            // Interrupted by a flush: the rest belongs to what was dropped.
            if (n) done = write(buffer.data(), n, -1);
            if (n && done == n) continue;
            if (n) continue;
            while (!drain(-1)) {
                Locked lock(mutex);
                if (closing || !ring) return;
            }
            return;
        }
    }
};

Output::Output() : p_(std::make_unique<Impl>()) {}
Output::~Output() { close(); }

bool Output::open(const Options& options, std::string* error)
{
    close();
    Impl& p = *p_;
    if (p.wake[0] < 0) {
        if (pipe(p.wake) < 0) {
            if (error) *error = strerror(errno);
            return false;
        }
        for (int fd : p.wake) {
            fcntl(fd, F_SETFD, FD_CLOEXEC);
            fcntl(fd, F_SETFL, O_NONBLOCK);
        }
    }
    Locked lock(p.mutex);
    p.options = options;
    p.options.volume = std::clamp(options.volume, 0, 100);
    if (options.rate < LUMA_AUDIO_MIN_RATE || options.rate > LUMA_AUDIO_MAX_RATE ||
        options.channels < 1 || options.channels > 2) {
        if (error) *error = "This sample rate or number of channels cannot be played";
        return false;
    }
    int64_t frames = int64_t(options.rate) * std::max(options.bufferMs, 15) / 1000;
    p.limit = uint32_t(std::clamp<int64_t>(frames, 128, LUMA_AUDIO_MAX_RING));
    p.offset = p.reached = 0;
    p.paused = p.closing = p.draining = p.drained = false;
    if (!p.attach(error)) return false;
    p.opened = true;
    if (p.options.callback) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 512 << 10);
        p.threaded = pthread_create(&p.thread, &attr, Impl::entry, &p) == 0;
        pthread_attr_destroy(&attr);
    }
    return true;
}

void Output::close()
{
    Impl& p = *p_;
    pthread_t thread = {};
    bool join = false;
    {
        Locked lock(p.mutex);
        if (!p.opened) return;
        p.closing = true;
        p.wakeUp();
        while (p.waiting && !p.threaded) pthread_cond_wait(&p.left, &p.mutex);
        std::swap(join, p.threaded);
        thread = p.thread;
    }
    if (join) pthread_join(thread, nullptr);
    Locked lock(p.mutex);
    p.detachRing();
    p.connection.close();
    p.opened = false;
}

bool Output::isOpen() const { Locked lock(p_->mutex); return p_->opened; }
size_t Output::write(const float* f, size_t n, int ms) { return p_->write(f, n, ms); }
size_t Output::write(const int16_t* f, size_t n, int ms) { return p_->write(f, n, ms); }
size_t Output::room() const { Locked lock(p_->mutex); return p_->room(); }
size_t Output::capacity() const { Locked lock(p_->mutex); return p_->limit; }

void Output::play()
{
    Locked lock(p_->mutex);
    p_->paused = false;
    p_->start(true);
}
void Output::pause()
{
    Locked lock(p_->mutex);
    if (p_->paused) return;
    p_->paused = true;
    p_->send(LUMA_AUDIO_PAUSE);
}
bool Output::paused() const { Locked lock(p_->mutex); return p_->paused; }

void Output::flush()
{
    Impl& p = *p_;
    Locked lock(p.mutex);
    p.wakeUp();
    p.base = p.written;
    p.offset = p.reached = 0;
    p.draining = p.drained = p.started = false;
    p.send(LUMA_AUDIO_FLUSH, uint32_t(p.written));
}

bool Output::drain(int timeoutMs) { return p_->drain(timeoutMs); }
bool Output::finished() const { Locked lock(p_->mutex); return p_->drained; }

void Output::detach()
{
    Locked lock(p_->mutex);
    p_->draining = p_->started = true;
    p_->send(LUMA_AUDIO_DRAIN, 1);
}

void Output::interrupt() { Locked lock(p_->mutex); p_->wakeUp(); }

int64_t Output::position() const { Locked lock(p_->mutex); return p_->position(); }

double Output::latency() const
{
    Locked lock(p_->mutex);
    if (!p_->ring) return 0;
    uint64_t h = p_->heard();
    return double(p_->written - h) / p_->options.rate;
}

unsigned Output::underruns() const
{
    Locked lock(p_->mutex);
    return p_->ring ? load(p_->ring->underruns) : 0;
}

void Output::setVolume(int percent)
{
    Locked lock(p_->mutex);
    p_->options.volume = std::clamp(percent, 0, 100);
    p_->send(LUMA_AUDIO_VOLUME, uint32_t(p_->options.volume));
}

void Output::setTitle(const std::string& title)
{
    Locked lock(p_->mutex);
    p_->options.title = title;
    luma_audio_request r = {};
    r.op = LUMA_AUDIO_TITLE;
    setText(r.title, title);
    if (p_->ring && !p_->connection.send(r)) p_->lost();
}

}  // namespace audio
