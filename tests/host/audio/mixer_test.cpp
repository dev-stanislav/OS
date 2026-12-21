// The mixer and the shared ring without sockets, threads or a device.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <memory>

#include "check.h"
#include "services/audiod/mixer.h"

using namespace audiod;

// The program's side of a stream.
struct Client {
    int fd, events[2];
    luma_audio_ring* ring;
    char* data;
    uint32_t capacity, channels;
    Stream* stream;
    uint32_t written = 0;

    Client(Mixer& m, uint32_t rate, uint32_t channels, uint32_t format = LUMA_AUDIO_F32, uint32_t frames = 32768)
        : channels(channels)
    {
        auto s = std::make_unique<Stream>();
        s->ring = SharedRing::create(rate, channels, format, frames);
        s->rate = rate, s->channels = channels;
        capacity = s->ring->capacity();
        fd = s->ring->releaseFd();
        ring = static_cast<luma_audio_ring*>(mmap(nullptr, size(), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
        data = reinterpret_cast<char*>(ring) + ring->data_offset;
        if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0, events)) abort();
        s->socket = events[0];
        stream = s.get();
        m.streams().push_back(std::move(s));
    }
    ~Client()
    {
        munmap(ring, size());
        close(fd), close(events[0]), close(events[1]);
    }
    size_t size() const { return 4096 + size_t(capacity) * channels * 4; }
    void write(const std::vector<float>& v)
    {
        for (size_t i = 0; i < v.size(); i++)
            reinterpret_cast<float*>(data)[(written * channels + i) % (capacity * channels)] = v[i];
        written += uint32_t(v.size() / channels);
        __atomic_store_n(&ring->write, written, __ATOMIC_RELEASE);
    }
    uint32_t event()
    {
        luma_audio_reply r;
        return recv(events[1], &r, sizeof(r), 0) == sizeof(r) ? r.op : 0;
    }
};

// Mixes in blocks of 10 ms, as if the device played at once.
static std::vector<float> mix(Mixer& m, size_t frames)
{
    std::vector<float> out;
    for (size_t at = 0; at < frames; at += 480) {
        out.resize(out.size() + 960);
        m.mix(&out[out.size() - 960], 480, 1000000000u + at * 1000000000u / 48000, 0);
    }
    out.resize(frames * 2);
    return out;
}
static Mixer& loud(Mixer& m)
{
    m.setMaster(100, false);
    return m;
}
static std::vector<float> tone(double hz, double level, size_t frames, int rate = 48000, int channels = 2)
{
    std::vector<float> v;
    for (size_t i = 0; i < frames; i++)
        for (int c = 0; c < channels; c++) v.push_back(float(level * sin(2 * M_PI * hz * double(i) / rate)));
    return v;
}
// The largest step from one sample to the next: a click is much steeper than
// the tone itself.
static float steepest(const std::vector<float>& v, size_t from = 0)
{
    float most = 0;
    for (size_t i = from * 2 + 2; i < v.size(); i++) most = std::max(most, fabsf(v[i] - v[i - 2]));
    return most;
}

TEST(mixer_one_stream_is_exact)
{
    Mixer m;
    Client c(loud(m), 48000, 2);
    std::vector<float> in = tone(997, 1.0, 9600);
    c.write(in);
    CHECK(!m.active());
    c.stream->start();
    CHECK(m.active());
    auto out = mix(m, 9600);
    CHECK(out == in);
    CHECK(c.stream->state() == LUMA_AUDIO_PLAYING && c.ring->read == 9600);
    CHECK(fabsf(m.peak[0] - 1.0f) < 0.01f, "%f", double(m.peak[0]));
}

TEST(mixer_int16_and_mono)
{
    Mixer m;
    Client c(loud(m), 48000, 1, LUMA_AUDIO_S16);
    std::vector<int16_t> in(4800);
    for (size_t i = 0; i < in.size(); i++) in[i] = int16_t(i * 13 - 31200);
    memcpy(c.data, in.data(), in.size() * 2);
    c.ring->write = 4800;
    c.stream->start();
    auto out = mix(m, 4800);
    std::vector<int16_t> back(9600);
    audio::toInt16(out.data(), back.data(), 9600);
    bool same = true;
    for (size_t i = 0; i < 4800; i++) same &= back[2 * i] == in[i] && back[2 * i + 1] == in[i];
    CHECK(same);
}

TEST(mixer_adds_and_limits)
{
    Mixer m;
    std::vector<std::unique_ptr<Client>> clients;
    for (int i = 0; i < 3; i++) {
        clients.push_back(std::make_unique<Client>(loud(m), 48000, 2));
        clients.back()->write(tone(200 + 100 * i, 0.25, 9600));
        clients.back()->stream->start();
    }
    auto a = tone(200, 0.25, 9600), b = tone(300, 0.25, 9600), c = tone(400, 0.25, 9600);
    std::vector<float> want(a.size());
    for (size_t i = 0; i < want.size(); i++) want[i] = a[i] + b[i] + c[i];
    CHECK(snr(mix(m, 9600).data(), want.data(), want.size()) > 130);

    // Three at full scale: limited without corners and in order.
    for (int i = 0; i < 3; i++) clients[size_t(i)]->write(tone(200, 1.0, 9600));
    auto out = mix(m, 9600);
    float top = 0;
    for (float v : out) top = std::max(top, fabsf(v));
    CHECK(top <= 1.0f && top > 0.99f, "%f", double(top));
    CHECK(softClip(0.5f, 0.8f) == 0.5f && softClip(1.0f, 1.0f) == 1.0f && softClip(-3.0f, 1.0f) == -1.0f);
    float before = -2;
    for (float v = -4; v < 4; v += 0.001f) {
        float y = softClip(v, 0.8f);
        if (y < before || fabsf(y) > 1.0f) {
            CHECK(false, "at %f", double(v));
            break;
        }
        before = y;
    }
}

TEST(mixer_changes_do_not_click)
{
    Mixer m;
    Client c(loud(m), 48000, 2);
    double level = 0.9;
    float natural = float(level * 2 * M_PI * 300 / 48000);      // steepest part of the tone
    c.write(tone(300, level, 32000));
    c.stream->start();
    std::vector<float> all;
    auto run = [&](size_t frames) {
        auto part = mix(m, frames);
        all.insert(all.end(), part.begin(), part.end());
    };
    run(4800);
    m.setMaster(10, false);
    run(2400);
    m.setMaster(100, false);
    run(2400);
    m.setMaster(100, true);
    run(2400);
    CHECK(all.back() == 0);
    m.setMaster(100, false);
    c.stream->volume = 0.2f;
    run(2400);
    c.stream->volume = 1;
    run(2400);
    uint32_t read = c.ring->read;
    c.stream->pause();
    run(2400);
    CHECK(all.back() == 0 && c.stream->state() == LUMA_AUDIO_STOPPED);
    CHECK(c.ring->read - read < 960, "pausing used %u frames", c.ring->read - read);
    c.stream->start();
    run(2400);
    c.stream->flush(c.written);
    run(1200);
    CHECK(c.ring->read == c.written && c.ring->underruns == 0);
    c.write(tone(300, level, 4800));
    run(2400);
    c.stream->vanish();                 // the program died
    run(2400);
    CHECK(all.back() == 0 && m.takeDead().size() == 1 && !m.active());
    CHECK(steepest(all) < natural * 1.35f, "step %f, the tone alone %f", double(steepest(all)), double(natural));
}

TEST(mixer_underrun)
{
    Mixer m;
    Client c(loud(m), 48000, 2);
    c.write(std::vector<float>(2 * 1000, 0.5f));
    c.stream->start();
    auto out = mix(m, 4800);
    CHECK(c.ring->underruns == 1, "%u", c.ring->underruns);
    CHECK(steepest(out) < 0.01f && out.back() == 0, "%f", double(steepest(out)));
    c.write(std::vector<float>(2 * 1000, 0.5f));        // goes on, faded in
    out = mix(m, 960);
    CHECK(steepest(out) < 0.01f && fabsf(out.back() - 0.5f) < 1e-6f, "%f", double(steepest(out)));
    mix(m, 480);
    CHECK(c.ring->underruns == 2 && c.ring->state == LUMA_AUDIO_PLAYING);
    mix(m, 48000 * 6);
    CHECK(c.ring->state == LUMA_AUDIO_STOPPED && !m.active());
}

TEST(mixer_converts_and_drains)
{
    Mixer m;
    Client c(loud(m), 44100, 2);
    c.write(tone(1000, 0.8, 22050, 44100));
    c.stream->drain();                  // also starts
    CHECK(m.active());
    std::vector<float> out(2 * 480);
    std::vector<float> all;
    int blocks = 0;
    uint32_t event = 0;
    for (; blocks < 100 && !(event = c.event()); blocks++) {
        m.mix(out.data(), 480, 1 + uint64_t(blocks) * 10000000, 1920);
        all.insert(all.end(), out.begin(), out.end());
    }
    // 50 blocks of sound, then 40 ms until the device has played them.
    CHECK(event == LUMA_AUDIO_DRAINED && blocks >= 54 && blocks <= 56, "event %u after %d blocks", event, blocks);
    CHECK(c.ring->state == LUMA_AUDIO_FINISHED && c.ring->underruns == 0 && c.ring->delay == 0);
    CHECK(c.ring->consumed_lo == 22050);
    auto want = tone(1000, 0.8, 24000);
    double q = snr(&all[2 * 400], &want[2 * 400], 2 * 23200);
    CHECK(q > 80, "%.1f dB", q);
    float rest = 0;
    for (size_t i = 2 * 25200; i < all.size(); i++) rest = std::max(rest, fabsf(all[i]));
    CHECK(rest < 1e-3f, "%f", double(rest));
    // The same stream can begin again.
    c.write(tone(1000, 0.8, 4410, 44100));
    c.stream->start();
    all = mix(m, 4320);
    CHECK(snr(&all[2 * 400], &want[2 * 400], 2 * 3000) > 80);
}

TEST(mixer_room_event)
{
    Mixer m;
    Client c(loud(m), 48000, 2, LUMA_AUDIO_F32, 4096);
    c.write(std::vector<float>(2 * 4096, 0.1f));
    c.stream->start();
    c.ring->want = 1000;
    c.ring->armed = 1;
    mix(m, 960);
    CHECK(!c.event());
    mix(m, 480);
    CHECK(c.event() == LUMA_AUDIO_ROOM && !c.ring->armed && !c.event());
    // Absurd wishes are treated as "empty".
    c.ring->want = 0xffffffff;
    c.ring->armed = 1;
    mix(m, 4800);
    CHECK(c.event() == LUMA_AUDIO_ROOM);
}

TEST(mixer_hostile_programs)
{
    Mixer m;
    Client good(loud(m), 48000, 2), counter(m, 48000, 2), shrink(m, 48000, 2), odd(m, 48000, 2);
    auto in = tone(500, 0.3, 9600);
    good.write(in);
    good.stream->start();
    counter.ring->write = counter.capacity + 1;         // more than fits
    counter.stream->start();
    shrink.write(std::vector<float>(2 * 9600, 0.0f));
    shrink.stream->start();
    CHECK(!ftruncate(shrink.fd, 4096));                 // the service would get SIGBUS
    std::vector<float> bad(2 * 9600, NAN);
    for (size_t i = 0; i < bad.size(); i += 2) bad[i] = i % 4 ? 1e38f : -INFINITY;
    odd.write(bad);
    odd.stream->start();
    auto out = mix(m, 9600);
    CHECK(out == in, "%.1f dB", snr(out.data(), in.data(), in.size()));
    CHECK(m.takeDead().size() == 2 && m.streams().size() == 2);
    // The header page may vanish, too.
    CHECK(!ftruncate(good.fd, 0));
    mix(m, 960);
    CHECK(m.takeDead().size() == 1);
    good.ring = static_cast<luma_audio_ring*>(mmap(nullptr, good.size(), PROT_READ | PROT_WRITE,
                                                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
}

TEST(mixer_position)
{
    Mixer m;
    Client c(loud(m), 24000, 1);
    c.write(tone(100, 0.5, 9600, 24000, 1));
    c.stream->start();
    std::vector<float> out(960);
    for (int i = 0; i < 20; i++) m.mix(out.data(), 480, 5000 + uint64_t(i), 960);
    // 9600 of 48000 Hz mixed; 960 + 480 of them are not heard yet, and the
    // filter holds what it needs to look ahead.
    CHECK(c.ring->consumed_lo == 4800 + 24, "%u", c.ring->consumed_lo);
    CHECK(c.ring->delay == 720 + 24, "%u", c.ring->delay);
    CHECK(c.ring->time_lo == 5019 && !(c.ring->sequence & 1));
}

// One thread writes numbered frames in pieces of any size, the other takes
// them: nothing may be lost, repeated or seen before it is complete.
TEST(ring_race)
{
    Mixer m;
    Client c(m, 48000, 2, LUMA_AUDIO_F32, 1024);
    constexpr uint32_t kTotal = 3000000;
    pthread_t thread;
    pthread_create(&thread, nullptr, [](void* arg) -> void* {
        Client& c = *static_cast<Client*>(arg);
        unsigned seed = 5;
        while (c.written < kTotal) {
            uint32_t room = c.capacity - (c.written - __atomic_load_n(&c.ring->read, __ATOMIC_ACQUIRE));
            seed = seed * 1103515245 + 12345;
            uint32_t n = std::min({room, 1 + seed / 65536 % 700, kTotal - c.written});
            auto to = reinterpret_cast<float*>(c.data);
            for (uint32_t i = 0; i < n; i++) {
                uint32_t at = (c.written + i) & (c.capacity - 1);
                to[2 * at] = float((c.written + i) % 60 + 1);
                to[2 * at + 1] = float((c.written + i) / 60 % 61);
            }
            c.written += n;
            __atomic_store_n(&c.ring->write, c.written, __ATOMIC_RELEASE);
            if (!room) sched_yield();
        }
        return nullptr;
    }, &c);
    SharedRing& ring = *c.stream->ring;
    std::vector<float> out(2 * 1024);
    uint32_t got = 0, wrong = 0;
    unsigned seed = 9;
    while (got < kTotal && !ring.broken()) {
        seed = seed * 1103515245 + 12345;
        uint32_t n = std::min(ring.available(), 1 + seed / 65536 % 500);
        ring.take(out.data(), n);
        for (uint32_t i = 0; i < n; i++, got++)
            wrong += out[2 * i] != float(got % 60 + 1) || out[2 * i + 1] != float(got / 60 % 61);
        if (!n) sched_yield();
    }
    pthread_join(thread, nullptr);
    CHECK(got == kTotal && !wrong && !ring.broken(), "%u frames, %u wrong", got, wrong);
}

int main(int argc, char** argv) { return runTests(argc, argv); }
